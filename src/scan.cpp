// Grid registration, soft sampling, deblurring, scan pipeline, multi-frame fusion.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include "internal.h"

namespace fqr {
namespace {

struct P2 { float x, y; };

// ------------------------------------------------------------- image access
inline float bil(const Img& im, float x, float y) {
    x -= 0.5f; y -= 0.5f;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > im.w - 1.001f) x = im.w - 1.001f;
    if (y > im.h - 1.001f) y = im.h - 1.001f;
    int ix = (int)x, iy = (int)y;
    float fx = x - ix, fy = y - iy;
    const uint8_t* p = im.d + (size_t)iy * im.stride + ix;
    const uint8_t* q = p + im.stride;
    float a = p[0] + (p[1] - p[0]) * fx;
    float b = q[0] + (q[1] - q[0]) * fx;
    return a + (b - a) * fy;
}

struct Buf {
    std::vector<uint8_t> d;
    int w = 0, h = 0;
    Img img() const { return Img{d.data(), w, h, w}; }
};

void downscale2(const Img& s, Buf& o) {
    o.w = s.w / 2; o.h = s.h / 2;
    o.d.resize((size_t)o.w * o.h);
    for (int y = 0; y < o.h; y++) {
        const uint8_t* a = s.d + (size_t)(2 * y) * s.stride;
        const uint8_t* b = a + s.stride;
        uint8_t* d = o.d.data() + (size_t)y * o.w;
        for (int x = 0; x < o.w; x++)
            d[x] = (uint8_t)((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
    }
}

// centre-aligned bilinear upscale by an integer factor
void upscale(const Img& s, int f, Buf& o) {
    o.w = s.w * f; o.h = s.h * f;
    o.d.resize((size_t)o.w * o.h);
    std::vector<int> xi(o.w);
    std::vector<uint16_t> xw(o.w);
    for (int x = 0; x < o.w; x++) {
        float sx = (x + 0.5f) / f - 0.5f;
        sx = std::min(std::max(sx, 0.0f), s.w - 1.001f);
        xi[x] = (int)sx;
        xw[x] = (uint16_t)((sx - xi[x]) * 256);
    }
    std::vector<uint16_t> row((size_t)o.w);
    for (int y = 0; y < o.h; y++) {
        float sy = (y + 0.5f) / f - 0.5f;
        sy = std::min(std::max(sy, 0.0f), s.h - 1.001f);
        int iy = (int)sy;
        int wy = (int)((sy - iy) * 256);
        const uint8_t* a = s.d + (size_t)iy * s.stride;
        const uint8_t* b = a + s.stride;
        uint8_t* d = o.d.data() + (size_t)y * o.w;
        for (int x = 0; x < o.w; x++) {
            int i = xi[x], wx = xw[x];
            int t = a[i] * 256 + (a[i + 1] - a[i]) * wx;
            int u = b[i] * 256 + (b[i + 1] - b[i]) * wx;
            d[x] = (uint8_t)((t * 256 + (u - t) * wy + 32768) >> 16);
        }
    }
}

void boxBlur3(const Img& s, Buf& o) {
    o.w = s.w; o.h = s.h;
    o.d.resize((size_t)o.w * o.h);
    std::vector<uint16_t> tmp((size_t)s.w * s.h);
    for (int y = 0; y < s.h; y++) {
        const uint8_t* p = s.d + (size_t)y * s.stride;
        uint16_t* t = tmp.data() + (size_t)y * s.w;
        t[0] = (uint16_t)(2 * p[0] + p[1]);
        for (int x = 1; x + 1 < s.w; x++) t[x] = (uint16_t)(p[x - 1] + p[x] + p[x + 1]);
        t[s.w - 1] = (uint16_t)(p[s.w - 2] + 2 * p[s.w - 1]);
    }
    for (int y = 0; y < s.h; y++) {
        const uint16_t* a = tmp.data() + (size_t)std::max(0, y - 1) * s.w;
        const uint16_t* b = tmp.data() + (size_t)y * s.w;
        const uint16_t* c = tmp.data() + (size_t)std::min(s.h - 1, y + 1) * s.w;
        uint8_t* d = o.d.data() + (size_t)y * s.w;
        for (int x = 0; x < s.w; x++) d[x] = (uint8_t)((a[x] + b[x] + c[x] + 4) / 9);
    }
}

// --------------------------------------------------------------- homography
// Maps module coordinates (0..N) to image pixels.
struct Homog {
    float a, b, c, d, e, f, g, h;
    inline void map(float u, float v, float& x, float& y) const {
        float w = 1.0f / (g * u + h * v + 1.0f);
        x = (a * u + b * v + c) * w;
        y = (d * u + e * v + f) * w;
    }
};

// q: image positions of module-space corners (0,0),(N,0),(N,N),(0,N)
bool quadToHomog(const float q[8], int N, Homog& H) {
    double x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7];
    double dx1 = x1 - x2, dx2 = x3 - x2, sx = x0 - x1 + x2 - x3;
    double dy1 = y1 - y2, dy2 = y3 - y2, sy = y0 - y1 + y2 - y3;
    double den = dx1 * dy2 - dx2 * dy1;
    if (std::fabs(den) < 1e-9) return false;
    double g = (sx * dy2 - dx2 * sy) / den;
    double h = (dx1 * sy - sx * dy1) / den;
    // reject degenerate / folded quads
    if (1 + g <= 0.05 || 1 + h <= 0.05 || 1 + g + h <= 0.05) return false;
    double inv = 1.0 / N;
    H.a = (float)((x1 - x0 + g * x1) * inv);
    H.b = (float)((x3 - x0 + h * x3) * inv);
    H.c = (float)x0;
    H.d = (float)((y1 - y0 + g * y1) * inv);
    H.e = (float)((y3 - y0 + h * y3) * inv);
    H.f = (float)y0;
    H.g = (float)(g * inv);
    H.h = (float)(h * inv);
    return true;
}

// General 4-point homography: module points m[i] -> image points p[i]. Result
// is returned as the image quad of the symbol corners.
bool quadFromPoints(const P2 m[4], const P2 p[4], int N, float q[8]) {
    // Solve the 8x8 system with Gaussian elimination.
    double A[8][9];
    for (int i = 0; i < 4; i++) {
        double u = m[i].x, v = m[i].y, x = p[i].x, y = p[i].y;
        double r0[9] = {u, v, 1, 0, 0, 0, -u * x, -v * x, x};
        double r1[9] = {0, 0, 0, u, v, 1, -u * y, -v * y, y};
        memcpy(A[2 * i], r0, sizeof(r0));
        memcpy(A[2 * i + 1], r1, sizeof(r1));
    }
    for (int c = 0; c < 8; c++) {
        int piv = c;
        for (int r = c + 1; r < 8; r++)
            if (std::fabs(A[r][c]) > std::fabs(A[piv][c])) piv = r;
        if (std::fabs(A[piv][c]) < 1e-12) return false;
        if (piv != c)
            for (int k = 0; k < 9; k++) std::swap(A[piv][k], A[c][k]);
        for (int r = 0; r < 8; r++) {
            if (r == c) continue;
            double f = A[r][c] / A[c][c];
            if (f == 0) continue;
            for (int k = c; k < 9; k++) A[r][k] -= f * A[c][k];
        }
    }
    double hh[8];
    for (int i = 0; i < 8; i++) hh[i] = A[i][8] / A[i][i];
    const double cu[4] = {0, (double)N, (double)N, 0}, cv[4] = {0, 0, (double)N, (double)N};
    for (int i = 0; i < 4; i++) {
        double w = hh[6] * cu[i] + hh[7] * cv[i] + 1;
        if (w < 1e-6) return false;
        q[2 * i] = (float)((hh[0] * cu[i] + hh[1] * cv[i] + hh[2]) / w);
        q[2 * i + 1] = (float)((hh[3] * cu[i] + hh[4] * cv[i] + hh[5]) / w);
    }
    return true;
}

// ------------------------------------------------- function pattern template
struct TPts {
    std::vector<float> x, y, t, w;  // module coords (centres), +1 dark / -1 light, weight
    std::vector<float> tx, ty, tt;  // timing pattern only
};
const TPts& templatePts(int ver) {
    thread_local std::unique_ptr<TPts> cache[41];
    if (cache[ver]) return *cache[ver];
    cache[ver].reset(new TPts());
    TPts& tp = *cache[ver];
    const VersionInfo& vi = versionInfo(ver);
    const int N = vi.size;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int t = vi.tmpl[(size_t)y * N + x];
            if (!t) continue;
            tp.x.push_back(x + 0.5f);
            tp.y.push_back(y + 0.5f);
            tp.t.push_back((float)t);
            tp.w.push_back(1.0f);
        }
    // one ring of quiet zone (anchors the outer edges, esp. the 4th corner)
    for (int i = -1; i <= N; i++) {
        const float px[4] = {i + 0.5f, i + 0.5f, -0.5f, N + 0.5f};
        const float py[4] = {-0.5f, N + 0.5f, i + 0.5f, i + 0.5f};
        for (int k = 0; k < 4; k++) {
            if (k >= 2 && (i == -1 || i == N)) continue;
            tp.x.push_back(px[k]);
            tp.y.push_back(py[k]);
            tp.t.push_back(-1.0f);
            tp.w.push_back(0.5f);
        }
    }
    for (int i = 8; i <= N - 9; i++) {
        float t = (i & 1) ? -1.0f : 1.0f;
        tp.tx.push_back(i + 0.5f); tp.ty.push_back(6.5f); tp.tt.push_back(t);
        tp.tx.push_back(6.5f); tp.ty.push_back(i + 0.5f); tp.tt.push_back(t);
    }
    return tp;
}

// Weighted correlation between the image sampled through H and the template.
float templateScore(const Img& im, const Homog& H, const float* mx, const float* my,
                    const float* tv, const float* wv, int n, int taps) {
    double sw = 0, sv = 0, svv = 0, st = 0, stt = 0, stv = 0;
    static const float ox[4] = {-0.25f, 0.25f, -0.25f, 0.25f};
    static const float oy[4] = {-0.25f, -0.25f, 0.25f, 0.25f};
    for (int i = 0; i < n; i++) {
        float v;
        if (taps == 1) {
            float x, y;
            H.map(mx[i], my[i], x, y);
            v = bil(im, x, y);
        } else {
            v = 0;
            for (int k = 0; k < 4; k++) {
                float x, y;
                H.map(mx[i] + ox[k], my[i] + oy[k], x, y);
                v += bil(im, x, y);
            }
            v *= 0.25f;
        }
        v = 255.0f - v;  // darkness
        float w = wv ? wv[i] : 1.0f, t = tv[i];
        sw += w; sv += w * v; svv += w * v * v; st += w * t; stt += w * t * t; stv += w * t * v;
    }
    double mv = sv / sw, mt = st / sw;
    double cov = stv / sw - mv * mt;
    double vv = svv / sw - mv * mv, vt = stt / sw - mt * mt;
    if (vv < 4.0 || vt < 1e-6) return 0;
    return (float)(cov / std::sqrt(vv * vt));
}
inline float funcScore(const Img& im, const Homog& H, const TPts& tp, int taps) {
    return templateScore(im, H, tp.x.data(), tp.y.data(), tp.t.data(), tp.w.data(), (int)tp.x.size(), taps);
}

// Coordinate descent on the four symbol corners maximizing the function
// pattern correlation. Returns the final score.
float refineQuad(const Img& im, float q[8], int N, const TPts& tp, float msPx) {
    Homog H;
    if (!quadToHomog(q, N, H)) return 0;
    const int taps = msPx < 1.6f ? 1 : 4;
    float best = funcScore(im, H, tp, taps);
    const float steps[4] = {0.6f, 0.3f, 0.15f, 0.07f};
    for (float s : steps) {
        float step = s * msPx;
        for (int sweep = 0; sweep < 3; sweep++) {
            bool improved = false;
            for (int k = 0; k < 8; k++) {
                for (int sg = -1; sg <= 1; sg += 2) {
                    float old = q[k];
                    q[k] = old + sg * step;
                    float sc = quadToHomog(q, N, H) ? funcScore(im, H, tp, taps) : -1;
                    if (sc > best + 1e-4f) {
                        best = sc;
                        improved = true;
                        break;
                    }
                    q[k] = old;
                }
            }
            if (!improved) break;
        }
    }
    return best;
}

// Search the bottom-right alignment pattern near `guess` using the local
// module axes ux, vy (pixels per module). Returns correlation, updates guess.
float findAlignment(const Img& im, P2& guess, P2 ux, P2 vy, float radius) {
    float tx[25], ty[25], tt[25];
    int n = 0;
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            tx[n] = (float)dx; ty[n] = (float)dy;
            tt[n] = std::max(std::abs(dx), std::abs(dy)) == 1 ? -1.0f : 1.0f;
            n++;
        }
    auto score = [&](float ox, float oy) {
        float cx = guess.x + ox * ux.x + oy * vy.x, cy = guess.y + ox * ux.y + oy * vy.y;
        double sv = 0, svv = 0, stv = 0, st = 0;
        for (int i = 0; i < 25; i++) {
            float v = 255.0f - bil(im, cx + tx[i] * ux.x + ty[i] * vy.x, cy + tx[i] * ux.y + ty[i] * vy.y);
            sv += v; svv += v * v; stv += v * tt[i]; st += tt[i];
        }
        double mv = sv / 25, mt = st / 25;
        double vv = svv / 25 - mv * mv, vt = 1 - mt * mt;
        if (vv < 4.0) return 0.0f;
        return (float)((stv / 25 - mv * mt) / std::sqrt(vv * vt));
    };
    float bo = 0, bp = 0, best = -2;
    for (float oy = -radius; oy <= radius; oy += 0.5f)
        for (float ox = -radius; ox <= radius; ox += 0.5f) {
            // prefer matches near the prediction when scores tie
            float s = score(ox, oy) - 0.01f * (std::fabs(ox) + std::fabs(oy));
            if (s > best) { best = s; bo = ox; bp = oy; }
        }
    for (float step = 0.25f; step >= 0.06f; step *= 0.5f) {
        float co = bo, cp = bp;
        best = -2;
        for (int j = -1; j <= 1; j++)
            for (int i = -1; i <= 1; i++) {
                float s = score(co + i * step, cp + j * step);
                if (s > best) { best = s; bo = co + i * step; bp = cp + j * step; }
            }
    }
    guess.x += bo * ux.x + bp * vy.x;
    guess.y += bo * ux.y + bp * vy.y;
    return best;
}

