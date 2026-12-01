// Grid registration, soft sampling, deblurring, scan pipeline, multi-frame fusion.
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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

// Robust estimate of the sensor noise sigma from the absolute Laplacian.
float estimateNoise(const Img& im) {
    uint32_t hist[256] = {0};
    uint32_t n = 0;
    for (int y = 1; y + 1 < im.h; y += 3) {
        const uint8_t* p = im.d + (size_t)y * im.stride;
        for (int x = 1; x + 1 < im.w; x += 3) {
            int d = 4 * p[x] - p[x - 1] - p[x + 1] - p[x - im.stride] - p[x + im.stride];
            d = d < 0 ? -d : d;
            hist[d > 255 ? 255 : d]++;
            n++;
        }
    }
    // A low percentile instead of the median: in a frame filled by a dense
    // symbol most pixels sit on edges, but some flat pixels always remain.
    uint32_t acc = 0;
    int p20 = 0;
    for (; p20 < 256; p20++) {
        acc += hist[p20];
        if (acc * 5 >= n) break;
    }
    // 20th percentile of |N(0,1)| is 0.2533; |L| of pure noise has sigma sqrt(20) * sigma_noise
    return (p20 + 0.5f) / (0.2533f * 4.4721f);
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

// Least-squares homography through n >= 4 correspondences (module -> image).
// h[8] maps (u,v) to ((h0 u + h1 v + h2) / w, (h3 u + h4 v + h5) / w), w = h6 u + h7 v + 1.
bool fitHomography(const P2* m, const P2* p, int n, double h[8]) {
    double A[8][9] = {{0}};
    auto acc = [&](const double r[8], double rhs) {
        for (int i = 0; i < 8; i++) {
            for (int j = 0; j < 8; j++) A[i][j] += r[i] * r[j];
            A[i][8] += r[i] * rhs;
        }
    };
    for (int i = 0; i < n; i++) {
        double u = m[i].x, v = m[i].y, x = p[i].x, y = p[i].y;
        const double r0[8] = {u, v, 1, 0, 0, 0, -u * x, -v * x};
        const double r1[8] = {0, 0, 0, u, v, 1, -u * y, -v * y};
        acc(r0, x);
        acc(r1, y);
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
            for (int k = c; k < 9; k++) A[r][k] -= f * A[c][k];
        }
    }
    for (int i = 0; i < 8; i++) h[i] = A[i][8] / A[i][i];
    return true;
}