// ------------------------------------------------------------ soft sampling
// Sample the symbol on its module grid (grey level per module).
void sampleGrid(const Img& im, const Homog& H, int N, float msPx, std::vector<float>& out) {
    out.resize((size_t)N * N);
    int taps = msPx < 2.0f ? 1 : (msPx < 5.0f ? 2 : 3);
    float off[3];
    if (taps == 1) off[0] = 0;
    else if (taps == 2) { off[0] = -0.2f; off[1] = 0.2f; }
    else { off[0] = -0.28f; off[1] = 0; off[2] = 0.28f; }
    float norm = 1.0f / (taps * taps);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float s = 0;
            for (int j = 0; j < taps; j++)
                for (int i = 0; i < taps; i++) {
                    float px, py;
                    H.map(x + 0.5f + off[i], y + 0.5f + off[j], px, py);
                    s += bil(im, px, py);
                }
            out[(size_t)y * N + x] = s * norm;
        }
}

void minMaxFilter(const std::vector<float>& in, int N, int r, std::vector<float>& lo, std::vector<float>& hi) {
    std::vector<float> tlo((size_t)N * N), thi((size_t)N * N);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float mn = 1e9f, mx = -1e9f;
            for (int k = std::max(0, x - r); k <= std::min(N - 1, x + r); k++) {
                float v = in[(size_t)y * N + k];
                mn = std::min(mn, v); mx = std::max(mx, v);
            }
            tlo[(size_t)y * N + x] = mn; thi[(size_t)y * N + x] = mx;
        }
    lo.resize((size_t)N * N); hi.resize((size_t)N * N);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float mn = 1e9f, mx = -1e9f;
            for (int k = std::max(0, y - r); k <= std::min(N - 1, y + r); k++) {
                mn = std::min(mn, tlo[(size_t)k * N + x]);
                mx = std::max(mx, thi[(size_t)k * N + x]);
            }
            lo[(size_t)y * N + x] = mn; hi[(size_t)y * N + x] = mx;
        }
}
void boxSmooth(std::vector<float>& a, int N, int r) {
    std::vector<float> t((size_t)N * N);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float s = 0; int c = 0;
            for (int k = std::max(0, x - r); k <= std::min(N - 1, x + r); k++) { s += a[(size_t)y * N + k]; c++; }
            t[(size_t)y * N + x] = s / c;
        }
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float s = 0; int c = 0;
            for (int k = std::max(0, y - r); k <= std::min(N - 1, y + r); k++) { s += t[(size_t)k * N + x]; c++; }
            a[(size_t)y * N + x] = s / c;
        }
}

// grey samples -> darkness z in [0,1] using local black / white levels
void normalizeSamples(const std::vector<float>& v, int N, std::vector<float>& z) {
    std::vector<float> lo, hi;
    minMaxFilter(v, N, 4, lo, hi);
    boxSmooth(lo, N, 2);
    boxSmooth(hi, N, 2);
    float gmin = 1e9f, gmax = -1e9f;
    for (float x : v) { gmin = std::min(gmin, x); gmax = std::max(gmax, x); }
    float floorRange = std::max(6.0f, 0.2f * (gmax - gmin));
    z.resize((size_t)N * N);
    for (size_t i = 0; i < z.size(); i++) {
        float range = std::max(hi[i] - lo[i], floorRange);
        float t = (hi[i] - v[i]) / range;
        z[i] = std::min(1.25f, std::max(-0.25f, t));
    }
}

// --------------------------------------------------------------- deblurring
struct Kernel {
    int r;
    float k[9];
};
Kernel gaussKernel(float sigma) {
    Kernel K;
    K.r = std::min(4, std::max(1, (int)std::ceil(2.5f * sigma)));
    float s = 0;
    for (int i = -K.r; i <= K.r; i++) s += (K.k[i + K.r] = std::exp(-0.5f * i * i / (sigma * sigma)));
    for (int i = 0; i <= 2 * K.r; i++) K.k[i] /= s;
    return K;
}
// separable blur with zero boundary on a P x P grid
void blurSep(const float* src, float* dst, float* tmp, int P, const Kernel& K) {
    const int r = K.r;
    for (int y = 0; y < P; y++) {
        const float* s = src + (size_t)y * P;
        float* t = tmp + (size_t)y * P;
        for (int x = 0; x < P; x++) {
            float a = 0;
            int k0 = std::max(-r, -x), k1 = std::min(r, P - 1 - x);
            for (int k = k0; k <= k1; k++) a += K.k[k + r] * s[x + k];
            t[x] = a;
        }
    }
    for (int y = 0; y < P; y++) {
        float* d = dst + (size_t)y * P;
        for (int x = 0; x < P; x++) d[x] = 0;
        int k0 = std::max(-r, -y), k1 = std::min(r, P - 1 - y);
        for (int k = k0; k <= k1; k++) {
            const float* t = tmp + (size_t)(y + k) * P;
            float kv = K.k[k + r];
            for (int x = 0; x < P; x++) d[x] += kv * t[x];
        }
    }
}