// ------------------------------------------------- function pattern template
struct TPts {
    std::vector<float> x, y, t, w;  // module coords (centres), +1 dark / -1 light, weight
    std::vector<float> tx, ty, tt;  // timing pattern only
};
const TPts& templatePts(int ver) {
    thread_local std::unique_ptr<TPts> cache[45];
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
    if (ver > 40) {  // Micro QR: timing along the top and left edges
        for (int i = 8; i < N; i++) {
            float t = (i & 1) ? -1.0f : 1.0f;
            tp.tx.push_back(i + 0.5f); tp.ty.push_back(0.5f); tp.tt.push_back(t);
            tp.tx.push_back(0.5f); tp.ty.push_back(i + 0.5f); tp.tt.push_back(t);
        }
        return tp;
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
    if (best < 0.75f && N <= 45) {
        // The corner without a finder pattern is the least constrained one
        // (strong perspective, bent paper): search it on a coarse grid first.
        float bx = q[4], by = q[5], gb = funcScore(im, H, tp, 1), ox = 0, oy = 0;
        for (float dy = -3.0f; dy <= 3.0f; dy += 0.5f)
            for (float dx = -3.0f; dx <= 3.0f; dx += 0.5f) {
                q[4] = bx + dx * msPx; q[5] = by + dy * msPx;
                if (!quadToHomog(q, N, H)) continue;
                float sc = funcScore(im, H, tp, 1);
                if (sc > gb + 1e-4f) { gb = sc; ox = dx; oy = dy; }
            }
        q[4] = bx + ox * msPx; q[5] = by + oy * msPx;
        quadToHomog(q, N, H);
        best = funcScore(im, H, tp, taps);
    }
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

// Fit a local affine frame (centre + module axes) to one finder pattern by
// maximising the correlation with the 9x9 finder template. Returns the score.
float fitFinder(const Img& im, P2& c, P2& au, P2& av, bool patient = false) {
    static float tx[81], ty[81], tt[81], tw[81];
    static bool init = false;
    if (!init) {
        int n = 0;
        for (int dy = -4; dy <= 4; dy++)
            for (int dx = -4; dx <= 4; dx++) {
                int d = std::max(std::abs(dx), std::abs(dy));
                tx[n] = (float)dx; ty[n] = (float)dy;
                tt[n] = (d == 2 || d == 4) ? -1.0f : 1.0f;
                tw[n] = d == 4 ? 0.5f : 1.0f;
                n++;
            }
        init = true;
    }
    float p[6] = {c.x, c.y, au.x, au.y, av.x, av.y};
    const float ms = 0.5f * (std::hypot(au.x, au.y) + std::hypot(av.x, av.y));
    bool multi = false;
    auto score = [&]() {
        double sw = 0, sv = 0, svv = 0, st = 0, stt = 0, stv = 0;
        for (int i = 0; i < 81; i++) {
            float x = p[0] + tx[i] * p[2] + ty[i] * p[4], y = p[1] + tx[i] * p[3] + ty[i] * p[5];
            float v;
            if (multi) {
                float ex = 0.25f * (p[2] + p[4]), ey = 0.25f * (p[3] + p[5]);
                float fx = 0.25f * (p[2] - p[4]), fy = 0.25f * (p[3] - p[5]);
                v = 0.25f * (bil(im, x + ex, y + ey) + bil(im, x - ex, y - ey) + bil(im, x + fx, y + fy) +
                             bil(im, x - fx, y - fy));
            } else {
                v = bil(im, x, y);
            }
            v = 255.0f - v;
            float w = tw[i], t = tt[i];
            sw += w; sv += w * v; svv += w * v * v; st += w * t; stt += w * t * t; stv += w * t * v;
        }
        double mv = sv / sw, mt = st / sw;
        double vv = svv / sw - mv * mv, vt = stt / sw - mt * mt;
        if (vv < 4.0) return 0.0f;
        return (float)((stv / sw - mv * mt) / std::sqrt(vv * vt));
    };
    float best = score();
    if (!patient) {
        // the run-length module size can be off (damage): also screen a
        // smaller and a larger start scale before giving up
        float bestScale = 1.0f;
        for (float sc : {0.77f, 1.3f}) {
            for (int k = 2; k < 6; k++) p[k] *= sc;
            float v = score();
            for (int k = 2; k < 6; k++) p[k] /= sc;
            if (v > best) { best = v; bestScale = sc; }
        }
        for (int k = 2; k < 6; k++) p[k] *= bestScale;
        if (best < 0.1f) return best;  // nothing finder-like here
    }
    const float steps[4] = {0.5f, 0.25f, 0.12f, 0.06f};
    for (int lv = 0; lv < 4; lv++) {
        if (lv == 2) {
            if (best < 0.3f && !patient) break;
            if (ms >= 1.6f) { multi = true; best = score(); }
        }
        const float st = steps[lv];
        for (int sweep = 0; sweep < 3; sweep++) {
            bool improved = false;
            for (int k = 0; k < 6; k++) {
                float step = st * ms * (k < 2 ? 1.0f : 0.25f);
                for (int sg = -1; sg <= 1; sg += 2) {
                    float old = p[k];
                    p[k] = old + sg * step;
                    float sc = score();
                    if (sc > best + 1e-4f) { best = sc; improved = true; break; }
                    p[k] = old;
                }
            }
            if (!improved) break;
        }
    }
    c = P2{p[0], p[1]};
    au = P2{p[2], p[3]};
    av = P2{p[4], p[5]};
    return best;
}

// Quick finder check without any optimisation: best template correlation
// over a few orientations and scales around the run-length estimate.
float screenFinder(const Img& im, float cx, float cy, float ms, bool wide = false, float* bestScale = nullptr) {
    static float tx[49], ty[49], tt[49];
    static bool init = false;
    if (!init) {
        int n = 0;
        for (int dy = -3; dy <= 3; dy++)
            for (int dx = -3; dx <= 3; dx++) {
                int d = std::max(std::abs(dx), std::abs(dy));
                tx[n] = (float)dx; ty[n] = (float)dy;
                tt[n] = d == 2 ? -1.0f : 1.0f;
                n++;
            }
        init = true;
    }
    float best = -1;
    for (int o = 0; o < 4; o++) {
        float ang = o * 0.3926991f;  // 22.5 degree steps cover the 90 degree symmetry
        float ca = std::cos(ang), sa = std::sin(ang);
        // run lengths are measured along the image axes: m = ms * max(|cos|, |sin|)
        float m0 = ms * std::max(std::fabs(ca), std::fabs(sa));
        static const float narrow[3] = {0.8f, 1.0f, 1.25f}, broad[5] = {0.7f, 1.0f, 1.4f, 1.9f, 2.6f};
        const float* scales = wide ? broad : narrow;
        for (int si = 0; si < (wide ? 5 : 3); si++) {
            const float sc = scales[si];
            float m = (wide ? ms : m0) * sc;
            double sv = 0, svv = 0, stv = 0;
            for (int i = 0; i < 49; i++) {
                float x = cx + (tx[i] * ca - ty[i] * sa) * m, y = cy + (tx[i] * sa + ty[i] * ca) * m;
                float v = 255.0f - bil(im, x, y);
                sv += v; svv += v * v; stv += v * tt[i];
            }
            const double mt = (33.0 - 16.0) / 49.0;
            double mv = sv / 49, vv = svv / 49 - mv * mv;
            if (vv < 4.0) continue;
            float r = (float)((stv / 49 - mv * mt) / std::sqrt(vv * (1 - mt * mt)));
            if (r > best) {
                best = r;
                if (bestScale) *bestScale = sc;
            }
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

// 5x5 alignment pattern correlation at image position c with module axes ux, vy
float alignScore(const Img& im, P2 c, P2 ux, P2 vy) {
    double sv = 0, svv = 0, stv = 0;
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            float t = std::max(std::abs(dx), std::abs(dy)) == 1 ? -1.0f : 1.0f;
            float v = 255.0f - bil(im, c.x + dx * ux.x + dy * vy.x, c.y + dx * ux.y + dy * vy.y);
            sv += v; svv += v * v; stv += v * t;
        }
    const double mt = 9.0 / 25.0;  // 17 dark, 8 light
    double mv = sv / 25, vv = svv / 25 - mv * mv, vt = 1 - mt * mt;
    if (vv < 4.0) return 0;
    return (float)((stv / 25 - mv * mt) / std::sqrt(vv * vt));
}

// ------------------------------------------------------------ soft sampling
// Local grid correction for large symbols: image-space displacement of every
// alignment pattern relative to the global homography, interpolated bilinearly
// between the alignment grid nodes. Handles lens distortion and bent paper.
struct Mesh {
    int na = 0;
    std::vector<float> pos;  // node coordinates in modules (pattern centres)
    std::vector<P2> off;     // na*na displacements in pixels
    int found = 0;
    inline void at(float mx, float my, float& dx, float& dy) const {
        int i = 0, j = 0;
        while (i < na - 2 && mx > pos[i + 1]) i++;
        while (j < na - 2 && my > pos[j + 1]) j++;
        float tx = (mx - pos[i]) / (pos[i + 1] - pos[i]);
        float ty = (my - pos[j]) / (pos[j + 1] - pos[j]);
        tx = tx < 0 ? 0 : (tx > 1 ? 1 : tx);
        ty = ty < 0 ? 0 : (ty > 1 ? 1 : ty);
        const P2& a = off[(size_t)j * na + i];
        const P2& b = off[(size_t)j * na + i + 1];
        const P2& c = off[(size_t)(j + 1) * na + i];
        const P2& d = off[(size_t)(j + 1) * na + i + 1];
        dx = (a.x + (b.x - a.x) * tx) * (1 - ty) + (c.x + (d.x - c.x) * tx) * ty;
        dy = (a.y + (b.y - a.y) * tx) * (1 - ty) + (c.y + (d.y - c.y) * tx) * ty;
    }
};

// Sample the symbol on its module grid (grey level per module).
void sampleGrid(const Img& im, const Homog& H, int N, float msPx, std::vector<float>& out,
                const Mesh* mesh = nullptr) {
    out.resize((size_t)N * N);
    int taps = msPx < 2.0f ? 1 : (msPx < 5.0f ? 2 : 3);
    float off[3];
    if (taps == 1) off[0] = 0;
    else if (taps == 2) { off[0] = -0.2f; off[1] = 0.2f; }
    else { off[0] = -0.28f; off[1] = 0; off[2] = 0.28f; }
    float norm = 1.0f / (taps * taps);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float s = 0, dx = 0, dy = 0;
            if (mesh) mesh->at(x + 0.5f, y + 0.5f, dx, dy);
            for (int j = 0; j < taps; j++)
                for (int i = 0; i < taps; i++) {
                    float px, py;
                    H.map(x + 0.5f + off[i], y + 0.5f + off[j], px, py);
                    s += bil(im, px + dx, py + dy);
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

// Locate every alignment pattern starting from the global homography. Nodes
// are visited row by row and predicted from already located neighbours, so
// smooth deviations from the homography are followed across the symbol.
bool buildMesh(const Img& im, const Homog& H, const VersionInfo& vi, Mesh& mesh) {
    const int na = (int)vi.align.size();
    if (na < 3) return false;
    mesh.na = na;
    mesh.pos.resize(na);
    for (int i = 0; i < na; i++) mesh.pos[i] = vi.align[i] + 0.5f;
    mesh.off.assign((size_t)na * na, P2{0, 0});
    mesh.found = 0;
    std::vector<char> ok((size_t)na * na, 0);
    for (int j = 0; j < na; j++)
        for (int i = 0; i < na; i++) {
            size_t idx = (size_t)j * na + i;
            // prediction from neighbours
            P2 pred{0, 0};
            if (i > 0 && j > 0) {
                const P2 &l = mesh.off[idx - 1], &u = mesh.off[idx - na], &d = mesh.off[idx - na - 1];
                pred = P2{l.x + u.x - d.x, l.y + u.y - d.y};
            } else if (i > 0) {
                pred = mesh.off[idx - 1];
            } else if (j > 0) {
                pred = mesh.off[idx - na];
            }
            mesh.off[idx] = pred;
            bool finderCorner = (i == 0 && j == 0) || (i == na - 1 && j == 0) || (i == 0 && j == na - 1);
            if (finderCorner) { mesh.off[idx] = P2{0, 0}; continue; }
            float mx = mesh.pos[i], my = mesh.pos[j];
            P2 c0, cx, cy;
            H.map(mx, my, c0.x, c0.y);
            H.map(mx + 1, my, cx.x, cx.y);
            H.map(mx, my + 1, cy.x, cy.y);
            P2 ux{cx.x - c0.x, cx.y - c0.y}, vy{cy.x - c0.x, cy.y - c0.y};
            P2 base{c0.x + pred.x, c0.y + pred.y};
            float bo = 0, bp = 0, best = -2;
            for (float oy = -1.0f; oy <= 1.0f; oy += 0.25f)
                for (float ox = -1.0f; ox <= 1.0f; ox += 0.25f) {
                    float sc = alignScore(im, P2{base.x + ox * ux.x + oy * vy.x, base.y + ox * ux.y + oy * vy.y}, ux, vy) -
                               0.02f * (std::fabs(ox) + std::fabs(oy));
                    if (sc > best) { best = sc; bo = ox; bp = oy; }
                }
            for (float step = 0.125f; step >= 0.06f; step *= 0.5f) {
                float co = bo, cp = bp;
                best = -2;
                for (int b = -1; b <= 1; b++)
                    for (int a = -1; a <= 1; a++) {
                        float ox = co + a * step, oy = cp + b * step;
                        float sc = alignScore(im, P2{base.x + ox * ux.x + oy * vy.x, base.y + ox * ux.y + oy * vy.y}, ux, vy);
                        if (sc > best) { best = sc; bo = ox; bp = oy; }
                    }
            }
            if (best > 0.5f) {
                mesh.off[idx] = P2{pred.x + bo * ux.x + bp * vy.x, pred.y + bo * ux.y + bp * vy.y};
                ok[idx] = 1;
                mesh.found++;
            }
        }
    return mesh.found * 2 >= na * na - 3;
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

// Blur-aware photometric calibration. For a range of blur widths the three
// finder patterns are predicted (template convolved with a Gaussian) and
// fitted to the grey samples with a per-finder gain and offset. The best
// width gives the blur estimate; the per-finder black / white levels are
// interpolated as planes over the symbol.
struct Calib {
    bool ok = false;
    float sigma = 0;     // blur estimate in modules
    float residual = 1;  // unexplained fraction of finder variance
};
enum { NSIG = 25 };
inline float sigmaAt(int i) { return 0.30f + 0.05f * i; }
struct FinderModel {
    float p[NSIG][3][49];  // predicted darkness of the 7x7 finder cores
    FinderModel() {
        for (int si = 0; si < NSIG; si++) {
            Kernel K = gaussKernel(sigmaAt(si));
            for (int f = 0; f < 3; f++) {
                // symbol interior lies towards +x/+y for TL, -x/+y for TR, +x/-y for BL
                int sx = f == 1 ? -1 : 1, sy = f == 2 ? -1 : 1;
                auto tval = [&](int dx, int dy) {
                    int ix = dx * sx, iy = dy * sy;  // interior-oriented offsets from the centre
                    if (ix < -3 || iy < -3) return 0.0f;                      // quiet zone
                    if (ix > 4 || iy > 4) return 0.5f;                        // unknown modules
                    int d = std::max(std::abs(ix), std::abs(iy));
                    return (d == 2 || d == 4) ? 0.0f : 1.0f;
                };
                for (int dy = -3; dy <= 3; dy++)
                    for (int dx = -3; dx <= 3; dx++) {
                        float acc = 0;
                        for (int j = -K.r; j <= K.r; j++)
                            for (int i = -K.r; i <= K.r; i++)
                                acc += K.k[i + K.r] * K.k[j + K.r] * tval(dx + i, dy + j);
                        p[si][f][(dy + 3) * 7 + (dx + 3)] = acc;
                    }
            }
        }
    }
};

Calib calibrate(const std::vector<float>& v, const VersionInfo& vi, std::vector<float>& zcal) {
    static const FinderModel model;
    const int N = vi.size;
    const int fx[3] = {3, N - 4, 3}, fy[3] = {3, 3, N - 4};
    Calib cal;
    float obs[3][49];
    double mo[3], vo[3];
    for (int f = 0; f < 3; f++) {
        double s = 0, ss = 0;
        for (int dy = -3; dy <= 3; dy++)
            for (int dx = -3; dx <= 3; dx++) {
                float o = v[(size_t)(fy[f] + dy) * N + fx[f] + dx];
                obs[f][(dy + 3) * 7 + dx + 3] = o;
                s += o; ss += o * o;
            }
        mo[f] = s / 49;
        vo[f] = ss / 49 - mo[f] * mo[f];
    }
    double best = 1e30;
    int bi = -1;
    float gain[3] = {0, 0, 0}, offs[3] = {0, 0, 0};
    for (int si = 0; si < NSIG; si++) {
        double sse = 0, sst = 0;
        float g[3], o[3];
        for (int f = 0; f < 3; f++) {
            const float* p = model.p[si][f];
            double sp = 0, spp = 0, spo = 0;
            for (int i = 0; i < 49; i++) { sp += p[i]; spp += p[i] * p[i]; spo += p[i] * obs[f][i]; }
            double mp = sp / 49, vp = spp / 49 - mp * mp, cov = spo / 49 - mp * mo[f];
            double a = cov / vp;
            g[f] = (float)a;
            o[f] = (float)(mo[f] - a * mp);
            sse += vo[f] - a * cov;
            sst += vo[f];
        }
        if (sst < 1e-6) return cal;
        double r = sse / sst;
        if (r < best) {
            best = r; bi = si;
            for (int f = 0; f < 3; f++) { gain[f] = g[f]; offs[f] = o[f]; }
        }
    }
    if (bi < 0) return cal;
    cal.sigma = sigmaAt(bi);
    cal.residual = (float)best;
    // gain = black - white must be clearly negative and similar for all finders
    float gmin = std::min(gain[0], std::min(gain[1], gain[2]));
    float gmax = std::max(gain[0], std::max(gain[1], gain[2]));
    if (gmax > -8.0f || gmin < 3.0f * gmax || best > 0.5) return cal;
    // planes through the three finder centres: level(x,y) = L0 + (x-3)/(N-7)*(L1-L0) + (y-3)/(N-7)*(L2-L0)
    const float inv = 1.0f / (N - 7);
    zcal.resize((size_t)N * N);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float tx = (x - 3) * inv, ty = (y - 3) * inv;
            float white = offs[0] + tx * (offs[1] - offs[0]) + ty * (offs[2] - offs[0]);
            float gn = gain[0] + tx * (gain[1] - gain[0]) + ty * (gain[2] - gain[0]);
            gn = std::min(gn, 0.4f * gmax);
            float z = (v[(size_t)y * N + x] - white) / gn;
            zcal[(size_t)y * N + x] = std::min(1.5f, std::max(-0.5f, z));
        }
    cal.ok = true;
    return cal;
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

bool decodeDirect(const std::vector<float>& z, const VersionInfo& vi, Result& res) {
    std::vector<float> soft(z.size());
    for (size_t i = 0; i < z.size(); i++) soft[i] = z[i] - 0.5f;
    return decodeSoft(soft, vi, true, res);
}

// Deconvolve the darkness z with blur widths around `sigma` and decode.
bool decodeDeblur(const std::vector<float>& z, const VersionInfo& vi, float sigma, int tries, Result& res) {
    const int iters = 60;
    const float delta[3] = {0.0f, 0.1f, -0.1f};
    std::vector<float> x, soft(z.size());
    for (int t = 0; t < tries && t < 3; t++) {
        float sg = sigma + delta[t];
        if (sg < 0.3f) continue;
        deconvolve(z.data(), vi, sg, iters, x);
        for (size_t k = 0; k < x.size(); k++) soft[k] = x[k] - 0.5f;
        if (decodeSoft(soft, vi, false, res)) return true;
    }
    return false;
}

struct Collected {
    int version;
    float score;
    float sigma;
    float quad[8];
    std::vector<float> z;
};

struct FitEntry { int finder, bin; P2 c, au, av; float score; };
struct Tried { P2 tl, tr, bl, br; int ver; };
struct Ctx {
    Img im;
    Options opt;
    std::vector<Collected>* collect = nullptr;
    std::vector<Tried> tried;   // hypotheses that already went through the full pipeline
    int heavyBudget = 0;        // remaining refine + deblur attempts
    int heavyBudgetInit = 0;
    float noise = 0;            // estimated sensor noise sigma of the input
    std::vector<FitEntry> microCand;  // finders to try as Micro QR symbols
    bool lastPlausible = true;  // did the last tryVersion pass the function pattern check?
    bool allowPairs = false;    // also try symbols with a hidden finder (second pass)
    bool trace = false;
};
#define TRACE(...) do { if (c.trace) fprintf(stderr, __VA_ARGS__); } while (0)

// Try one version hypothesis for a finder triple. `br` is the predicted image
// position of module (N-3.5, N-3.5). `hint` receives a version decoded from the
// version information bits (0 if none).
bool tryVersion(Ctx& c, P2 tl, P2 tr, P2 bl, P2 br, int ver, bool directOnly, Result& res, int& hint) {
    hint = 0;
    const VersionInfo& vi = versionInfo(ver);
    const TPts& tp = templatePts(ver);
    const int N = vi.size;
    const Img& im = c.im;
    float msPx = 0.5f * (std::hypot(tr.x - tl.x, tr.y - tl.y) + std::hypot(bl.x - tl.x, bl.y - tl.y)) / (N - 7);
    float q[8];
    {
        const P2 mp[4] = {{3.5f, 3.5f}, {N - 3.5f, 3.5f}, {3.5f, N - 3.5f}, {N - 3.5f, N - 3.5f}};
        const P2 ip[4] = {tl, tr, bl, br};
        if (!quadFromPoints(mp, ip, N, q)) return false;
    }
    // keep the whole symbol roughly inside the image
    for (int i = 0; i < 4; i++) {
        float m = 4 * msPx;
        if (q[2 * i] < -m || q[2 * i + 1] < -m || q[2 * i] > im.w + m || q[2 * i + 1] > im.h + m) return false;
    }
    Homog H;
    if (!quadToHomog(q, N, H)) return false;
    // cheap plausibility check before any search or full sampling
    c.lastPlausible = false;
    if (funcScore(im, H, tp, 1) < 0.15f) return false;
    c.lastPlausible = true;
    if (ver >= 2) {
        P2 guess, gx, gy;
        H.map(N - 6.5f, N - 6.5f, guess.x, guess.y);
        H.map(N - 5.5f, N - 6.5f, gx.x, gx.y);
        H.map(N - 6.5f, N - 5.5f, gy.x, gy.y);
        P2 ux{gx.x - guess.x, gx.y - guess.y}, vy{gy.x - guess.x, gy.y - guess.y};
        float radius = std::min(6.0f, std::max(2.0f, N * 0.08f));
        float as = findAlignment(im, guess, ux, vy, radius);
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
    auto finish = [&](const char* stage) {
        memcpy(res.corners, q, sizeof(q));
        res.framesUsed = 1;
        TRACE("  v%d decoded (%s)\n", ver, stage);
        return true;
    };
    float timing = templateScore(im, H, tp.tx.data(), tp.ty.data(), tp.tt.data(), nullptr, (int)tp.tx.size(), 1);
    Mesh mesh;
    if (timing > 0.3f) {
        sampleGrid(im, H, N, msPx, samples);
        normalizeSamples(samples, N, z);
        if (decodeDirect(z, vi, res)) return finish("direct");
        if (ver >= 7 && !directOnly && buildMesh(im, H, vi, mesh)) {
            sampleGrid(im, H, N, msPx, samples, &mesh);
            normalizeSamples(samples, N, z);
            if (decodeDirect(z, vi, res)) return finish("mesh");
        }
    }
    if (directOnly) return false;
    for (const Tried& t : c.tried) {
        float tol = 0.35f * msPx + 0.3f;
        if (t.ver == ver && std::hypot(t.tl.x - tl.x, t.tl.y - tl.y) < tol &&
            std::hypot(t.tr.x - tr.x, t.tr.y - tr.y) < tol && std::hypot(t.bl.x - bl.x, t.bl.y - bl.y) < tol &&
            std::hypot(t.br.x - br.x, t.br.y - br.y) < 2 * tol)
            return false;
    }
    if (c.heavyBudget <= 0) return false;
    c.heavyBudget -= std::max(1, (N * N) / 4000);  // cost grows with the symbol area
    c.tried.push_back({tl, tr, bl, br, ver});

    float score = refineQuad(im, q, N, tp, msPx);
    TRACE("  v%d refine score %.3f ms %.2f\n", ver, score, msPx);
    if (score < 0.25f) return false;
    if (!quadToHomog(q, N, H)) return false;
    const Mesh* useMesh = (ver >= 7 && buildMesh(im, H, vi, mesh)) ? &mesh : nullptr;
    TRACE("  v%d mesh %s (%d nodes)\n", ver, useMesh ? "on" : "off", mesh.found);
    sampleGrid(im, H, N, msPx, samples, useMesh);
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
    if (decodeDirect(z, vi, res)) return finish("refined");
    std::vector<float> zcal;
    Calib cal = calibrate(samples, vi, zcal);
    TRACE("  v%d calib ok %d sigma %.2f residual %.3f\n", ver, cal.ok, cal.sigma, cal.residual);
    const std::vector<float>& zb = cal.ok ? zcal : z;
    if (cal.ok) {
        if (decodeDirect(zcal, vi, res)) return finish("calibrated");
        // deconvolution only pays off when the finders are well explained by a blur model
        if (cal.sigma > 0.4f && decodeDeblur(zcal, vi, cal.sigma, c.opt.effort >= 2 ? 3 : 2, res))
            return finish("deblurred");
    }
    if (c.collect && score > 0.35f) {
        Collected col;
        col.version = ver;
        col.score = score;
        col.sigma = cal.sigma;
        memcpy(col.quad, q, sizeof(q));
        col.z = zb;
        c.collect->push_back(std::move(col));
    }
    return false;
}


// Local affine frame of finder `idx`, started with the u axis along (dx, dy).
// A converged fit does not depend on the orientation it was started from, so
// good fits are shared; poor ones are retried from at most three orientations.
const FitEntry& finderFit(Ctx& c, const std::vector<Finder>& fs, std::vector<FitEntry>& fits, int idx, float dx,
                          float dy, bool blob) {
    const float PI = 3.14159265f;
    int bin = (int)std::floor((std::atan2(dy, dx) + PI) / (PI / 12)) % 6;  // 15 degree bins mod 90
    int hit = -1, best = -1, n = 0;
    for (size_t i = 0; i < fits.size(); i++) {
        if (fits[i].finder != idx) continue;
        n++;
        if (best < 0 || fits[i].score > fits[best].score) best = (int)i;
        if (fits[i].bin == bin) hit = (int)i;
    }
    if (best >= 0 && (fits[best].score >= 0.6f || n >= (blob ? 2 : 3))) return fits[best];
    if (hit >= 0) return fits[hit];
    float len = std::hypot(dx, dy);
    dx /= len; dy /= len;
    auto start = [&](float scale) {
        FitEntry t;
        t.finder = idx; t.bin = bin;
        t.c = P2{fs[idx].x, fs[idx].y};
        // the run-length module size is measured along the image axes
        float fm = fs[idx].ms * scale * std::max(std::fabs(dx), std::fabs(dy));
        t.au = P2{dx * fm, dy * fm};
        t.av = P2{-t.au.y, t.au.x};
        t.score = 0;
        return t;
    };
    FitEntry e;
    if (!blob) {
        e = start(1.0f);
        e.score = fitFinder(c.im, e.c, e.au, e.av);
    } else {
        // blob detections carry only a coarse scale: fit from several
        static const float scales[4] = {1.0f, 1.5f, 2.2f, 0.7f};
        e.score = -1;
        for (int k = 0; k < 4; k++) {
            FitEntry t = start(scales[k]);
            t.score = fitFinder(c.im, t.c, t.au, t.av, true);
            if (t.score > e.score) e = t;
            if (e.score > 0.7f) break;
        }
    }
    fits.push_back(e);
    return fits.back();
}

// pick the frame axis closest to direction (dx, dy), pointing the same way
inline P2 axisAlong(const FitEntry& f, float dx, float dy) {
    P2 a = f.au, b = f.av;
    if (std::fabs(a.x * dx + a.y * dy) < std::fabs(b.x * dx + b.y * dy)) a = b;
    if (a.x * dx + a.y * dy < 0) a = P2{-a.x, -a.y};
    return a;
}

// Decode attempts for a registered geometry: finder centres tl/tr/bl, the
// predicted position `br` of module (N-3.5, N-3.5) and a version estimate.
// Versions are ranked by how well the timing patterns fit.
bool tryGeometry(Ctx& c, P2 tl, P2 tr, P2 bl, P2 br, int vEst, float minTiming, Result& res) {
    const Img& im = c.im;
    struct VC { int ver; float score; };
    VC vc[5];
    int nv = 0;
    float bestTiming = -1;
    for (int d = -2; d <= 2; d++) {
        int ver = vEst + d;
        if (ver < 1 || ver > 40) continue;
        int N = ver * 4 + 17;
        const TPts& tp = templatePts(ver);
        float q[8];
        const P2 mp[4] = {{3.5f, 3.5f}, {N - 3.5f, 3.5f}, {3.5f, N - 3.5f}, {N - 3.5f, N - 3.5f}};
        const P2 ip[4] = {tl, tr, bl, br};
        Homog H;
        if (!quadFromPoints(mp, ip, N, q) || !quadToHomog(q, N, H)) continue;
        float sc = templateScore(im, H, tp.tx.data(), tp.ty.data(), tp.tt.data(), nullptr, (int)tp.tx.size(), 1);
        bestTiming = std::max(bestTiming, sc);
        sc += d == 0 ? 0.12f : (std::abs(d) == 1 ? 0.04f : 0.0f);
        vc[nv++] = {ver, sc};
    }
    if (bestTiming < minTiming) return false;
    for (int i = 1; i < nv; i++)
        for (int j = i; j > 0 && vc[j].score > vc[j - 1].score; j--) std::swap(vc[j], vc[j - 1]);
    int maxTry = c.opt.effort == 0 ? 1 : (c.opt.effort == 1 ? 2 : 3);
    int tried[8], nt = 0, hint = 0;
    for (int i = 0; i < nv && i < maxTry; i++) {
        tried[nt++] = vc[i].ver;
        if (tryVersion(c, tl, tr, bl, br, vc[i].ver, false, res, hint)) return true;
        if (hint) {
            bool seen = false;
            for (int k = 0; k < nt; k++) seen |= tried[k] == hint;
            if (!seen) {
                int h2 = 0;
                tried[nt++] = hint;
                if (tryVersion(c, tl, tr, bl, br, hint, false, res, h2)) return true;
            }
        }
    }
    return false;
}

// Decode attempt for a finder triple (indices a = top-left, b = top-right,
// c = bottom-left into fs).
bool tryTriple(Ctx& c, const std::vector<Finder>& fs, std::vector<FitEntry>& fits, int ia, int ib, int ic,
               bool blob, Result& res) {
    P2 tl{fs[ia].x, fs[ia].y}, tr{fs[ib].x, fs[ib].y}, bl{fs[ic].x, fs[ic].y};
    float ms = (fs[ia].ms + fs[ib].ms + fs[ic].ms) / 3;
    float ux = tr.x - tl.x, uy = tr.y - tl.y, vx = bl.x - tl.x, vy = bl.y - tl.y;
    float du = std::hypot(ux, uy), dv = std::hypot(vx, vy);
    float m = ms * std::max(std::fabs(ux), std::fabs(uy)) / du;
    int hint = 0;
    // Stage A: cheapest possible attempt (parallelogram, nominal version).
    if (!blob) {
        int vA = (int)std::lround((0.5f * (du + dv) / m + 7 - 17) / 4);
        vA = std::min(40, std::max(1, vA));
        P2 para{tr.x + bl.x - tl.x, tr.y + bl.y - tl.y};
        c.lastPlausible = true;
        if (tryVersion(c, tl, tr, bl, para, vA, true, res, hint)) return true;
        // Three finders of similar size that do not even roughly look like a
        // symbol together are dropped here (strong perspective goes on: its
        // parallelogram guess is too crude to judge by).
        float mn = std::min(fs[ia].ms, std::min(fs[ib].ms, fs[ic].ms));
        float mx = std::max(fs[ia].ms, std::max(fs[ib].ms, fs[ic].ms));
        if (!c.lastPlausible && mx < 1.35f * mn) return false;
    }
    // Stage B: local affine frame of every finder (precise centres and module vectors).
    const int idx[3] = {ia, ib, ic};
    P2 cen[3], au[3], av[3];
    float minFit = 1;
    for (int i = 0; i < 3; i++) {
        const FitEntry& f = finderFit(c, fs, fits, idx[i], ux, uy, blob);
        cen[i] = f.c;
        au[i] = axisAlong(f, ux, uy);
        av[i] = axisAlong(f, vx, vy);
        minFit = std::min(minFit, f.score);
    }
    if (minFit < (blob ? 0.4f : 0.5f)) {
        TRACE(" triple (%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f) rejected: fit %.2f\n", tl.x, tl.y, tr.x, tr.y, bl.x, bl.y, minFit);
        return false;
    }
    tl = cen[0]; tr = cen[1]; bl = cen[2];
    ux = tr.x - tl.x; uy = tr.y - tl.y; vx = bl.x - tl.x; vy = bl.y - tl.y;
    du = std::hypot(ux, uy); dv = std::hypot(vx, vy);
    float mu = 0.5f * (std::hypot(au[0].x, au[0].y) + std::hypot(au[1].x, au[1].y));
    float mv = 0.5f * (std::hypot(av[0].x, av[0].y) + std::hypot(av[2].x, av[2].y));
    float nEst = 0.5f * (du / mu + dv / mv) + 7;
    int vEst = (int)std::lround((nEst - 17) / 4);
    vEst = std::min(40, std::max(1, vEst));
    // fourth point: intersect the right edge direction (from TR) with the
    // bottom edge direction (from BL); fall back to the parallelogram.
    P2 para{tr.x + bl.x - tl.x, tr.y + bl.y - tl.y};
    P2 br = para;
    {
        float d1x = av[1].x, d1y = av[1].y, d2x = au[2].x, d2y = au[2].y;
        float den = d1x * d2y - d1y * d2x;
        if (std::fabs(den) > 1e-6f) {
            float t = ((bl.x - tr.x) * d2y - (bl.y - tr.y) * d2x) / den;
            P2 x{tr.x + t * d1x, tr.y + t * d1y};
            if (std::hypot(x.x - para.x, x.y - para.y) < 0.45f * std::max(du, dv)) br = x;
        }
    }
    TRACE(" triple (%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f) ms %.2f fit %.2f nEst %.1f v%d\n", tl.x, tl.y, tr.x, tr.y,
          bl.x, bl.y, 0.5f * (mu + mv), minFit, nEst, vEst);
    if (tryGeometry(c, tl, tr, bl, br, vEst, -2.0f, res)) return true;
    if (c.opt.effort <= 0) return false;
    // Second opinion on the perspective: homography through the outline
    // corners of all three finder frames (12 points). The relative size of
    // the finders carries the foreshortening that three centres cannot.
    {
        const int N = vEst * 4 + 17;
        const float fx[3] = {3.5f, N - 3.5f, 3.5f}, fy[3] = {3.5f, 3.5f, N - 3.5f};
        P2 mp[12], ip[12];
        int n = 0;
        // image coordinates relative to the top-left centre for conditioning
        for (int i = 0; i < 3; i++)
            for (int sy = -1; sy <= 1; sy += 2)
                for (int sx = -1; sx <= 1; sx += 2) {
                    mp[n] = P2{(fx[i] + 3.5f * sx) / N, (fy[i] + 3.5f * sy) / N};
                    ip[n] = P2{cen[i].x + 3.5f * (sx * au[i].x + sy * av[i].x) - tl.x,
                               cen[i].y + 3.5f * (sx * au[i].y + sy * av[i].y) - tl.y};
                    n++;
                }
        double h[8];
        if (fitHomography(mp, ip, n, h)) {
            auto map = [&](float mx, float my) {
                double u = mx / N, v = my / N, w = h[6] * u + h[7] * v + 1;
                return P2{(float)((h[0] * u + h[1] * v + h[2]) / w) + tl.x, (float)((h[3] * u + h[4] * v + h[5]) / w) + tl.y};
            };
            P2 b2 = map(N - 3.5f, N - 3.5f);
            if (std::hypot(b2.x - br.x, b2.y - br.y) > 0.5f * mu &&
                std::hypot(b2.x - para.x, b2.y - para.y) < 0.6f * std::max(du, dv)) {
                TRACE("  12-point perspective: fourth point moved %.1f px\n", std::hypot(b2.x - br.x, b2.y - br.y));
                if (tryGeometry(c, map(3.5f, 3.5f), map(N - 3.5f, 3.5f), map(3.5f, N - 3.5f), b2, vEst, -2.0f, res))
                    return true;
            }
        }
    }
    return false;
}

// A symbol with one finder pattern hidden (dirt, glare, a sticker): two
// finders with their local frames still fix the grid. The pair is either one
// side of the symbol or its TR-BL diagonal; each reading predicts where the
// hidden finder would be.
bool tryPair(Ctx& c, const std::vector<Finder>& fs, std::vector<FitEntry>& fits, int ia, int ib, Result& res) {
    float dx = fs[ib].x - fs[ia].x, dy = fs[ib].y - fs[ia].y;
    const FitEntry* fa = &finderFit(c, fs, fits, ia, dx, dy, false);
    if (fa->score < 0.6f) fa = &finderFit(c, fs, fits, ia, dx - dy, dx + dy, false);  // start 45 degrees off
    TRACE(" pair (%.1f,%.1f)-(%.1f,%.1f) fit A %.2f\n", fs[ia].x, fs[ia].y, fs[ib].x, fs[ib].y, fa->score);
    if (fa->score < 0.6f) return false;
    FitEntry A = *fa;
    const FitEntry* fb = &finderFit(c, fs, fits, ib, A.au.x, A.au.y, false);
    if (fb->score < 0.6f) return false;
    FitEntry B = *fb;
    dx = B.c.x - A.c.x; dy = B.c.y - A.c.y;
    // offset of B in A's frame, in modules
    float det = A.au.x * A.av.y - A.au.y * A.av.x;
    if (std::fabs(det) < 1e-6f) return false;
    float al = (dx * A.av.y - dy * A.av.x) / det, be = (A.au.x * dy - A.au.y * dx) / det;
    float aa = std::fabs(al), ab = std::fabs(be);
    TRACE("  fit B %.2f offset %.1f, %.1f modules\n", B.score, al, be);
    struct Hyp { P2 tl, tr, bl; float n; };
    Hyp hyp[4];
    int nh = 0;
    auto add = [&](P2 tl, P2 p, P2 q, float n) {  // order p, q so that the symbol is not mirrored
        float cr = (p.x - tl.x) * (q.y - tl.y) - (p.y - tl.y) * (q.x - tl.x);
        hyp[nh++] = cr > 0 ? Hyp{tl, p, q, n} : Hyp{tl, q, p, n};
    };
    if (std::min(aa, ab) < 0.12f * std::max(aa, ab)) {
        // side of the symbol: the hidden finder is across from A or from B, on either side
        float n = std::max(aa, ab);
        P2 w = aa > ab ? A.av : A.au;       // module vector perpendicular to the side at A
        P2 wb = axisAlong(B, w.x, w.y);     // same direction in B's frame
        for (int s = -1; s <= 1; s += 2) {
            P2 ma{A.c.x + s * n * w.x, A.c.y + s * n * w.y};
            P2 mb{B.c.x + s * n * wb.x, B.c.y + s * n * wb.y};
            add(A.c, B.c, ma, n);
            add(B.c, A.c, mb, n);
        }
    } else if (std::min(aa, ab) > 0.8f * std::max(aa, ab)) {
        // diagonal: A and B are top-right and bottom-left
        float n = 0.5f * (aa + ab);
        add(P2{A.c.x + al * A.au.x, A.c.y + al * A.au.y}, A.c, B.c, n);
        add(P2{A.c.x + be * A.av.x, A.c.y + be * A.av.y}, A.c, B.c, n);
    } else {
        return false;
    }
    for (int i = 0; i < nh; i++) {
        const Hyp& h = hyp[i];
        int vEst = (int)std::lround((h.n + 7 - 17) / 4);
        if (vEst < 1 || vEst > 40) continue;
        P2 br{h.tr.x + h.bl.x - h.tl.x, h.tr.y + h.bl.y - h.tl.y};
        TRACE(" pair hypothesis (%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f) n %.1f\n", h.tl.x, h.tl.y, h.tr.x, h.tr.y, h.bl.x,
              h.bl.y, h.n);
        // the timing patterns must support the hypothesis before any heavy work
        if (tryGeometry(c, h.tl, h.tr, h.bl, br, vEst, 0.35f, res)) return true;
    }
    return false;
}

// Micro QR: a single finder pattern in the top-left corner. Its fitted frame
// gives position, scale and orientation up to the four rotations; the timing
// patterns along the two outer edges select rotation and size.
bool tryMicro(Ctx& c, const FitEntry& f, Result& res) {
    const Img& im = c.im;
    struct Cand { float score; int rot, m; };
    Cand cand[16];
    int nc = 0;
    const float msPx = 0.5f * (std::hypot(f.au.x, f.au.y) + std::hypot(f.av.x, f.av.y));
    auto quad = [&](int rot, int N, float q[8]) {
        P2 u = f.au, v = f.av;
        if (u.x * v.y - u.y * v.x < 0) v = P2{-v.x, -v.y};  // right-handed frame
        for (int r = 0; r < rot; r++) { P2 t = u; u = v; v = P2{-t.x, -t.y}; }
        const float cx[4] = {0, (float)N, (float)N, 0}, cy[4] = {0, 0, (float)N, (float)N};
        for (int i = 0; i < 4; i++) {
            q[2 * i] = f.c.x + (cx[i] - 3.5f) * u.x + (cy[i] - 3.5f) * v.x;
            q[2 * i + 1] = f.c.y + (cx[i] - 3.5f) * u.y + (cy[i] - 3.5f) * v.y;
        }
    };
    for (int rot = 0; rot < 4; rot++)
        for (int m = 1; m <= 4; m++) {
            const VersionInfo& vi = versionInfo(40 + m);
            const TPts& tp = templatePts(40 + m);
            float q[8];
            Homog H;
            quad(rot, vi.size, q);
            if (!quadToHomog(q, vi.size, H)) continue;
            float timing = templateScore(im, H, tp.tx.data(), tp.ty.data(), tp.tt.data(), nullptr, (int)tp.tx.size(), 1);
            if (timing < 0.45f) continue;
            cand[nc++] = {funcScore(im, H, tp, 1) + 0.5f * timing, rot, m};
        }
    for (int i = 1; i < nc; i++)
        for (int j = i; j > 0 && cand[j].score > cand[j - 1].score; j--) std::swap(cand[j], cand[j - 1]);
    TRACE(" micro: %d candidates, best rot %d M%d score %.2f\n", nc, nc ? cand[0].rot : -1, nc ? cand[0].m : 0, nc ? cand[0].score : 0.0f);
    std::vector<float> samples, z, soft;
    for (int i = 0; i < nc && i < 8; i++) {
        const VersionInfo& vi = versionInfo(40 + cand[i].m);
        const TPts& tp = templatePts(40 + cand[i].m);
        const int N = vi.size;
        float q[8];
        Homog H;
        quad(cand[i].rot, N, q);
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) {
                if (i >= 4) break;  // refinement only for the best hypotheses
                if (refineQuad(im, q, N, tp, msPx) < 0.5f) break;
            }
            if (!quadToHomog(q, N, H)) break;
            sampleGrid(im, H, N, msPx, samples);
            normalizeSamples(samples, N, z);
            soft.resize(z.size());
            for (size_t k = 0; k < z.size(); k++) soft[k] = z[k] - 0.5f;
            Decoded dec;
            int sym = 0, mask = 0;
            if (decodeMicroSoft(soft.data(), vi, dec, sym, mask)) {
                res.bytes = dec.bytes;
                res.eci = -1;
                res.version = cand[i].m;
                res.micro = true;
                res.ecLevel = "-LMLMLMQ"[sym];
                res.mask = mask;
                res.mirrored = false;
                res.framesUsed = 1;
                memcpy(res.corners, q, sizeof(q));
                TRACE("  micro M%d decoded\n", cand[i].m);
                return true;
            }
        }
    }
    return false;
}

struct Triple { int a, b, c; float score; };

// Enumerate plausible finder triples (a = top-left), best first.
void buildTriples(const std::vector<Finder>& f, const std::vector<float>& qual, const std::vector<char>& used,
                  bool blob, size_t keep, std::vector<Triple>& out) {
    out.clear();
    const int n = (int)f.size();
    std::vector<int> nb;
    std::vector<std::pair<float, int>> cand;
    const size_t maxNb = n > 64 ? 20 : 64;  // crowded scenes: nearest neighbours only
    for (int a = 0; a < n; a++) {
        if (used[a]) continue;
        // candidates for the two other corners of a symbol whose top-left is a
        cand.clear();
        for (int j = 0; j < n; j++) {
            if (j == a || used[j]) continue;
            float r = f[j].ms / f[a].ms;
            if (!blob && (r > 3.2f || r < 1 / 3.2f)) continue;
            float d = std::hypot(f[j].x - f[a].x, f[j].y - f[a].y);
            float nm = d / (0.5f * (f[j].ms + f[a].ms));
            if (!blob && (nm < 9 || nm > 250)) continue;
            // rank by support first (true finders are confirmed by many scan
            // lines), then by distance
            cand.push_back({d * (1.0f + 20.0f * (1.0f - qual[j])), j});
        }
        if (cand.size() > maxNb) {
            std::partial_sort(cand.begin(), cand.begin() + maxNb, cand.end());
            cand.resize(maxNb);
        }
        nb.clear();
        for (const auto& cd : cand) nb.push_back(cd.second);
        for (size_t p = 0; p < nb.size(); p++)
            for (size_t q = p + 1; q < nb.size(); q++) {
                int b = nb[p], c = nb[q];
                float ux = f[b].x - f[a].x, uy = f[b].y - f[a].y;
                float vx = f[c].x - f[a].x, vy = f[c].y - f[a].y;
                float lu = std::hypot(ux, uy), lv = std::hypot(vx, vy);
                float ratio = std::min(lu, lv) / std::max(lu, lv);
                if (ratio < 0.4f) continue;
                float cosang = (ux * vx + uy * vy) / (lu * lv);
                if (std::fabs(cosang) > 0.6f) continue;
                float msMin = std::min(f[a].ms, std::min(f[b].ms, f[c].ms));
                float msMax = std::max(f[a].ms, std::max(f[b].ms, f[c].ms));
                if (!blob && msMax > 3.2f * msMin) continue;
                if (ux * vy - uy * vx < 0) std::swap(b, c);
                float ql = (qual[a] + qual[b] + qual[c]) / 3;
                float nmod = 0.5f * (lu + lv) / ((f[a].ms + f[b].ms + f[c].ms) / 3);
                // compact, square, well supported triples first
                float score = (1 - ratio) + std::fabs(cosang) + 1.5f * (1 - ql) + 0.006f * nmod;
                if (!blob) score += 0.5f * (msMax / msMin - 1);
                out.push_back({a, b, c, score});
            }
    }
    auto cmp = [](const Triple& x, const Triple& y) { return x.score < y.score; };
    if (out.size() > keep) {
        std::partial_sort(out.begin(), out.begin() + keep, out.end(), cmp);
        out.resize(keep);
    } else {
        std::sort(out.begin(), out.end(), cmp);
    }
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
    std::vector<Finder> fs;
    auto t0 = std::chrono::steady_clock::now();
    double tBin = 0;
    if (binMode < 0) {
        findFindersBlob(det, fs);
    } else {
        std::vector<uint8_t> bin;
        // noise left in this detection image: halved per pyramid level, about a
        // third after the 3x3 smoothing
        float dn = c.noise * std::min(1.0f, scale);
        if (scale == 1.0f && det.d != c.im.d) dn *= 0.4f;
        if (binMode == 0) binarize(det, bin, dn);
        else binarizeMean(det, bin, binMode);
        tBin = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        findFinders(bin.data(), det.w, det.h, fs);
    }
    TRACE("scale %.3f bin %d (%dx%d): %zu finders, binarize %.2f ms, total detect %.2f ms\n", scale, binMode, det.w,
          det.h, fs.size(), tBin, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (c.trace && binMode < 0)
        for (const Finder& f : fs) TRACE("   blob (%.1f,%.1f) s %.2f\n", f.x, f.y, f.ms);
    if (fs.empty()) return false;
    // quality: fraction of the expected confirming scan lines (3 modules high)
    auto quality = [](const Finder& f) { return std::min(1.0f, f.count / (2.5f * f.ms)); };
    // check the candidates against the grey image when there are many, and
    // always in fast mode (keeps frames without a symbol cheap)
    const bool crowded = binMode >= 0 && (fs.size() > 24 || c.opt.effort == 0);
    const size_t maxF = (c.opt.multi || crowded) ? 240 : 40;
    if (fs.size() > maxF) {
        std::partial_sort(fs.begin(), fs.begin() + maxF, fs.end(), [&](const Finder& a, const Finder& b) {
            float qa = quality(a), qb = quality(b);
            return qa != qb ? qa > qb : a.count > b.count;
        });
        fs.resize(maxF);
    }
    std::vector<float> qual(fs.size());
    float inv = 1.0f / scale;
    for (size_t i = 0; i < fs.size(); i++) {
        qual[i] = quality(fs[i]);
        fs[i].x *= inv; fs[i].y *= inv; fs[i].ms *= inv;
    }
    std::vector<FitEntry> fits;
    if (binMode < 0) {
        // Blob candidates: keep the few that resemble a (blurred) finder at
        // some scale, and take over that scale.
        std::vector<std::pair<float, int>> order;
        for (size_t i = 0; i < fs.size(); i++) {
            float bs = 1.0f;
            float sc = screenFinder(c.im, fs[i].x, fs[i].y, fs[i].ms, true, &bs);
            if (sc < 0.12f) continue;
            order.push_back({-sc, (int)i});
        }
        std::sort(order.begin(), order.end());
        if (order.size() > 12) order.resize(12);
        std::vector<Finder> f2;
        std::vector<float> q2;
        for (const auto& o : order) { f2.push_back(fs[o.second]); q2.push_back(std::min(1.0f, -o.first + 0.3f)); }
        TRACE(" blob screen: %zu of %zu kept\n", f2.size(), fs.size());
        fs.swap(f2);
        qual.swap(q2);
        if (fs.size() < 3) return false;
    }
    if (crowded) {
        // Textured scenes and dense symbols produce many accidental 1:1:3:1:1
        // hits. Check every candidate against the grey image and keep the
        // convincing ones.
        std::vector<Finder> keepF;
        std::vector<float> keepQ;
        for (size_t i = 0; i < fs.size(); i++) {
            float sc = screenFinder(c.im, fs[i].x, fs[i].y, fs[i].ms);
            if (sc < (fs.size() > 24 ? 0.4f : 0.3f)) continue;
            keepF.push_back(fs[i]);
            keepQ.push_back(std::min(1.0f, sc * qual[i] + 0.2f));
        }
        TRACE(" crowded: %zu of %zu candidates pass the template check\n", keepF.size(), fs.size());
        fs.swap(keepF);
        qual.swap(keepQ);
        if (fs.empty()) return false;
        if (!c.opt.multi && fs.size() > 40) {  // keep the best supported
            std::vector<int> order(fs.size());
            for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
            std::sort(order.begin(), order.end(), [&](int x, int y) { return fs[x].count > fs[y].count; });
            order.resize(40);
            std::vector<Finder> f2; std::vector<float> q2;
            for (int o : order) { f2.push_back(fs[o]); q2.push_back(qual[o]); }
            fs.swap(f2); qual.swap(q2);
        }
    }
    std::vector<char> used(fs.size(), 0);
    // finders that belong to symbols decoded at another scale
    auto inside = [](const Result& r, float x, float y) {
        bool pos = false, neg = false;
        for (int i = 0; i < 4; i++) {
            int j = (i + 1) & 3;
            float cr = (r.corners[2 * j] - r.corners[2 * i]) * (y - r.corners[2 * i + 1]) -
                       (r.corners[2 * j + 1] - r.corners[2 * i + 1]) * (x - r.corners[2 * i]);
            if (cr > 0) pos = true; else neg = true;
        }
        return !(pos && neg);
    };
    for (size_t i = 0; i < fs.size(); i++)
        for (const Result& r : results)
            if (inside(r, fs[i].x, fs[i].y)) used[i] = 1;
    int maxTry = c.opt.effort == 0 ? 6 : (c.opt.effort == 1 ? 30 : 80);
    if (binMode < 0) maxTry = 30;  // blob triples are expensive to verify
    if (c.opt.multi) maxTry += 2 * (int)fs.size();
    std::vector<Triple> tr;
    buildTriples(fs, qual, used, binMode < 0, (size_t)maxTry * 6 + 200, tr);
    TRACE(" %zu triples, built at %.2f ms\n", tr.size(),
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    int tries = 0;
    for (const Triple& t : tr) {
        if (used[t.a] || used[t.b] || used[t.c]) continue;
        if (tries++ >= maxTry) break;
        Result r;
        if (tryTriple(c, fs, fits, t.a, t.b, t.c, binMode < 0, r)) {
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            for (size_t i = 0; i < fs.size(); i++)
                if (inside(r, fs[i].x, fs[i].y)) used[i] = 1;
            used[t.a] = used[t.b] = used[t.c] = 1;
            if (!dup) results.push_back(std::move(r));
            if (!c.opt.multi) return true;
            c.heavyBudget = c.heavyBudgetInit;  // every further symbol gets a fresh budget
        }
    }
    TRACE(" %d tries, level done at %.2f ms\n", tries,
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    // Symbols with a hidden finder: pairs of well supported finders.
    if (binMode >= 0 && c.allowPairs) {
        std::vector<int> good;
        for (size_t i = 0; i < fs.size(); i++)
            if (!used[i] && qual[i] >= 0.5f && fs[i].ms * scale >= 1.5f) good.push_back((int)i);
        std::sort(good.begin(), good.end(), [&](int a, int b) { return fs[a].count > fs[b].count; });
        if (good.size() > 6) good.resize(6);
        if (c.trace)
            for (size_t i = 0; i < fs.size(); i++)
                TRACE("   finder (%.1f,%.1f) ms %.2f count %d q %.2f used %d\n", fs[i].x, fs[i].y, fs[i].ms, fs[i].count, qual[i], used[i]);
        for (size_t i = 0; i < good.size(); i++)
            for (size_t j = i + 1; j < good.size(); j++) {
                int a = good[i], b = good[j];
                if (used[a] || used[b]) continue;
                float r = fs[a].ms / fs[b].ms;
                if (r > 1.6f || r < 1 / 1.6f) continue;
                Result r2;
                if (tryPair(c, fs, fits, a, b, r2)) {
                    bool dup = false;
                    for (const Result& o : results) dup |= sameSymbol(o, r2);
                    for (size_t k = 0; k < fs.size(); k++)
                        if (inside(r2, fs[k].x, fs[k].y)) used[k] = 1;
                    used[a] = used[b] = 1;
                    if (!dup) results.push_back(std::move(r2));
                    if (!c.opt.multi) return true;
                    c.heavyBudget = c.heavyBudgetInit;
                }
            }
    }
    // Micro QR: remember the remaining well supported finders; they are tried
    // once the regular search of this pass has finished (see runMicro).
    if (c.opt.micro && binMode >= 0) {
        int added = 0;
        for (size_t i = 0; i < fs.size() && added < 8; i++) {
            if (used[i] || qual[i] < 0.5f) continue;
            const FitEntry* f = &finderFit(c, fs, fits, (int)i, 1.0f, 0.0f, false);
            if (f->score < 0.6f) f = &finderFit(c, fs, fits, (int)i, 1.0f, 1.0f, false);
            if (f->score < 0.6f) continue;
            bool known = false;
            for (FitEntry& m : c.microCand)
                if (std::hypot(m.c.x - f->c.x, m.c.y - f->c.y) < 2 * std::hypot(f->au.x, f->au.y)) {
                    known = true;
                    if (f->score > m.score) m = *f;  // keep the better registration
                }
            if (!known) { c.microCand.push_back(*f); added++; }
        }
    }
    return false;
}

// Try the collected single finders as Micro QR symbols.
void runMicro(Ctx& c, std::vector<Result>& results) {
    std::vector<FitEntry> cand;
    cand.swap(c.microCand);
    for (const FitEntry& f : cand) {
        if (!results.empty() && !c.opt.multi) return;
        bool covered = false;
        for (const Result& r : results) {
            bool pos = false, neg = false;
            for (int i = 0; i < 4; i++) {
                int j = (i + 1) & 3;
                float cr = (r.corners[2 * j] - r.corners[2 * i]) * (f.c.y - r.corners[2 * i + 1]) -
                           (r.corners[2 * j + 1] - r.corners[2 * i + 1]) * (f.c.x - r.corners[2 * i]);
                if (cr > 0) pos = true; else neg = true;
            }
            covered |= !(pos && neg);
        }
        if (covered) continue;
        Result r;
        if (tryMicro(c, f, r)) {
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            if (!dup) results.push_back(std::move(r));
        }
    }
}

void scanCore(const Img& im, const Options& opt, std::vector<Result>& results,
              std::vector<Collected>* collect, bool pass1Only) {
    results.clear();
    if (!im.d || im.w < 21 || im.h < 21) return;
    Ctx c;
    c.im = im;
    c.opt = opt;
    c.collect = collect;
    c.heavyBudget = c.heavyBudgetInit = opt.effort >= 2 ? 14 : (opt.effort == 1 ? 6 : 2);
    c.trace = getenv("FQR_TRACE") != nullptr;
    c.allowPairs = true;
    if (pass1Only && opt.effort == 0) {  // negative image in fast mode: plain attempts only
        c.heavyBudget = c.heavyBudgetInit = 0;
        c.allowPairs = false;
    }

    // Image pyramid. Detection runs on reduced copies (cheap, less noise,
    // handles very large modules); decoding always samples the original pixels.
    Buf pyr[6], den, den2;
    Img lv[7];
    int nl = 1;
    lv[0] = im;
    // Noisy input: detect on smoothed copies as well. Strong noise also needs
    // a smoothed base for the pyramid.
    const float noise = estimateNoise(im);
    c.noise = noise;
    const bool wantSmooth = noise >= 5.0f;
    Img smooth{};
    auto getSmooth = [&]() -> const Img& {  // computed on first use
        if (!smooth.d) {
            boxBlur3(im, den);
            smooth = den.img();
            if (noise >= 30.0f) {
                boxBlur3(smooth, den2);
                smooth = den2.img();
            }
        }
        return smooth;
    };
    if (noise >= 30.0f) lv[0] = getSmooth();
    TRACE("noise estimate %.1f\n", noise);
    while (nl < 7 && std::min(lv[nl - 1].w, lv[nl - 1].h) >= 240) {
        downscale2(lv[nl - 1], pyr[nl - 1]);
        lv[nl] = pyr[nl - 1].img();
        nl++;
    }
    auto pixels = [&](int k) { return (double)lv[k].w * lv[k].h; };
    auto done = [&]() { return !results.empty(); };

    // Pass 1: plain run-length detection, coarse to fine.
    int lastHit = -1;  // finest level that produced a new symbol
    size_t seen = 0;
    for (int k = nl - 1; k >= 0; k--) {
        if (results.size() > seen) { lastHit = k + 1; seen = results.size(); }
        // When looking for all symbols, follow them two octaves below the
        // level where the last one appeared; anything smaller is left alone.
        if (lastHit >= 0 && k < lastHit - 2) break;
        if (k == 0 && nl > 1 && opt.effort == 0 && pixels(0) > 2.5e6) break;
        if (k == 0 && wantSmooth && noise < 30.0f) {
            // full resolution: raw and smoothed, the likelier one first
            const bool smoothFirst = noise >= 12.0f;
            if (done()) {  // looking for further symbols only: one pass, without the noise speckle
                scanAt(c, noise >= 8.0f ? getSmooth() : im, 1.0f, 0, results);
                continue;
            }
            if (scanAt(c, smoothFirst ? getSmooth() : im, 1.0f, 0, results)) return;
            // the second variant only where it is cheap or likely to matter
            if (!done() && (pixels(0) <= 2.5e6 || noise >= 12.0f) &&
                scanAt(c, smoothFirst ? im : getSmooth(), 1.0f, 0, results))
                return;
            continue;
        }
        if (scanAt(c, lv[k], 1.0f / (1 << k), 0, results)) return;
    }
    runMicro(c, results);
    if (pass1Only) return;
    // Light-on-dark symbols: one plain detection pass on the negative image.
    if (opt.tryInvert && !done()) {
        std::vector<uint8_t> neg((size_t)im.w * im.h);
        for (int y = 0; y < im.h; y++) {
            const uint8_t* p = im.d + (size_t)y * im.stride;
            uint8_t* o = neg.data() + (size_t)y * im.w;
            for (int x = 0; x < im.w; x++) o[x] = (uint8_t)(255 - p[x]);
        }
        std::vector<Result> inv;
        scanCore(Img{neg.data(), im.w, im.h, im.w}, opt, inv, nullptr, true);
        for (Result& r : inv) {
            r.inverted = true;
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            if (!dup) results.push_back(std::move(r));
        }
    }
    if (done() || opt.effort <= 0) return;

    // Pass 2: robustness strategies on a working level of moderate size.
    int b = 0;
    while (b + 1 < nl && pixels(b) > 1.6e6) b++;
    const float bs = 1.0f / (1 << b);
    Buf up, blur;
    if (noise >= 30.0f && scanAt(c, im, 1.0f, 0, results)) return;  // in case smoothing hurt
    if (done()) return;
    if (pixels(b) <= 1.2e6) {  // tiny modules: detect on an enlarged copy
        upscale(lv[b], 2, up);
        if (scanAt(c, up.img(), 2.0f * bs, 0, results) || done()) return;
        runMicro(c, results);
        if (done()) return;
    }
    if (opt.effort <= 1) return;
    // low contrast / strong illumination gradients: local-mean binarization
    if (scanAt(c, lv[b], bs, 12, results) || done()) return;
    int bb = b;  // heavy blur: blob detector (on at most ~0.7 MP)
    while (bb + 1 < nl && pixels(bb) > 7e5) bb++;
    c.heavyBudget = c.heavyBudgetInit;  // the blob pass is the one that needs the heavy stages
    if (scanAt(c, lv[bb], 1.0f / (1 << bb), -1, results) || done()) return;
    if (!wantSmooth) {  // sensor noise below the estimate threshold
        boxBlur3(lv[b], blur);
        if (scanAt(c, blur.img(), bs, 0, results) || done()) return;
    }
    if (pixels(b) <= 4e5) {
        upscale(lv[b], 3, up);
        if (scanAt(c, up.img(), 3.0f * bs, 0, results)) return;
    }
    runMicro(c, results);
}

void scanImpl(const Img& im, const Options& opt, std::vector<Result>& results,
              std::vector<Collected>* collect) {
    scanCore(im, opt, results, collect, false);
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
        float sigmaSum = 0;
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
            t.sigmaSum += w * cz.sigma;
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
            t.sigmaSum = w * cz.sigma;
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
            const VersionInfo& tvi = versionInfo(t.version);
            if (decodeDirect(z, tvi, r) || decodeDeblur(z, tvi, t.sigmaSum / t.weight, 3, r)) {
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
    o.multi = (multi & 1) != 0;
    o.tryInvert = (multi & 2) == 0;
    o.micro = (multi & 4) == 0;
    return new fqr_results{fqr::scan(gray, width, height, stride, o)};
}
int fqr_count(const fqr_results* r) { return r ? (int)r->r.size() : 0; }
const uint8_t* fqr_data(const fqr_results* r, int index, int* length) {
    const std::string& s = r->r[index].bytes;
    if (length) *length = (int)s.size();
    return (const uint8_t*)s.data();
}
void fqr_info(const fqr_results* r, int index, int info[8], float corners[8]) {
    const fqr::Result& x = r->r[index];
    if (info) {
        info[0] = x.version; info[1] = x.ecLevel; info[2] = x.mask;
        info[3] = x.mirrored; info[4] = x.eci; info[5] = x.framesUsed;
        info[6] = x.inverted; info[7] = x.micro;
    }
    if (corners) memcpy(corners, x.corners, sizeof(x.corners));
}
void fqr_free(fqr_results* r) { delete r; }
fqr_multiframe* fqr_mf_new(int effort, int multi) {
    fqr::Options o;
    o.effort = effort;
    o.multi = (multi & 1) != 0;
    o.tryInvert = (multi & 2) == 0;
    o.micro = (multi & 4) == 0;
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