// How well does a Gaussian of width sigma explain the blurred finder patterns?
float finderResidual(const float* z, const VersionInfo& vi, float sigma) {
    const int N = vi.size;
    Kernel K = gaussKernel(sigma);
    const int fx[3] = {3, N - 4, 3}, fy[3] = {3, 3, N - 4};
    double sp = 0, sz = 0, spp = 0, spz = 0, szz = 0;
    int n = 0;
    for (int f = 0; f < 3; f++)
        for (int dy = -3; dy <= 3; dy++)
            for (int dx = -3; dx <= 3; dx++) {
                int x = fx[f] + dx, y = fy[f] + dy;
                float p = 0;
                for (int j = -K.r; j <= K.r; j++)
                    for (int i = -K.r; i <= K.r; i++) {
                        int xx = x + i, yy = y + j;
                        float t = 0;  // quiet zone
                        if (xx >= 0 && yy >= 0 && xx < N && yy < N) {
                            int8_t tv = vi.tmpl[(size_t)yy * N + xx];
                            t = tv > 0 ? 1.0f : (tv < 0 ? 0.0f : 0.5f);
                        }
                        p += K.k[i + K.r] * K.k[j + K.r] * t;
                    }
                float zv = z[(size_t)y * N + x];
                sp += p; sz += zv; spp += p * p; spz += p * zv; szz += zv * zv;
                n++;
            }
    double mp = sp / n, mz = sz / n;
    double vp = spp / n - mp * mp, cov = spz / n - mp * mz, vz = szz / n - mz * mz;
    if (vp < 1e-9) return 1e9f;
    double a = cov / vp;
    double res = vz - a * cov;  // residual variance after gain/offset fit
    // penalise implausible gains (model should explain the contrast itself)
    return (float)(res + 0.05 * (a - 1) * (a - 1));
}

// Box-constrained least squares deconvolution on the module grid (FISTA).
// z: observed darkness (N x N), out: restored darkness in [0,1].
void deconvolve(const float* z, const VersionInfo& vi, float sigma, int iters, std::vector<float>& out) {
    const int N = vi.size;
    Kernel K = gaussKernel(sigma);
    const int R = K.r, P = N + 2 * R;
    const size_t PP = (size_t)P * P;
    std::vector<float> x(PP, 0), yk(PP, 0), xprev(PP, 0), g(PP), tmp(PP), zz(PP, 0), fixedV(PP, -1);
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) {
            size_t p = (size_t)(j + R) * P + (i + R);
            float zv = z[(size_t)j * N + i];
            zz[p] = zv;
            int8_t t = vi.tmpl[(size_t)j * N + i];
            if (t) fixedV[p] = t > 0 ? 1.0f : 0.0f;
            x[p] = t ? fixedV[p] : std::min(1.0f, std::max(0.0f, zv));
        }
    yk = x;
    float tk = 1;
    for (int it = 0; it < iters; it++) {
        blurSep(yk.data(), g.data(), tmp.data(), P, K);
        // residual only inside the symbol
        for (int j = 0; j < P; j++)
            for (int i = 0; i < P; i++) {
                size_t p = (size_t)j * P + i;
                bool in = i >= R && j >= R && i < N + R && j < N + R;
                g[p] = in ? g[p] - zz[p] : 0;
            }
        blurSep(g.data(), g.data(), tmp.data(), P, K);
        xprev.swap(x);
        for (int j = R; j < N + R; j++)
            for (int i = R; i < N + R; i++) {
                size_t p = (size_t)j * P + i;
                float v = fixedV[p] >= 0 ? fixedV[p] : yk[p] - g[p];
                x[p] = v < 0 ? 0 : (v > 1 ? 1 : v);
            }
        float tn = 0.5f * (1 + std::sqrt(1 + 4 * tk * tk));
        float beta = (tk - 1) / tn;
        tk = tn;
        for (size_t p = 0; p < PP; p++) yk[p] = x[p] + beta * (x[p] - xprev[p]);
    }
    out.resize((size_t)N * N);
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) out[(size_t)j * N + i] = x[(size_t)(j + R) * P + (i + R)];
}

// ------------------------------------------------------------------ decoding
struct Stats {
    int candidates = 0;
};

bool decodeSoft(const std::vector<float>& soft, const VersionInfo& vi, bool tryMirror, Result& res) {
    const int N = vi.size;
    int fmt[2], mm[2];
    Decoded dec;
    int n = decodeFormat(soft.data(), N, fmt, mm, 2);
    for (int i = 0; i < n; i++) {
        if (mm[i] > 9) continue;
        if (decodeSoftMatrix(soft.data(), vi, fmt[i], dec)) {
            res.bytes = dec.bytes;
            res.eci = dec.eci;
            res.version = vi.version;
            res.ecLevel = "LMQH"[eclFromFormat(fmt[i])];
            res.mask = fmt[i] & 7;
            res.mirrored = false;
            return true;
        }
    }
    if (tryMirror) {
        std::vector<float> t((size_t)N * N);
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) t[(size_t)y * N + x] = soft[(size_t)x * N + y];
        if (decodeSoft(t, vi, false, res)) {
            res.mirrored = true;
            return true;
        }
    }
    return false;
}

// Decode from normalised darkness z. Tries the direct soft values first and
// then deconvolution with the blur widths that best explain the finders.
bool decodeZ(const std::vector<float>& z, const VersionInfo& vi, int deblurTries, Result& res) {
    const size_t n = z.size();
    std::vector<float> soft(n);
    for (size_t i = 0; i < n; i++) soft[i] = z[i] - 0.5f;
    if (decodeSoft(soft, vi, true, res)) return true;
    if (deblurTries <= 0) return false;
    static const float sig[] = {0.45f, 0.6f, 0.75f, 0.9f, 1.05f, 1.25f, 1.5f};
    const int ns = (int)(sizeof(sig) / sizeof(sig[0]));
    int best = 0;
    float bestRes = 1e30f;
    for (int i = 0; i < ns; i++) {
        float r = finderResidual(z.data(), vi, sig[i]);
        if (r < bestRes) { bestRes = r; best = i; }
    }
    const int order[5] = {0, 1, -1, 2, -2};
    std::vector<float> x;
    for (int t = 0, done = 0; t < 5 && done < deblurTries; t++) {
        int i = best + order[t];
        if (i < 0 || i >= ns) continue;
        done++;
        deconvolve(z.data(), vi, sig[i], 60, x);
        for (size_t k = 0; k < n; k++) soft[k] = x[k] - 0.5f;
        if (decodeSoft(soft, vi, false, res)) return true;
    }
    return false;
}

struct Collected {
    int version;
    float score;
    float quad[8];
    std::vector<float> z;
};

struct Ctx {
    Img im;
    Options opt;
    std::vector<Collected>* collect = nullptr;
};

// Try one version hypothesis for a finder triple. `hint` receives a version
// decoded from the version information bits (0 if none).
bool tryVersion(Ctx& c, P2 tl, P2 tr, P2 bl, int ver, Result& res, int& hint) {
    hint = 0;
    const VersionInfo& vi = versionInfo(ver);
    const TPts& tp = templatePts(ver);
    const int N = vi.size;
    const Img& im = c.im;
    P2 u{(tr.x - tl.x) / (N - 7), (tr.y - tl.y) / (N - 7)};
    P2 v{(bl.x - tl.x) / (N - 7), (bl.y - tl.y) / (N - 7)};
    float msPx = 0.5f * (std::hypot(u.x, u.y) + std::hypot(v.x, v.y));
    auto aff = [&](float mx, float my) {
        return P2{tl.x + (mx - 3.5f) * u.x + (my - 3.5f) * v.x, tl.y + (mx - 3.5f) * u.y + (my - 3.5f) * v.y};
    };
    float q[8];
    {
        P2 c0 = aff(0, 0), c1 = aff((float)N, 0), c2 = aff((float)N, (float)N), c3 = aff(0, (float)N);
        q[0] = c0.x; q[1] = c0.y; q[2] = c1.x; q[3] = c1.y; q[4] = c2.x; q[5] = c2.y; q[6] = c3.x; q[7] = c3.y;
    }
    // keep the whole symbol roughly inside the image
    for (int i = 0; i < 4; i++) {
        float m = 4 * msPx;
        if (q[2 * i] < -m || q[2 * i + 1] < -m || q[2 * i] > im.w + m || q[2 * i + 1] > im.h + m) return false;
    }
    Homog H;
    if (!quadToHomog(q, N, H)) return false;
    if (ver >= 2) {
        P2 guess = aff(N - 6.5f, N - 6.5f);
        float radius = std::min(8.0f, std::max(2.5f, N * 0.12f));
        float as = findAlignment(im, guess, u, v, radius);
        if (as > 0.55f) {
            const P2 mp[4] = {{3.5f, 3.5f}, {N - 3.5f, 3.5f}, {3.5f, N - 3.5f}, {N - 6.5f, N - 6.5f}};
            const P2 ip[4] = {tl, tr, bl, guess};
            float q2[8];
            Homog H2;
            if (quadFromPoints(mp, ip, N, q2) && quadToHomog(q2, N, H2) &&
                funcScore(im, H2, tp, 1) > funcScore(im, H, tp, 1)) {
                memcpy(q, q2, sizeof(q));
                H = H2;
            }
        }
    }
    std::vector<float> samples, z;
    sampleGrid(im, H, N, msPx, samples);
    normalizeSamples(samples, N, z);
    auto finish = [&]() {
        memcpy(res.corners, q, sizeof(q));
        res.framesUsed = 1;
        return true;
    };
    if (decodeZ(z, vi, 0, res)) return finish();
    if (c.opt.effort <= 0) return false;

    float score = refineQuad(im, q, N, tp, msPx);
    if (score < 0.25f) return false;
    if (!quadToHomog(q, N, H)) return false;
    sampleGrid(im, H, N, msPx, samples);
    normalizeSamples(samples, N, z);
    if (ver >= 7) {
        std::vector<float> soft(z.size());
        for (size_t i = 0; i < z.size(); i++) soft[i] = z[i] - 0.5f;
        int vb = decodeVersionBits(soft.data(), N);
        if (vb > 0 && vb != ver) {
            hint = vb;
            return false;
        }
    }
    if (decodeZ(z, vi, c.opt.effort >= 2 ? 3 : 2, res)) return finish();
    if (c.collect && score > 0.35f) {
        Collected col;
        col.version = ver;
        col.score = score;
        memcpy(col.quad, q, sizeof(q));
        col.z = z;
        c.collect->push_back(std::move(col));
    }
    return false;
}

bool tryTriple(Ctx& c, P2 tl, P2 tr, P2 bl, float ms, Result& res) {
    const Img& im = c.im;
    float ux = tr.x - tl.x, uy = tr.y - tl.y, vx = bl.x - tl.x, vy = bl.y - tl.y;
    float du = std::hypot(ux, uy), dv = std::hypot(vx, vy);
    // the run-length module size is measured along image axes
    float corr = std::max(std::fabs(ux), std::fabs(uy)) / du;
    float m = ms * corr;
    float nEst = 0.5f * (du + dv) / m + 7;
    int vEst = (int)std::lround((nEst - 17) / 4);
    vEst = std::min(40, std::max(1, vEst));
    struct VC { int ver; float score; };
    VC vc[5];
    int nv = 0;
    for (int d = -2; d <= 2; d++) {
        int ver = vEst + d;
        if (ver < 1 || ver > 40) continue;
        int N = ver * 4 + 17;
        const TPts& tp = templatePts(ver);
        float q[8];
        float s = 1.0f / (N - 7);
        auto aff = [&](float mx, float my, float& x, float& y) {
            x = tl.x + (mx - 3.5f) * s * ux + (my - 3.5f) * s * vx;
            y = tl.y + (mx - 3.5f) * s * uy + (my - 3.5f) * s * vy;
        };
        aff(0, 0, q[0], q[1]); aff((float)N, 0, q[2], q[3]);
        aff((float)N, (float)N, q[4], q[5]); aff(0, (float)N, q[6], q[7]);
        Homog H;
        if (!quadToHomog(q, N, H)) continue;
        float sc = templateScore(im, H, tp.tx.data(), tp.ty.data(), tp.tt.data(), nullptr, (int)tp.tx.size(), 1);
        sc += d == 0 ? 0.12f : (std::abs(d) == 1 ? 0.04f : 0.0f);
        vc[nv++] = {ver, sc};
    }
    for (int i = 1; i < nv; i++)
        for (int j = i; j > 0 && vc[j].score > vc[j - 1].score; j--) std::swap(vc[j], vc[j - 1]);
    int maxTry = c.opt.effort == 0 ? 1 : (c.opt.effort == 1 ? 2 : 3);
    int tried[8], nt = 0;
    for (int i = 0; i < nv && i < maxTry; i++) {
        int hint = 0;
        tried[nt++] = vc[i].ver;
        if (tryVersion(c, tl, tr, bl, vc[i].ver, res, hint)) return true;
        if (hint) {
            bool seen = false;
            for (int k = 0; k < nt; k++) seen |= tried[k] == hint;
            if (!seen) {
                int h2 = 0;
                tried[nt++] = hint;
                if (tryVersion(c, tl, tr, bl, hint, res, h2)) return true;
            }
        }
    }
    return false;
}

struct Triple { int a, b, c; float score; };

// Enumerate plausible finder triples (a = top-left), best first.
void buildTriples(const std::vector<Finder>& f, std::vector<Triple>& out) {
    out.clear();
    const int n = (int)f.size();
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            for (int k = j + 1; k < n; k++) {
                int id[3] = {i, j, k};
                float msMin = std::min(f[i].ms, std::min(f[j].ms, f[k].ms));
                float msMax = std::max(f[i].ms, std::max(f[j].ms, f[k].ms));
                if (msMax > 1.8f * msMin) continue;
                auto d2 = [&](int p, int q) {
                    float dx = f[p].x - f[q].x, dy = f[p].y - f[q].y;
                    return dx * dx + dy * dy;
                };
                float dij = d2(i, j), dik = d2(i, k), djk = d2(j, k);
                int a, b, c;  // a opposite the longest side
                if (djk >= dij && djk >= dik) { a = 0; b = 1; c = 2; }
                else if (dik >= dij && dik >= djk) { a = 1; b = 0; c = 2; }
                else { a = 2; b = 0; c = 1; }
                a = id[a]; b = id[b]; c = id[c];
                float ux = f[b].x - f[a].x, uy = f[b].y - f[a].y;
                float vx = f[c].x - f[a].x, vy = f[c].y - f[a].y;
                float lu = std::hypot(ux, uy), lv = std::hypot(vx, vy);
                float ratio = std::min(lu, lv) / std::max(lu, lv);
                if (ratio < 0.5f) continue;
                float cosang = (ux * vx + uy * vy) / (lu * lv);
                if (std::fabs(cosang) > 0.5f) continue;
                float ms = (f[i].ms + f[j].ms + f[k].ms) / 3;
                float nmod = 0.5f * (lu + lv) / ms;
                if (nmod < 9 || nmod > 250) continue;
                if (ux * vy - uy * vx < 0) std::swap(b, c);
                float score = (1 - ratio) + std::fabs(cosang) + 0.5f * (msMax / msMin - 1);
                out.push_back({a, b, c, score});
            }
    std::sort(out.begin(), out.end(), [](const Triple& x, const Triple& y) { return x.score < y.score; });
}

bool sameSymbol(const Result& a, const Result& b) {
    if (a.bytes != b.bytes) return false;
    float ax = 0, ay = 0, bx = 0, by = 0;
    for (int i = 0; i < 4; i++) {
        ax += a.corners[2 * i]; ay += a.corners[2 * i + 1];
        bx += b.corners[2 * i]; by += b.corners[2 * i + 1];
    }
    float size = std::hypot(a.corners[2] - a.corners[0], a.corners[3] - a.corners[1]);
    return std::hypot(ax - bx, ay - by) * 0.25f < size;
}

// Detect at one scale / binarization and decode from the full-resolution image.
// Returns true if scanning can stop.
bool scanAt(Ctx& c, const Img& det, float scale, int binMode, std::vector<Result>& results) {
    std::vector<uint8_t> bin;
    if (binMode == 0) binarize(det, bin);
    else binarizeMean(det, bin, binMode);
    std::vector<Finder> fs;
    findFinders(bin.data(), det.w, det.h, fs);
    if (fs.size() < 3) return false;
    if (fs.size() > 48) {
        std::partial_sort(fs.begin(), fs.begin() + 48, fs.end(),
                          [](const Finder& a, const Finder& b) { return a.count > b.count; });
        fs.resize(48);
    }
    float inv = 1.0f / scale;
    for (Finder& f : fs) { f.x *= inv; f.y *= inv; f.ms *= inv; }
    std::vector<Triple> tr;
    buildTriples(fs, tr);
    std::vector<char> used(fs.size(), 0);
    int maxTry = c.opt.effort == 0 ? 4 : (c.opt.effort == 1 ? 10 : 20);
    int tries = 0;
    for (const Triple& t : tr) {
        if (used[t.a] || used[t.b] || used[t.c]) continue;
        if (tries++ >= maxTry && !c.opt.multi) break;
        if (tries > 200) break;
        Result r;
        float ms = (fs[t.a].ms + fs[t.b].ms + fs[t.c].ms) / 3;
        if (tryTriple(c, P2{fs[t.a].x, fs[t.a].y}, P2{fs[t.b].x, fs[t.b].y}, P2{fs[t.c].x, fs[t.c].y}, ms, r)) {
            used[t.a] = used[t.b] = used[t.c] = 1;
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            if (!dup) results.push_back(std::move(r));
            if (!c.opt.multi) return true;
        }
    }
    return false;
}

void scanImpl(const Img& im, const Options& opt, std::vector<Result>& results,
              std::vector<Collected>* collect) {
    results.clear();
    if (!im.d || im.w < 21 || im.h < 21) return;
    Ctx c;
    c.im = im;
    c.opt = opt;
    c.collect = collect;
    const double px = (double)im.w * im.h;
    Buf half, quarter, up, blur;
    auto getHalf = [&]() -> const Img { if (half.d.empty()) downscale2(im, half); return half.img(); };
    auto getQuarter = [&]() -> const Img {
        if (quarter.d.empty()) { Img h = getHalf(); downscale2(h, quarter); }
        return quarter.img();
    };
    // Large images: detect on a reduced copy first (faster, less noise), decode
    // always samples the original pixels.
    if (px >= 6e6) {
        if (scanAt(c, getQuarter(), 0.25f, 0, results)) return;
        if (scanAt(c, getHalf(), 0.5f, 0, results)) return;
        if (opt.effort >= 1 && scanAt(c, im, 1.0f, 0, results)) return;
        return;
    }
    if (px >= 1.2e6) {
        if (scanAt(c, getHalf(), 0.5f, 0, results)) return;
        if (scanAt(c, im, 1.0f, 0, results)) return;
        if (opt.effort >= 1 && scanAt(c, getQuarter(), 0.25f, 0, results)) return;
        return;
    }
    if (scanAt(c, im, 1.0f, 0, results)) return;
    if (opt.effort <= 0) return;
    if (px <= 1.6e6) {
        upscale(im, 2, up);
        if (scanAt(c, up.img(), 2.0f, 0, results)) return;
    }
    if (std::min(im.w, im.h) >= 160 && scanAt(c, getHalf(), 0.5f, 0, results)) return;
    if (opt.effort <= 1) return;
    boxBlur3(im, blur);
    if (scanAt(c, blur.img(), 1.0f, 0, results)) return;
    if (scanAt(c, im, 1.0f, 12, results)) return;
    if (px <= 4e5) {
        upscale(im, 3, up);
        if (scanAt(c, up.img(), 3.0f, 0, results)) return;
    }
}

} // namespace

std::vector<Result> scan(const uint8_t* gray, int width, int height, int stride, const Options& opt) {
    std::vector<Result> out;
    scanImpl(Img{gray, width, height, stride}, opt, out, nullptr);
    return out;
}

const char* version() { return "0.1.0"; }

// ------------------------------------------------------------- multi-frame
struct MultiFrameScanner::Impl {
    Options opt;
    struct Track {
        int version;
        std::vector<float> sum;  // weighted sum of normalised darkness
        float weight = 0;
        int frames = 0;
        int age = 0;
        float quad[8];
    };
    std::vector<Track> tracks;
};

MultiFrameScanner::MultiFrameScanner(const Options& opt) : impl_(new Impl) { impl_->opt = opt; }
MultiFrameScanner::~MultiFrameScanner() = default;
void MultiFrameScanner::reset() { impl_->tracks.clear(); }

static float zCorrelation(const std::vector<float>& a, const std::vector<float>& sum, float w) {
    double sab = 0, saa = 0, sbb = 0;
    for (size_t i = 0; i < a.size(); i++) {
        double x = a[i] - 0.5, y = sum[i] / w - 0.5;
        sab += x * y; saa += x * x; sbb += y * y;
    }
    return (saa > 0 && sbb > 0) ? (float)(sab / std::sqrt(saa * sbb)) : 0;
}

std::vector<Result> MultiFrameScanner::feed(const uint8_t* gray, int width, int height, int stride) {
    Impl& s = *impl_;
    std::vector<Result> results;
    std::vector<Collected> col;
    scanImpl(Img{gray, width, height, stride}, s.opt, results, &col);
    for (auto& t : s.tracks) t.age++;
    // keep the best registration per symbol hypothesis in this frame
    std::sort(col.begin(), col.end(), [](const Collected& a, const Collected& b) { return a.score > b.score; });
    std::vector<char> touched(s.tracks.size(), 0);
    for (const Collected& cz : col) {
        int hit = -1;
        float bestCorr = 0.3f;
        for (size_t i = 0; i < s.tracks.size(); i++) {
            if (s.tracks[i].version != cz.version) continue;
            float corr = zCorrelation(cz.z, s.tracks[i].sum, s.tracks[i].weight);
            if (corr > bestCorr) { bestCorr = corr; hit = (int)i; }
        }
        if (hit >= 0) {
            if (touched[hit]) continue;  // one contribution per frame
            Impl::Track& t = s.tracks[hit];
            float w = cz.score * cz.score;
            for (size_t i = 0; i < cz.z.size(); i++) t.sum[i] += w * cz.z[i];
            t.weight += w;
            t.frames++;
            t.age = 0;
            memcpy(t.quad, cz.quad, sizeof(t.quad));
            touched[hit] = 1;
        } else {
            Impl::Track t;
            t.version = cz.version;
            float w = cz.score * cz.score;
            t.sum.resize(cz.z.size());
            for (size_t i = 0; i < cz.z.size(); i++) t.sum[i] = w * cz.z[i];
            t.weight = w;
            t.frames = 1;
            memcpy(t.quad, cz.quad, sizeof(t.quad));
            s.tracks.push_back(std::move(t));
            touched.push_back(1);
        }
    }
    // try to decode fused tracks that gained a frame
    for (size_t i = 0; i < s.tracks.size();) {
        Impl::Track& t = s.tracks[i];
        bool done = false;
        if (touched[i] && t.frames >= 2) {
            std::vector<float> z(t.sum.size());
            for (size_t k = 0; k < z.size(); k++) z[k] = t.sum[k] / t.weight;
            Result r;
            if (decodeZ(z, versionInfo(t.version), 3, r)) {
                memcpy(r.corners, t.quad, sizeof(t.quad));
                r.framesUsed = t.frames;
                bool dup = false;
                for (const Result& o : results) dup |= sameSymbol(o, r);
                if (!dup) results.push_back(std::move(r));
                done = true;
            }
        }
        if (done || t.age > 30) {
            s.tracks.erase(s.tracks.begin() + i);
            touched.erase(touched.begin() + i);
        } else {
            i++;
        }
    }
    if (s.tracks.size() > 16) s.tracks.erase(s.tracks.begin(), s.tracks.begin() + (s.tracks.size() - 16));
    return results;
}

} // namespace fqr

// --------------------------------------------------------------------- C API
struct fqr_results { std::vector<fqr::Result> r; };
struct fqr_multiframe { fqr::MultiFrameScanner* s; };

extern "C" {
fqr_results* fqr_scan(const uint8_t* gray, int width, int height, int stride, int effort, int multi) {
    fqr::Options o;
    o.effort = effort;
    o.multi = multi != 0;
    return new fqr_results{fqr::scan(gray, width, height, stride, o)};
}
int fqr_count(const fqr_results* r) { return r ? (int)r->r.size() : 0; }
const uint8_t* fqr_data(const fqr_results* r, int index, int* length) {
    const std::string& s = r->r[index].bytes;
    if (length) *length = (int)s.size();
    return (const uint8_t*)s.data();
}
void fqr_info(const fqr_results* r, int index, int info[6], float corners[8]) {
    const fqr::Result& x = r->r[index];
    if (info) {
        info[0] = x.version; info[1] = x.ecLevel; info[2] = x.mask;
        info[3] = x.mirrored; info[4] = x.eci; info[5] = x.framesUsed;
    }
    if (corners) memcpy(corners, x.corners, sizeof(x.corners));
}
void fqr_free(fqr_results* r) { delete r; }
fqr_multiframe* fqr_mf_new(int effort, int multi) {
    fqr::Options o;
    o.effort = effort;
    o.multi = multi != 0;
    return new fqr_multiframe{new fqr::MultiFrameScanner(o)};
}
fqr_results* fqr_mf_feed(fqr_multiframe* mf, const uint8_t* gray, int width, int height, int stride) {
    return new fqr_results{mf->s->feed(gray, width, height, stride)};
}
void fqr_mf_reset(fqr_multiframe* mf) { mf->s->reset(); }
void fqr_mf_free(fqr_multiframe* mf) {
    if (mf) { delete mf->s; delete mf; }
}
const char* fqr_version(void) { return fqr::version(); }
}
