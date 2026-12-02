// Grid registration, soft sampling, deblurring, scan pipeline, multi-frame fusion.
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <cstring>
#include <memory>

#include "internal.h"

namespace fqr {
namespace {

struct P2 { float x, y; };

// ------------------------------------------------------------- image access
// Bilinear sample at pixel-edge coordinates, clamped to the image. The cell
// index is clamped as an integer (a float epsilon is too coarse above 32768
// pixels and would let the 2x2 footprint leave the buffer); NaN maps to 0.
// Requires an image of at least 2x2 pixels.
inline float bil(const Img& im, float x, float y) {
    x -= 0.5f; y -= 0.5f;
    if (!(x > 0)) x = 0;
    if (!(y > 0)) y = 0;
    const float mx = (float)(im.w - 1), my = (float)(im.h - 1);
    if (x > mx) x = mx;
    if (y > my) y = my;
    int ix = (int)x, iy = (int)y;
    if (ix > im.w - 2) ix = im.w - 2;
    if (iy > im.h - 2) iy = im.h - 2;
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
        sx = std::min(std::max(sx, 0.0f), (float)(s.w - 1));
        xi[x] = std::min((int)sx, s.w - 2);  // integer clamp: see bil()
        xw[x] = (uint16_t)((sx - xi[x]) * 256);
    }
    std::vector<uint16_t> row((size_t)o.w);
    for (int y = 0; y < o.h; y++) {
        float sy = (y + 0.5f) / f - 0.5f;
        sy = std::min(std::max(sy, 0.0f), (float)(s.h - 1));
        int iy = std::min((int)sy, s.h - 2);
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

// Tiny patterns: a pixel covers a good part of a module and the bilinear
// sample mixes its neighbours in, so the image never shows the binary finder
// template. Its correlation is then low for true finders and peaks at offsets
// of a fraction of a module. softFinder() returns the 9x9 template as the
// imaging blurs it (pixel aperture, lens and interpolation: about 0.6 pixels
// in total), i.e. a matched filter; values are darkness in 0..1, in the point
// order of fitFinder.
const float* softFinder(float ms) {
    enum { NSOFT = 5 };
    struct Table {
        float t[NSOFT][81];
        Table() {
            for (int s = 0; s < NSOFT; s++) {
                const float sg = 0.30f + 0.08f * s;  // blur in modules
                float k[5], ks = 0;
                for (int i = -2; i <= 2; i++) ks += (k[i + 2] = std::exp(-0.5f * i * i / (sg * sg)));
                for (int i = 0; i < 81; i++) {
                    const int cx = i % 9 - 4, cy = i / 9 - 4;
                    float a = 0;
                    for (int dy = -2; dy <= 2; dy++)
                        for (int dx = -2; dx <= 2; dx++) {
                            int d = std::max(std::abs(cx + dx), std::abs(cy + dy));
                            // beyond the separator: quiet zone on two sides, data on the others
                            float v = d >= 5 ? 0.25f : ((d == 2 || d == 4) ? 0.0f : 1.0f);
                            a += k[dx + 2] * k[dy + 2] * v;
                        }
                    t[s][i] = a / (ks * ks);
                }
            }
        }
    };
    static const Table table;
    int s = (int)std::lround((0.61f / std::max(ms, 0.8f) - 0.30f) / 0.08f);
    return table.t[std::min((int)NSOFT - 1, std::max(0, s))];
}

// Fit a local affine frame (centre + module axes) to one finder pattern by
// maximising the correlation with the 9x9 finder template. Returns the score.
// matched: tiny patterns are fitted with the blurred template (softFinder).
// polishOnly: c/au/av hold a converged frame; only the border-tap polish runs.
float fitFinder(const Img& im, P2& c, P2& au, P2& av, bool patient = false, bool matched = true,
                bool polishOnly = false) {
    // immutable template tables (function-local static: initialised once, thread-safe)
    struct Tpl {
        float tx[81], ty[81], tt[81], tw[81];
        Tpl() {
            int n = 0;
            for (int dy = -4; dy <= 4; dy++)
                for (int dx = -4; dx <= 4; dx++) {
                    int d = std::max(std::abs(dx), std::abs(dy));
                    tx[n] = (float)dx; ty[n] = (float)dy;
                    tt[n] = (d == 2 || d == 4) ? -1.0f : 1.0f;
                    tw[n] = d == 4 ? 0.5f : 1.0f;
                    n++;
                }
        }
    };
    static const Tpl tpl;
    const float *tx = tpl.tx, *ty = tpl.ty, *tt = tpl.tt, *tw = tpl.tw;
    float p[6] = {c.x, c.y, au.x, au.y, av.x, av.y};
    const float ms = 0.5f * (std::hypot(au.x, au.y) + std::hypot(av.x, av.y));
    // tiny patterns are scored against the template as the imaging blurs it
    const float* tv = (matched && ms < 1.8f) ? softFinder(ms) : tt;
    bool multi = false;
    float tap = 0.25f;  // offset of the four taps inside a module
    auto score = [&]() {
        double sw = 0, sv = 0, svv = 0, st = 0, stt = 0, stv = 0;
        for (int i = 0; i < 81; i++) {
            float x = p[0] + tx[i] * p[2] + ty[i] * p[4], y = p[1] + tx[i] * p[3] + ty[i] * p[5];
            float v;
            if (multi) {
                float ex = tap * (p[2] + p[4]), ey = tap * (p[3] + p[5]);
                float fx = tap * (p[2] - p[4]), fy = tap * (p[3] - p[5]);
                v = 0.25f * (bil(im, x + ex, y + ey) + bil(im, x - ex, y - ey) + bil(im, x + fx, y + fy) +
                             bil(im, x - fx, y - fy));
            } else {
                v = bil(im, x, y);
            }
            v = 255.0f - v;
            float w = tw[i], t = tv[i];
            sw += w; sv += w * v; svv += w * v * v; st += w * t; stt += w * t * t; stv += w * t * v;
        }
        double mv = sv / sw, mt = st / sw;
        double vv = svv / sw - mv * mv, vt = stt / sw - mt * mt;
        if (vv < 4.0) return 0.0f;
        return (float)((stv / sw - mv * mt) / std::sqrt(vv * vt));
    };
    if (polishOnly) multi = ms >= 1.6f;
    float best = score();
    if (!patient && !polishOnly) {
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
    for (int lv = polishOnly ? 4 : 0; lv < 4; lv++) {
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
    // Polish (on request): on a sharp image the score above is flat while
    // every tap stays inside its module, which leaves the frame free to rotate
    // by a few degrees and to change scale by several percent. Taps close to
    // the module borders remove that freedom, so that a single frame can be
    // extrapolated over a whole symbol (pair and Micro QR hypotheses). Finder
    // triples do not use it: they get their geometry from three centres, and
    // on bent or shadowed symbols the locally exact frame extrapolates worse.
    // The reported score stays the one of the standard taps.
    if (polishOnly && multi && best >= 0.6f && ms >= 2.5f) {
        float p0[6];
        memcpy(p0, p, sizeof(p0));
        const float best0 = best;
        tap = 0.42f;
        float bw = score();
        for (float st : {0.06f, 0.03f})
            for (int sweep = 0; sweep < 3; sweep++) {
                bool improved = false;
                for (int k = 0; k < 6; k++) {
                    float step = st * ms * (k < 2 ? 1.0f : 0.25f);
                    for (int sg = -1; sg <= 1; sg += 2) {
                        float old = p[k];
                        p[k] = old + sg * step;
                        float sc = score();
                        if (sc > bw + 1e-4f) { bw = sc; improved = true; break; }
                        p[k] = old;
                    }
                }
                if (!improved) break;
            }
        tap = 0.25f;
        best = score();
        // a damaged or shadowed pattern can pull the border taps away from
        // the true frame: then keep the unpolished one
        if (best < best0 - 0.01f || bw < 0.5f) {
            memcpy(p, p0, sizeof(p0));
            best = best0;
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
    struct Tpl {
        float tx[49], ty[49], tt[49];
        Tpl() {
            int n = 0;
            for (int dy = -3; dy <= 3; dy++)
                for (int dx = -3; dx <= 3; dx++) {
                    int d = std::max(std::abs(dx), std::abs(dy));
                    tx[n] = (float)dx; ty[n] = (float)dy;
                    tt[n] = d == 2 ? -1.0f : 1.0f;
                    n++;
                }
        }
    };
    static const Tpl tpl;
    const float *tx = tpl.tx, *ty = tpl.ty, *tt = tpl.tt;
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

// A hard shadow across the symbol: the local black / white levels of
// normalizeSamples mix both sides of its edge. A grey-level closing of the
// samples follows the white level and keeps a step edge where it is, so
// dividing by it takes the shadow out. Returns false and leaves the samples
// alone when the white level is even. negative: the samples come from the
// negative image, where the shadow scales 255 - v instead of v.
bool flattenShadow(std::vector<float>& v, int N, bool negative) {
    if (N < 21) return false;
    std::vector<float> lo, hi, cl, hi2;
    minMaxFilter(v, N, 3, lo, hi);
    minMaxFilter(hi, N, 3, cl, hi2);  // cl: closing = white level
    for (float& x : cl) x = std::max(negative ? 255.0f - x : x, 2.0f);
    std::vector<float> srt(cl);
    const size_t n = srt.size();
    std::nth_element(srt.begin(), srt.begin() + n / 10, srt.end());
    const float p10 = srt[n / 10];
    std::nth_element(srt.begin(), srt.begin() + n * 9 / 10, srt.end());
    const float p90 = srt[n * 9 / 10];
    if (p90 < 1.3f * p10) return false;
    if (negative)
        for (size_t i = 0; i < n; i++) v[i] = 255.0f - (255.0f - v[i]) * (p90 / cl[i]);
    else
        for (size_t i = 0; i < n; i++) v[i] *= p90 / cl[i];
    return true;
}

// A symbol on a curved surface (a label on a bottle or a can): its rows, or its
// columns, are bent into arcs. Versions with a single alignment pattern have
// no mesh to follow that, so the bend is modelled directly: module (u, v) is
// found at (u + cu N g(v), v + cv N g(u)), where g is a parabola that vanishes
// at the centres of the finder patterns (those fix the homography). cu and cv
// are searched for the best correlation with the function patterns; the
// result is returned as a displacement mesh. False if the symbol is flat.
bool findBow(const Img& im, const Homog& H, int N, const TPts& tp, Mesh& mesh) {
    const int n = (int)tp.x.size();
    const float a = 3.5f, span = (float)N - 2 * a;
    auto g = [&](float t) {  // 0 at the finder centres, 1 half way between them
        const float q = (t - a) / span;
        return 4.0f * q * (1.0f - q);
    };
    std::vector<float> gx(n), gy(n), mx(n), my(n);
    for (int i = 0; i < n; i++) { gx[i] = g(tp.x[i]); gy[i] = g(tp.y[i]); }
    auto score = [&](float cu, float cv) {
        for (int i = 0; i < n; i++) {
            mx[i] = tp.x[i] + cu * N * gy[i];
            my[i] = tp.y[i] + cv * N * gx[i];
        }
        return templateScore(im, H, mx.data(), my.data(), tp.t.data(), tp.w.data(), n, 1);
    };
    const float flat = score(0, 0);
    float cu = 0, cv = 0, best = flat;
    for (int round = 0; round < 2; round++) {
        for (int axis = 0; axis < 2; axis++) {
            const float step = round == 0 ? 0.01f : 0.004f;
            const int span2 = round == 0 ? 5 : 2;
            const float c0 = axis ? cv : cu;
            float bc = c0;
            for (int k = -span2; k <= span2; k++) {
                if (k == 0) continue;
                const float c = c0 + k * step;
                const float sc = axis ? score(cu, c) : score(c, cv);
                if (sc > best + 1e-4f) { best = sc; bc = c; }
            }
            (axis ? cv : cu) = bc;
        }
    }
    if (best < flat + 0.03f || std::max(std::fabs(cu), std::fabs(cv)) < 0.006f) return false;
    // displacement mesh in pixels on a 7 x 7 grid of nodes
    mesh.na = 7;
    mesh.pos.resize(7);
    mesh.off.resize(49);
    for (int i = 0; i < 7; i++) mesh.pos[i] = (float)N * i / 6;
    for (int j = 0; j < 7; j++)
        for (int i = 0; i < 7; i++) {
            const float u = mesh.pos[i], v = mesh.pos[j];
            float x0, y0, x1, y1;
            H.map(u, v, x0, y0);
            H.map(u + cu * N * g(v), v + cv * N * g(u), x1, y1);
            mesh.off[(size_t)j * 7 + i] = P2{x1 - x0, y1 - y0};
        }
    mesh.found = 49;
    return true;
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

// ------------------------------------------------- tiny symbols: pixel model
// At about one pixel per module a pixel no longer shows one module: it is the
// mean of up to nine of them, with weights that depend on the sub-pixel phase
// and the rotation of the grid. Sampling "the module centre" then recovers
// little, and resampling first and deblurring afterwards throws away what the
// interpolation mixed. The stages below model the image formation directly:
//     pixel = offset + gain * sum over modules (weight * darkness)
// where the weights integrate the point spread function (pixel aperture
// convolved with a Gaussian) over the area of every module. The module values
// are the unknowns of a box-constrained least-squares problem in which every
// pixel is one equation; the known function patterns fix the photometry, the
// blur width and (through the image gradient of the model) the registration.
struct PsfTaps {
    int n = 0;
    float t[12], w[12], dw[12];  // sub-pixel offsets, PSF weights, weights of d/dx
};
PsfTaps makeTaps(float sigma) {
    PsfTaps T;
    const int ss = 4;  // quadrature points per pixel
    const float s = std::max(sigma, 0.05f) * 1.41421356f;
    const float sd = std::max(sigma, 0.2f) * 1.41421356f;  // the derivative needs a smooth profile
    float w[12], d[12], wmax = 0;
    for (int k = 0; k < 3 * ss; k++) {
        float t = (k + 0.5f) / ss - 1.5f;
        // pixel aperture (box of width one) convolved with the Gaussian
        w[k] = 0.5f * (std::erf((t + 0.5f) / s) - std::erf((t - 0.5f) / s));
        // derivative of that profile: the Gaussian at the two aperture edges
        float a = (t + 0.5f) / sd, b = (t - 0.5f) / sd;
        d[k] = (std::exp(-a * a) - std::exp(-b * b)) / (sd * 1.7724539f);
        wmax = std::max(wmax, w[k]);
    }
    float sum = 0, dsum = 0;
    for (int k = 0; k < 3 * ss; k++) {
        if (w[k] < 2e-3f * wmax) continue;
        T.t[T.n] = (k + 0.5f) / ss - 1.5f;
        T.w[T.n] = w[k];
        T.dw[T.n] = -d[k];  // d(model)/d(pixel position) = -(PSF') * scene
        sum += w[k];
        dsum += -d[k];
        T.n++;
    }
    for (int k = 0; k < T.n; k++) {
        T.dw[k] = (T.dw[k] - dsum / T.n) / sum;  // a constant scene has no gradient
        T.w[k] /= sum;
    }
    return T;
}

enum { PM_Q = 2 };  // quiet-zone modules around the symbol that are part of the model
struct PixModel {
    int N = 0, P = 0;                 // modules per side, padded side (N + 2 * PM_Q)
    std::vector<int> start, col;      // compressed rows: one row per pixel, columns = padded module index
    std::vector<float> val, gx, gy;   // weights and (optionally) their x / y derivatives
    std::vector<float> y, px, py, mu, mv;  // per row: grey level, pixel centre, module coordinates
    int rows() const { return (int)y.size(); }
    void clear(int n) {
        N = n; P = n + 2 * PM_Q;
        start.assign(1, 0);
        col.clear(); val.clear(); gx.clear(); gy.clear();
        y.clear(); px.clear(); py.clear(); mu.clear(); mv.clear();
    }
};
// known module values of the padded grid: 1 dark, 0 light, -1 unknown
void knownModules(const VersionInfo& vi, std::vector<float>& kn) {
    const int N = vi.size, P = N + 2 * PM_Q;
    kn.assign((size_t)P * P, 0.0f);  // quiet zone: light
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int8_t t = vi.tmpl[(size_t)y * N + x];
            kn[(size_t)(y + PM_Q) * P + x + PM_Q] = t > 0 ? 1.0f : (t < 0 ? 0.0f : -1.0f);
        }
}

// Append one row for every pixel whose centre maps into the module rectangle
// [u0,u1) x [v0,v1) and whose footprint stays inside the padded symbol. With
// knownOnly, pixels that touch a module of unknown value are left out.
// Returns false if the modules are too small to be modelled.
bool addPixRows(const Img& im, const Homog& H, const PsfTaps& T, float u0, float v0, float u1, float v1,
                const float* kn, bool knownOnly, bool deriv, PixModel& M) {
    const int P = M.P;
    // inverse homography (adjugate)
    const double i00 = H.e - H.f * H.h, i01 = H.c * H.h - H.b, i02 = H.b * H.f - H.c * H.e;
    const double i10 = H.f * H.g - H.d, i11 = H.a - H.c * H.g, i12 = H.c * H.d - H.a * H.f;
    const double i20 = H.d * H.h - H.e * H.g, i21 = H.b * H.g - H.a * H.h, i22 = H.a * H.e - H.b * H.d;
    float xmin = 1e9f, xmax = -1e9f, ymin = 1e9f, ymax = -1e9f;
    const float cu[4] = {u0, u1, u1, u0}, cv[4] = {v0, v0, v1, v1};
    for (int k = 0; k < 4; k++) {
        float x, y;
        H.map(cu[k], cv[k], x, y);
        xmin = std::min(xmin, x); xmax = std::max(xmax, x);
        ymin = std::min(ymin, y); ymax = std::max(ymax, y);
    }
    const int x0 = std::max(0, (int)std::floor(xmin)), x1 = std::min(im.w - 1, (int)std::ceil(xmax));
    const int y0 = std::max(0, (int)std::floor(ymin)), y1 = std::min(im.h - 1, (int)std::ceil(ymax));
    enum { W = 8 };
    float acc[W * W], ax[W * W], ay[W * W];
    const int nt = T.n;
    for (int py = y0; py <= y1; py++)
        for (int px = x0; px <= x1; px++) {
            const double x = px + 0.5, y = py + 0.5;
            const double wi = 1.0 / (i20 * x + i21 * y + i22);
            const float u = (float)((i00 * x + i01 * y + i02) * wi), v = (float)((i10 * x + i11 * y + i12) * wi);
            if (!(u >= u0 && u < u1 && v >= v0 && v < v1)) continue;  // also drops NaN
            // the mapping is affine to a good approximation over one footprint
            const float j00 = (float)((i00 - u * i20) * wi), j01 = (float)((i01 - u * i21) * wi);
            const float j10 = (float)((i10 - v * i20) * wi), j11 = (float)((i11 - v * i21) * wi);
            const float eu = 1.5f * (std::fabs(j00) + std::fabs(j01)), ev = 1.5f * (std::fabs(j10) + std::fabs(j11));
            const int iu0 = (int)std::floor(u - eu), iv0 = (int)std::floor(v - ev);
            const int wu = (int)std::floor(u + eu) - iu0 + 1, wv = (int)std::floor(v + ev) - iv0 + 1;
            if (wu > W || wv > W) return false;
            for (int k = 0; k < wv * W; k++) acc[k] = 0;
            if (deriv)
                for (int k = 0; k < wv * W; k++) ax[k] = ay[k] = 0;
            const float ub = u - iu0, vb = v - iv0;
            for (int j = 0; j < nt; j++) {
                const float uj = ub + j01 * T.t[j], vj = vb + j11 * T.t[j];
                for (int i = 0; i < nt; i++) {
                    const int cu2 = (int)(uj + j00 * T.t[i]), cv2 = (int)(vj + j10 * T.t[i]);
                    const int idx = cv2 * W + cu2;
                    acc[idx] += T.w[i] * T.w[j];
                    if (deriv) {
                        ax[idx] += T.dw[i] * T.w[j];
                        ay[idx] += T.w[i] * T.dw[j];
                    }
                }
            }
            float outside = 0, unknown = 0;
            const size_t mark = M.col.size();
            for (int b = 0; b < wv; b++)
                for (int a = 0; a < wu; a++) {
                    const float wgt = acc[b * W + a];
                    if (wgt <= 0) continue;
                    const int mx = iu0 + a + PM_Q, my = iv0 + b + PM_Q;
                    if (mx < 0 || my < 0 || mx >= P || my >= P) { outside += wgt; continue; }
                    const int id = my * P + mx;
                    if (kn[id] < 0) unknown += wgt;
                    M.col.push_back(id);
                    M.val.push_back(wgt);
                    if (deriv) { M.gx.push_back(ax[b * W + a]); M.gy.push_back(ay[b * W + a]); }
                }
            if (outside > 0.02f || (knownOnly && unknown > 0.01f)) {
                M.col.resize(mark); M.val.resize(mark);
                if (deriv) { M.gx.resize(mark); M.gy.resize(mark); }
                continue;
            }
            M.start.push_back((int)M.col.size());
            M.y.push_back((float)im.d[(size_t)py * im.stride + px]);
            M.px.push_back((float)x); M.py.push_back((float)y);
            M.mu.push_back(u); M.mv.push_back(v);
        }
    return true;
}

// p = A x
void pixApply(const PixModel& M, const float* x, const std::vector<float>& w, std::vector<float>& p) {
    const int R = M.rows();
    p.resize(R);
    for (int r = 0; r < R; r++) {
        float s = 0;
        for (int k = M.start[r]; k < M.start[r + 1]; k++) s += w[k] * x[M.col[k]];
        p[r] = s;
    }
}

// Solve the n x n system A s = b in place (Gaussian elimination, partial pivoting).
bool solveLinear(double* A, double* b, int n) {
    for (int c = 0; c < n; c++) {
        int piv = c;
        for (int r = c + 1; r < n; r++)
            if (std::fabs(A[r * n + c]) > std::fabs(A[piv * n + c])) piv = r;
        if (std::fabs(A[piv * n + c]) < 1e-12) return false;
        if (piv != c) {
            for (int k = 0; k < n; k++) std::swap(A[piv * n + k], A[c * n + k]);
            std::swap(b[piv], b[c]);
        }
        for (int r = 0; r < n; r++) {
            if (r == c) continue;
            double f = A[r * n + c] / A[c * n + c];
            if (f == 0) continue;
            for (int k = c; k < n; k++) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int i = 0; i < n; i++) b[i] /= A[i * n + i];
    return true;
}

// Photometric fit  grey = white(X,Y) + gain(X,Y) * p  with p the predicted
// darkness. planes: white level and gain vary linearly over the symbol
// (six parameters), otherwise they are constants (two).
struct Photo {
    float c[6] = {0, 0, 0, 0, 0, 0};  // white: c0 + c1 X + c2 Y, gain: c3 + c4 X + c5 Y
    float cx = 0, cy = 0, inv = 1;    // X = (px - cx) * inv
    float r2 = 0, rms = 0;            // explained variance, residual (grey levels)
    inline float white(float px, float py) const { return c[0] + c[1] * (px - cx) * inv + c[2] * (py - cy) * inv; }
    inline float gain(float px, float py) const { return c[3] + c[4] * (px - cx) * inv + c[5] * (py - cy) * inv; }
};
bool fitPhoto(const PixModel& M, const std::vector<float>& p, bool planes, Photo& ph) {
    const int R = M.rows(), n = planes ? 6 : 2;
    if (R < 4 * n) return false;
    double A[36] = {0}, b[6] = {0}, sy = 0, syy = 0;
    for (int r = 0; r < R; r++) {
        const double X = (M.px[r] - ph.cx) * ph.inv, Y = (M.py[r] - ph.cy) * ph.inv, pr = p[r], yv = M.y[r];
        double f[6];
        if (planes) { f[0] = 1; f[1] = X; f[2] = Y; f[3] = pr; f[4] = pr * X; f[5] = pr * Y; }
        else { f[0] = 1; f[1] = pr; }
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < n; j++) A[i * n + j] += f[i] * f[j];
            b[i] += f[i] * yv;
        }
        sy += yv; syy += yv * yv;
    }
    for (int i = 0; i < n; i++) A[i * n + i] *= 1.0 + 1e-6;
    if (!solveLinear(A, b, n)) return false;
    if (planes) for (int i = 0; i < 6; i++) ph.c[i] = (float)b[i];
    else { ph.c[0] = (float)b[0]; ph.c[1] = ph.c[2] = 0; ph.c[3] = (float)b[1]; ph.c[4] = ph.c[5] = 0; }
    double sse = 0;
    for (int r = 0; r < R; r++) {
        double e = M.y[r] - ph.white(M.px[r], M.py[r]) - ph.gain(M.px[r], M.py[r]) * p[r];
        sse += e * e;
    }
    const double sst = syy - sy * sy / R;
    ph.rms = (float)std::sqrt(sse / R);
    ph.r2 = sst > 1e-6 ? (float)(1.0 - sse / sst) : 0.0f;
    return true;
}

// One Gauss-Newton step of the registration: displacements of the four symbol
// corners (bilinearly interpolated over the symbol) that best explain the
// residual e = observed - predicted darkness through the image gradient of
// the model. affine: the fourth corner follows the other three (6 DOF).
bool registrationStep(const PixModel& M, const float* x, const std::vector<float>& e, bool affine, float q[8]) {
    const int R = M.rows(), n = affine ? 6 : 8;
    double A[64] = {0}, b[8] = {0};
    const float invN = 1.0f / M.N;
    for (int r = 0; r < R; r++) {
        float dx = 0, dy = 0;
        for (int k = M.start[r]; k < M.start[r + 1]; k++) {
            dx += M.gx[k] * x[M.col[k]];
            dy += M.gy[k] * x[M.col[k]];
        }
        const float s = M.mu[r] * invN, t = M.mv[r] * invN;
        float B[4] = {(1 - s) * (1 - t), s * (1 - t), s * t, (1 - s) * t};
        double f[8];
        if (affine) {  // corner 2 = corner 1 + corner 3 - corner 0
            const float b0 = B[0] - B[2], b1 = B[1] + B[2], b3 = B[3] + B[2];
            f[0] = dx * b0; f[1] = dy * b0; f[2] = dx * b1; f[3] = dy * b1; f[4] = dx * b3; f[5] = dy * b3;
        } else {
            for (int k = 0; k < 4; k++) { f[2 * k] = dx * B[k]; f[2 * k + 1] = dy * B[k]; }
        }
        // moving the scene by d changes the model by -grad . d, which should equal e
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < n; j++) A[i * n + j] += f[i] * f[j];
            b[i] -= f[i] * e[r];
        }
    }
    double tr = 0;
    for (int i = 0; i < n; i++) tr += A[i * n + i];
    if (tr <= 0) return false;
    for (int i = 0; i < n; i++) A[i * n + i] += 0.02 * tr / n;  // damping
    if (!solveLinear(A, b, n)) return false;
    float d[8];
    if (affine) {
        d[0] = (float)b[0]; d[1] = (float)b[1]; d[2] = (float)b[2]; d[3] = (float)b[3];
        d[6] = (float)b[4]; d[7] = (float)b[5];
        d[4] = d[2] + d[6] - d[0]; d[5] = d[3] + d[7] - d[1];
    } else {
        for (int i = 0; i < 8; i++) d[i] = (float)b[i];
    }
    float mx = 0;
    for (int i = 0; i < 8; i++) mx = std::max(mx, std::fabs(d[i]));
    const float lim = 0.7f;  // the linearisation holds for a fraction of a pixel
    const float sc = mx > lim ? lim / mx : 1.0f;
    for (int i = 0; i < 8; i++) q[i] += sc * d[i];
    return true;
}

// Box-constrained least squares  min |A x - z|^2,  0 <= x <= 1, known modules
// fixed (FISTA). x holds the start value and receives the solution.
void solvePix(const PixModel& M, const std::vector<float>& z, const std::vector<float>& kn, int iters,
              std::vector<float>& x) {
    const int R = M.rows();
    const size_t PP = (size_t)M.P * M.P;
    // Lipschitz constant of the gradient: |A|_1 |A|_inf bounds the largest eigenvalue of A^T A
    std::vector<float> cs(PP, 0.0f);
    float rmax = 0;
    for (int r = 0; r < R; r++) {
        float rs = 0;
        for (int k = M.start[r]; k < M.start[r + 1]; k++) { cs[M.col[k]] += M.val[k]; rs += M.val[k]; }
        rmax = std::max(rmax, rs);
    }
    float cmax = 0;
    for (size_t i = 0; i < PP; i++) cmax = std::max(cmax, cs[i]);
    const float step = 1.0f / std::max(1e-3f, cmax * rmax);
    std::vector<float> yk(x), xp(PP), g(PP), res(R);
    float tk = 1;
    for (int it = 0; it < iters; it++) {
        for (int r = 0; r < R; r++) {
            float s = -z[r];
            for (int k = M.start[r]; k < M.start[r + 1]; k++) s += M.val[k] * yk[M.col[k]];
            res[r] = s;
        }
        std::fill(g.begin(), g.end(), 0.0f);
        for (int r = 0; r < R; r++) {
            const float s = res[r];
            for (int k = M.start[r]; k < M.start[r + 1]; k++) g[M.col[k]] += M.val[k] * s;
        }
        xp.swap(x);
        for (size_t i = 0; i < PP; i++) {
            float v = kn[i] >= 0 ? kn[i] : yk[i] - step * g[i];
            x[i] = v < 0 ? 0 : (v > 1 ? 1 : v);
        }
        const float tn = 0.5f * (1 + std::sqrt(1 + 4 * tk * tk));
        const float beta = (tk - 1) / tn;
        tk = tn;
        for (size_t i = 0; i < PP; i++) yk[i] = x[i] + beta * (x[i] - xp[i]);
    }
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
            res.fnc1 = dec.fnc1;
            res.segments = dec.segs;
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

// ------------------------------------------------------------ blind deblurring
// Heavy defocus (sigma around one module) and motion blur. The stages above
// assume an isotropic Gaussian of known width, a grid registered against the
// sharp function pattern template and fixed black / white levels. At this blur
// level each of the three is too coarse: the modules are only recovered when
// blur width, grid position and levels are right to a few percent.
//
// Here everything is estimated jointly from the symbol itself by alternating
//   1. modules:  box-constrained least squares on the module grid (FISTA)
//                for the current blur kernel,
//   2. kernel:   weighted least squares fit of the kernel (plus a bias plane)
//                to the known function patterns and the modules decided so
//                far: a Gaussian of free width, or a free-form kernel when the
//                function patterns are clearly not explained by a Gaussian
//                (motion blur),
//   3. grid:     Gauss-Newton on the four symbol corners against the image
//                predicted by the current model.
// A sub-module shift of the grid, the footprint of the sampling taps, the
// direction of a motion blur and a wrong gain all end up in the kernel.
//
// The work is split in two: a cheap probe (kernel and grid from the function
// patterns alone) tells how well a hypothesis is explained by a blurred symbol
// and ranks versions - the timing patterns are gone at this blur level - and
// the expensive alternation runs for the best hypotheses once everything else
// has failed.
namespace bd {
enum { KR = 3, KD = 2 * KR + 1, KN = KD * KD, OBS = 2, PAD = KR + OBS };

struct Model {
    float k[KN];          // predicted darkness(j) = sum_d k[d] x(j + d) + bias(j)
    float kx[KD], ky[KD]; // k = ky kx^T when sep
    bool sep;
    float b0, bu, bv;     // bias plane
    float sigma;          // width of the Gaussian family member (0: free-form kernel)
};

// The blur operator on the padded module grid, prepared for repeated use.
struct Op {
    int P, N;
    bool sep;
    float kx[KD], ky[KD];
    int n;                // non-zero taps of a free-form kernel
    int off[KN];
    float v[KN];
};
Op makeOp(const Model& M, int P, int N) {
    Op o;
    o.P = P; o.N = N; o.sep = M.sep; o.n = 0;
    memcpy(o.kx, M.kx, sizeof(o.kx));
    memcpy(o.ky, M.ky, sizeof(o.ky));
    if (!M.sep)
        for (int dy = -KR; dy <= KR; dy++)
            for (int dx = -KR; dx <= KR; dx++) {
                float v = M.k[(dy + KR) * KD + dx + KR];
                if (v == 0) continue;
                o.off[o.n] = dy * P + dx;
                o.v[o.n++] = v;
            }
    return o;
}

// r = A x on the observed window (cells KR .. P-KR); other cells are left alone
void fwd(const Op& o, const float* x, float* r, float* tmp) {
    const int P = o.P, len = P - 2 * KR;
    if (o.sep) {
        for (int y = 0; y < P; y++) {
            float* t = tmp + (size_t)y * P + KR;
            const float* s = x + (size_t)y * P + KR;
            for (int i = 0; i < len; i++) t[i] = 0;
            for (int d = -KR; d <= KR; d++) {
                const float kv = o.kx[d + KR];
                const float* sd = s + d;
                for (int i = 0; i < len; i++) t[i] += kv * sd[i];
            }
        }
        for (int y = KR; y < P - KR; y++) {
            float* q = r + (size_t)y * P + KR;
            for (int i = 0; i < len; i++) q[i] = 0;
            for (int d = -KR; d <= KR; d++) {
                const float kv = o.ky[d + KR];
                const float* t = tmp + (size_t)(y + d) * P + KR;
                for (int i = 0; i < len; i++) q[i] += kv * t[i];
            }
        }
        return;
    }
    for (int y = KR; y < P - KR; y++) {
        float* q = r + (size_t)y * P + KR;
        for (int i = 0; i < len; i++) q[i] = 0;
        const float* s = x + (size_t)y * P + KR;
        for (int k = 0; k < o.n; k++) {
            const float* sk = s + o.off[k];
            const float kv = o.v[k];
            for (int i = 0; i < len; i++) q[i] += kv * sk[i];
        }
    }
}
// g = A^T r on the symbol cells (PAD .. PAD+N)
void adj(const Op& o, const float* r, float* g, float* tmp) {
    const int P = o.P, N = o.N;
    if (o.sep) {
        for (int y = PAD - KR; y < PAD + N + KR; y++) {
            float* t = tmp + (size_t)y * P + PAD;
            const float* s = r + (size_t)y * P + PAD;
            for (int i = 0; i < N; i++) t[i] = 0;
            for (int d = -KR; d <= KR; d++) {
                const float kv = o.kx[d + KR];
                const float* sd = s - d;
                for (int i = 0; i < N; i++) t[i] += kv * sd[i];
            }
        }
        for (int y = PAD; y < PAD + N; y++) {
            float* q = g + (size_t)y * P + PAD;
            for (int i = 0; i < N; i++) q[i] = 0;
            for (int d = -KR; d <= KR; d++) {
                const float kv = o.ky[d + KR];
                const float* t = tmp + (size_t)(y - d) * P + PAD;
                for (int i = 0; i < N; i++) q[i] += kv * t[i];
            }
        }
        return;
    }
    for (int y = PAD; y < PAD + N; y++) {
        float* q = g + (size_t)y * P + PAD;
        for (int i = 0; i < N; i++) q[i] = 0;
        const float* s = r + (size_t)y * P + PAD;
        for (int k = 0; k < o.n; k++) {
            const float* sk = s - o.off[k];
            const float kv = o.v[k];
            for (int i = 0; i < N; i++) q[i] += kv * sk[i];
        }
    }
}

struct Grid {
    int N = 0, P = 0;
    float white = 255, scale = 0;  // darkness = (white - grey) * scale
    float msPx = 1;
    std::vector<float> g;      // grey samples of the observed window
    std::vector<float> z;      // observed darkness
    std::vector<float> zb;     // z minus the bias plane of the current model
    std::vector<float> w;      // observation weights (0 outside the observed window / image)
    std::vector<float> x;      // module estimate (known modules hold their value)
    std::vector<float> fr;     // 1 = unknown module, 0 = fixed
    std::vector<float> xh;     // decided modules for the model fit
    std::vector<float> conf;   // their confidence
    std::vector<float> conf0;  // 1 for modules that are known for certain
    std::vector<float> om;     // observation weights for the model fit
    std::vector<float> pred, tmp;  // scratch
    std::vector<float> y, r, gr;   // FISTA state
    float tk = 1;
    inline float u(int i) const { return (float)(i - P / 2) / P; }  // plane coordinate of column / row i
};

// Grey samples of the observed window (symbol plus OBS quiet zone modules) for
// the corner quad q. Returns false for a degenerate quad.
bool sampleWin(const Img& im, const float q[8], int N, float msPx, std::vector<float>& g, std::vector<float>* w,
               float ox = 0, float oy = 0) {
    Homog H;
    if (!quadToHomog(q, N, H)) return false;
    const int P = N + 2 * PAD;
    g.resize((size_t)P * P);
    int taps = msPx < 2.0f ? 1 : (msPx < 5.0f ? 2 : 3);
    float off[3];
    if (taps == 1) off[0] = 0;
    else if (taps == 2) { off[0] = -0.2f; off[1] = 0.2f; }
    else { off[0] = -0.28f; off[1] = 0; off[2] = 0.28f; }
    const float norm = 1.0f / (taps * taps);
    for (int j = KR; j < P - KR; j++)
        for (int i = KR; i < P - KR; i++) {
            const float u = i - PAD + 0.5f, v = j - PAD + 0.5f;
            float s = 0;
            for (int b = 0; b < taps; b++)
                for (int a = 0; a < taps; a++) {
                    float px, py;
                    H.map(u + off[a], v + off[b], px, py);
                    s += bil(im, px + ox, py + oy);
                }
            g[(size_t)j * P + i] = s * norm;
            if (w) {
                float px, py;
                H.map(u, v, px, py);
                const bool in = px >= 0 && py >= 0 && px <= im.w && py <= im.h;
                // the second quiet zone ring counts half: narrow quiet zones exist
                const bool ring2 = i < KR + 1 || j < KR + 1 || i >= P - KR - 1 || j >= P - KR - 1;
                (*w)[(size_t)j * P + i] = in ? (ring2 ? 0.5f : 1.0f) : 0.0f;
            }
        }
    return true;
}

// Cholesky solve of the symmetric positive definite n x n system M t = b
// (row-major, upper triangle used). Returns false if M is not positive definite.
bool cholSolve(double* M, double* b, int n) {
    for (int i = 0; i < n; i++) {
        for (int j = i; j < n; j++) {
            double s = M[i * n + j];
            for (int k = 0; k < i; k++) s -= M[k * n + i] * M[k * n + j];
            if (i == j) {
                if (s <= 1e-12) return false;
                M[i * n + i] = std::sqrt(s);
            } else {
                M[i * n + j] = s / M[i * n + i];
            }
        }
    }
    for (int i = 0; i < n; i++) {  // forward: U^T y = b
        double s = b[i];
        for (int k = 0; k < i; k++) s -= M[k * n + i] * b[k];
        b[i] = s / M[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {  // backward: U t = y
        double s = b[i];
        for (int k = i + 1; k < n; k++) s -= M[i * n + k] * b[k];
        b[i] = s / M[i * n + i];
    }
    return true;
}

// module box integrated Gaussian, normalised to unit sum
void gaussKern(float sigma, Model& M) {
    float s = 0;
    const float c = 1.0f / (sigma * 1.41421356f);
    for (int i = -KR; i <= KR; i++) s += (M.kx[i + KR] = std::erf((i + 0.5f) * c) - std::erf((i - 0.5f) * c));
    for (int i = 0; i < KD; i++) M.ky[i] = (M.kx[i] /= s);
    for (int j = 0; j < KD; j++)
        for (int i = 0; i < KD; i++) M.k[j * KD + i] = M.ky[j] * M.kx[i];
    M.sep = true;
    M.sigma = sigma;
}

// Weights of the model fit: an observation counts by how much of its kernel
// footprint is covered by modules whose value is known or confidently decided.
void fitWeights(Grid& G, const Model& M) {
    Model M2;
    memset(&M2, 0, sizeof(M2));
    float s = 0;
    for (int i = 0; i < KN; i++) s += (M2.k[i] = M.k[i] * M.k[i]);
    if (s <= 0) return;
    for (int i = 0; i < KN; i++) M2.k[i] /= s;
    M2.sep = false;
    fwd(makeOp(M2, G.P, G.N), G.conf.data(), G.om.data(), G.tmp.data());
    for (size_t p = 0; p < G.om.size(); p++) {
        float c = std::min(1.0f, G.om[p]);
        G.om[p] = G.w[p] * c * c;
    }
}

// Weighted least squares z ~ a * D + b0 + bu * u + bv * v over the window.
// Returns the weighted rms residual (and the variance of z in *var).
float fitAffine(const Grid& G, const float* D, bool gain, double th[4], double* var = nullptr, double pen = 0) {
    const int P = G.P, n = gain ? 4 : 3;
    double M[16] = {0}, rhs[4] = {0}, zz = 0, sw = 0, sz = 0;
    M[0] = pen;
    for (int j = KR; j < P - KR; j++)
        for (int i = KR; i < P - KR; i++) {
            const size_t p = (size_t)j * P + i;
            const double w = G.om[p];
            if (w <= 0) continue;
            const double z = gain ? G.z[p] : G.z[p] - D[p];
            double a[4];
            int m = 0;
            if (gain) a[m++] = D[p];
            a[m++] = 1; a[m++] = G.u(i); a[m++] = G.u(j);
            for (int r = 0; r < n; r++) {
                for (int c2 = r; c2 < n; c2++) M[r * n + c2] += w * a[r] * a[c2];
                rhs[r] += w * a[r] * z;
            }
            zz += w * z * z; sw += w; sz += w * z;
        }
    if (sw <= 0) return 1e9f;
    double b[4];
    for (int r = 0; r < n; r++) {
        b[r] = rhs[r];
        M[r * n + r] += 1e-9 * sw;
    }
    if (!cholSolve(M, b, n)) return 1e9f;
    double sse = zz;
    for (int r = 0; r < n; r++) sse -= b[r] * rhs[r];
    if (gain) { th[0] = b[0]; th[1] = b[1]; th[2] = b[2]; th[3] = b[3]; }
    else { th[0] = 1; th[1] = b[0]; th[2] = b[1]; th[3] = b[2]; }
    if (var) *var = zz / sw - (sz / sw) * (sz / sw);
    return (float)std::sqrt(std::max(0.0, sse / sw));
}

// Best Gaussian kernel (width, gain, bias plane) for the decided modules.
// The width is searched around M.sigma when that is set.
float fitGauss(Grid& G, Model& M, double* var = nullptr) {
    float best = 1e9f, bs = 0;
    double bth[4] = {1, 0, 0, 0};
    Model T;
    auto eval = [&](float s) {
        if (s < 0.3f || s > 1.8f) return;
        gaussKern(s, T);
        fwd(makeOp(T, G.P, G.N), G.xh.data(), G.pred.data(), G.tmp.data());
        double pen = 0;
        double th[4] = {1, 0, 0, 0};
        float r = fitAffine(G, G.pred.data(), true, th, var, pen);
        if (r < best) { best = r; bs = s; memcpy(bth, th, sizeof(th)); }
    };
    float step = 0.05f;
    if (M.sigma > 0) {
        eval(M.sigma);
    } else {
        for (float s = 0.4f; s <= 1.75f; s += 0.15f) eval(s);
        step = 0.075f;
    }
    for (; step > 0.01f; step *= 0.5f) {  // bracket and halve
        const float c0 = bs;
        eval(c0 - step); eval(c0 + step);
    }
    if (best > 1e8f) return best;
    gaussKern(bs, M);
    for (int i = 0; i < KN; i++) M.k[i] *= (float)bth[0];
    for (int i = 0; i < KD; i++) M.kx[i] *= (float)bth[0];
    M.b0 = (float)bth[1]; M.bu = (float)bth[2]; M.bv = (float)bth[3];
    return best;
}

// Free-form kernel of radius `rad` (plus bias plane) by ridge regression
// towards the previous kernel. Negative taps are clipped: a blur is positive.
float fitFree(Grid& G, Model& M, int rad, float ridge) {
    const int P = G.P, kd = 2 * rad + 1, nk = kd * kd, n = nk + 3;
    std::vector<double> A((size_t)n * n, 0.0), rhs(n, 0.0);
    double a[KN + 3];
    int offs[KN], kidx[KN];
    for (int dy = -rad, m = 0; dy <= rad; dy++)
        for (int dx = -rad; dx <= rad; dx++, m++) {
            offs[m] = dy * P + dx;
            kidx[m] = (dy + KR) * KD + dx + KR;
        }
    double sw = 0;
    for (int j = KR; j < P - KR; j++)
        for (int i = KR; i < P - KR; i++) {
            const size_t p = (size_t)j * P + i;
            const double w = G.om[p];
            if (w <= 1e-4) continue;
            const float* xp = G.xh.data() + p;
            for (int m = 0; m < nk; m++) a[m] = xp[offs[m]];
            a[nk] = 1; a[nk + 1] = G.u(i); a[nk + 2] = G.u(j);
            const double z = G.z[p];
            for (int r = 0; r < n; r++) {
                const double wa = w * a[r];
                if (wa == 0) continue;
                double* row = A.data() + (size_t)r * n;
                for (int c2 = r; c2 < n; c2++) row[c2] += wa * a[c2];
                rhs[r] += wa * z;
            }
            sw += w;
        }
    if (sw <= 0) return 1e9f;
    for (int m = 0; m < nk; m++) {
        A[(size_t)m * n + m] += ridge * sw;
        rhs[m] += ridge * sw * M.k[kidx[m]];
    }
    for (int r = nk; r < n; r++) A[(size_t)r * n + r] += 1e-9 * sw;
    if (!cholSolve(A.data(), rhs.data(), n)) return 1e9f;
    float kmax = 0;
    for (int m = 0; m < nk; m++) kmax = std::max(kmax, (float)rhs[m]);
    if (kmax <= 0) return 1e9f;
    for (int i = 0; i < KN; i++) M.k[i] = 0;
    for (int m = 0; m < nk; m++) {
        float v = (float)rhs[m];
        M.k[kidx[m]] = v < 0.004f * kmax ? 0.0f : v;  // also drops taps that only cost time
    }
    M.sigma = 0;
    M.sep = false;
    // bias plane for the clipped kernel
    fwd(makeOp(M, P, G.N), G.xh.data(), G.pred.data(), G.tmp.data());
    double th[4] = {1, 0, 0, 0};
    float res = fitAffine(G, G.pred.data(), false, th);
    M.b0 = (float)th[1]; M.bu = (float)th[2]; M.bv = (float)th[3];
    return res;
}

void applyBias(Grid& G, const Model& M) {
    const int P = G.P;
    for (int j = 0; j < P; j++)
        for (int i = 0; i < P; i++) {
            const size_t p = (size_t)j * P + i;
            G.zb[p] = G.z[p] - (M.b0 + M.bu * G.u(i) + M.bv * G.u(j));
        }
}

// Box-constrained least squares for the unknown modules (FISTA). The momentum
// is kept across calls unless `restart` is set: the model changes little from
// one round to the next.
void solveModules(Grid& G, const Model& M, int iters, bool restart) {
    const int P = G.P, N = G.N;
    float sa = 0;
    for (int i = 0; i < KN; i++) sa += std::fabs(M.k[i]);
    if (sa <= 1e-6f) return;
    const float invL = 1.0f / (sa * sa);
    const Op op = makeOp(M, P, N);
    if (restart) {
        G.y = G.x;
        G.tk = 1;
    }
    const size_t PP = (size_t)P * P;
    for (int it = 0; it < iters; it++) {
        fwd(op, G.y.data(), G.r.data(), G.tmp.data());
        for (size_t p = 0; p < PP; p++) G.r[p] = G.w[p] * (G.r[p] - G.zb[p]);
        adj(op, G.r.data(), G.gr.data(), G.tmp.data());
        const float tn = 0.5f * (1 + std::sqrt(1 + 4 * G.tk * G.tk));
        const float beta = (G.tk - 1) / tn;
        G.tk = tn;
        for (int j = PAD; j < PAD + N; j++) {
            float* x = G.x.data() + (size_t)j * P;
            float* y = G.y.data() + (size_t)j * P;
            const float* g = G.gr.data() + (size_t)j * P;
            const float* f = G.fr.data() + (size_t)j * P;
            for (int i = PAD; i < PAD + N; i++) {
                const float xo = x[i];
                float v = y[i] - g[i] * invL;
                v = v < 0 ? 0 : (v > 1 ? 1 : v);
                v = xo + f[i] * (v - xo);
                x[i] = v;
                y[i] = v + beta * (v - xo);
            }
        }
    }
}

// Decisions and confidences for the model fit from the current estimate.
void decide(Grid& G) {
    for (size_t p = 0; p < G.x.size(); p++) {
        if (G.fr[p] != 0) {
            G.xh[p] = G.x[p] > 0.5f ? 1.0f : 0.0f;
            G.conf[p] = std::fabs(2 * G.x[p] - 1);
        } else {
            G.xh[p] = G.x[p];
            G.conf[p] = G.conf0[p];
        }
    }
}

// Gauss-Newton steps on the corner coordinates: minimise the weighted squared
// difference between the sampled window and the model prediction for the
// decided modules. Updates q, G.g and G.z.
void refineGrid(const Img& im, Grid& G, const Model& M, float q[8], const float q0[8], int iters) {
    const int P = G.P, N = G.N;
    const size_t PP = (size_t)P * P;
    fwd(makeOp(M, P, N), G.xh.data(), G.pred.data(), G.tmp.data());
    for (int j = KR; j < P - KR; j++)
        for (int i = KR; i < P - KR; i++)
            G.pred[(size_t)j * P + i] += M.b0 + M.bu * G.u(i) + M.bv * G.u(j);
    auto cost = [&](const std::vector<float>& g) {
        double c = 0;
        for (size_t p = 0; p < PP; p++) {
            if (G.om[p] <= 0) continue;
            double r = (G.white - g[p]) * G.scale - G.pred[p];
            c += G.om[p] * r * r;
        }
        return c;
    };
    std::vector<float> g1(PP), gc(PP), gx(PP), gy(PP);
    double c0 = cost(G.g);
    // the image is smooth on the module scale here: one-sided differences of
    // single samples do for the gradient
    const float dpx = std::max(0.25f, 0.1f * G.msPx), eps = 0.25f;
    for (int it = 0; it < iters; it++) {
        // image gradient at the samples, and the motion of every sample with each corner coordinate
        if (!sampleWin(im, q, N, 1.0f, gc, nullptr) || !sampleWin(im, q, N, 1.0f, gx, nullptr, dpx, 0) ||
            !sampleWin(im, q, N, 1.0f, gy, nullptr, 0, dpx))
            return;
        Homog H0, Hk[8];
        if (!quadToHomog(q, N, H0)) return;
        for (int k = 0; k < 8; k++) {
            float q2[8];
            memcpy(q2, q, sizeof(q2));
            q2[k] += eps;
            if (!quadToHomog(q2, N, Hk[k])) return;
        }
        double JTJ[64] = {0}, grad[8] = {0};
        for (int j = KR; j < P - KR; j++)
            for (int i = KR; i < P - KR; i++) {
                const size_t p = (size_t)j * P + i;
                const double w = G.om[p];
                if (w <= 0) continue;
                const float u = i - PAD + 0.5f, v = j - PAD + 0.5f;
                float x0, y0;
                H0.map(u, v, x0, y0);
                const float ddx = (gx[p] - gc[p]) / dpx, ddy = (gy[p] - gc[p]) / dpx;
                double J[8];
                for (int k = 0; k < 8; k++) {
                    float xk, yk;
                    Hk[k].map(u, v, xk, yk);
                    J[k] = -G.scale * (ddx * (xk - x0) + ddy * (yk - y0)) / eps;  // d residual / d q_k
                }
                const double r = (G.white - G.g[p]) * G.scale - G.pred[p];
                for (int a = 0; a < 8; a++) {
                    const double ja = w * J[a];
                    grad[a] += ja * r;
                    for (int b = a; b < 8; b++) JTJ[a * 8 + b] += ja * J[b];
                }
            }
        double tr = 0;
        for (int a = 0; a < 8; a++) tr += JTJ[a * 8 + a];
        if (tr <= 0) return;
        bool ok = false;
        double lam = 1e-3 * tr / 8;
        for (int attempt = 0; attempt < 3 && !ok; attempt++, lam *= 10) {
            double A[64], b[8];
            memcpy(A, JTJ, sizeof(A));
            for (int a = 0; a < 8; a++) { A[a * 8 + a] += lam; b[a] = -grad[a]; }
            if (!cholSolve(A, b, 8)) continue;
            float q2[8];
            bool sane = true;
            for (int a = 0; a < 8; a++) {
                q2[a] = q[a] + (float)b[a];
                // the start registration is good to a fraction of a module
                sane &= std::fabs(q2[a] - q0[a]) < 1.5f * G.msPx;
            }
            if (!sane || !sampleWin(im, q2, N, G.msPx, g1, nullptr)) continue;
            double c1 = cost(g1);
            if (c1 < c0) {
                memcpy(q, q2, sizeof(q2));
                G.g.swap(g1);
                c0 = c1;
                ok = true;
            }
        }
        if (!ok) break;
    }
    for (size_t p = 0; p < PP; p++) G.z[p] = (G.white - G.g[p]) * G.scale;
}

// Sample the window for quad q and set up the known / unknown modules.
// white / scale are taken over when already set (scale > 0).
bool setup(const Img& im, const VersionInfo& vi, const float q[8], float msPx, Grid& G) {
    const int N = vi.size, P = N + 2 * PAD;
    const size_t PP = (size_t)P * P;
    G.N = N; G.P = P; G.msPx = msPx;
    G.w.assign(PP, 0);
    if (!sampleWin(im, q, N, msPx, G.g, &G.w)) return false;
    for (auto* v : {&G.z, &G.zb, &G.x, &G.fr, &G.xh, &G.conf, &G.conf0, &G.om, &G.pred, &G.tmp, &G.y, &G.r, &G.gr})
        v->assign(PP, 0);
    if (G.scale <= 0) {
        // rough black / white levels; the kernel fit absorbs what is left
        std::vector<float> t;
        t.reserve((size_t)(N + 2) * (N + 2));
        for (int j = PAD - 1; j < PAD + N + 1; j++)
            for (int i = PAD - 1; i < PAD + N + 1; i++) t.push_back(G.g[(size_t)j * P + i]);
        size_t lo = t.size() * 3 / 100, hi = t.size() * 97 / 100;
        std::nth_element(t.begin(), t.begin() + lo, t.end());
        float black = t[lo];
        std::nth_element(t.begin(), t.begin() + hi, t.end());
        float white = t[hi];
        if (white - black < 12.0f) return false;
        G.white = white;
        G.scale = 1.0f / (white - black);
    }
    for (size_t p = 0; p < PP; p++) G.z[p] = (G.white - G.g[p]) * G.scale;
    // known modules: function patterns and two rings of quiet zone
    for (int j = 0; j < P; j++)
        for (int i = 0; i < P; i++) {
            const size_t p = (size_t)j * P + i;
            const int mx = i - PAD, my = j - PAD;
            if (mx >= 0 && my >= 0 && mx < N && my < N) {
                int8_t t = vi.tmpl[(size_t)my * N + mx];
                if (t) { G.x[p] = t > 0 ? 1.0f : 0.0f; G.conf0[p] = 1; }
                else { G.x[p] = 0.5f; G.fr[p] = 1; }
            } else if (mx >= -2 && my >= -2 && mx < N + 2 && my < N + 2) {
                G.conf0[p] = 1;
            }
        }
    G.xh = G.x;
    G.conf = G.conf0;
    return true;
}

} // namespace bd

// A hypothesis for the blind stage: registration and blur model from the probe.
struct BlindCand {
    int ver;
    float q[8];
    float msPx;
    float r2;             // fraction of the function pattern variance explained by the blur model
    float white, scale;
    bool freeForm;
    bd::Model M;
    int stamp = 0;        // order of arrival
    bool tried = false;   // went through blindSolve already
};

// Probe: blur kernel and grid from the function patterns alone. Cheap; the
// explained variance tells blurred symbols from everything else and the
// right version from its neighbours.
// Returns 0 when the hypothesis is dismissed at once (next to no work done),
// 1 when it is rejected after the first pass, 2 when `out` is filled.
int blindProbe(const Img& im, const VersionInfo& vi, const float q[8], float msPx, bool trace, BlindCand& out) {
    using namespace bd;
    Grid G;
    if (!setup(im, vi, q, msPx, G)) return 0;
    float qw[8];
    memcpy(qw, q, sizeof(qw));
    Model M, MF;
    memset(&M, 0, sizeof(M));
    gaussKern(0.9f, M);
    bool freeForm = false;
    double var = 0;
    float resA = 1e9f;
    fitWeights(G, M);
    {
        // Anything like a blurred symbol is at least roughly explained by a
        // middling Gaussian; most accidental hypotheses end here.
        fwd(makeOp(M, G.P, G.N), G.xh.data(), G.pred.data(), G.tmp.data());
        double th[4] = {1, 0, 0, 0};
        float r0 = fitAffine(G, G.pred.data(), true, th, &var);
        if (trace) fprintf(stderr, "   blind probe v%d: first look R2 %.3f\n", vi.version, 1.0 - (double)r0 * r0 / std::max(1e-9, var));
        if (r0 > 1e8f || var <= 1e-6 || (double)r0 * r0 > 0.7 * var || th[0] <= 0) return 0;
    }
    for (int pass = 0; pass < 2; pass++) {
        if (pass) fitWeights(G, M);
        Model MG = M;
        float rG = 1e9f, rF = 1e9f;
        if (pass == 0 || !freeForm) {
            if (pass == 0) MG.sigma = 0;
            rG = fitGauss(G, MG, &var);
        }
        if (pass == 0 || freeForm) {
            memset(&MF, 0, sizeof(MF));
            rF = fitFree(G, MF, 2, 1e-3f);
        }
        // a free 5x5 kernel that explains the function patterns much better
        // than any Gaussian: motion blur
        if (pass == 0) freeForm = rF < 0.8f * rG;
        M = freeForm ? MF : MG;
        resA = freeForm ? rF : rG;
        if (resA > 1e8f || var <= 1e-6) return 1;
        if (pass == 0 && (double)resA * resA > 0.5 * var) return 1;  // nothing like a blurred symbol
        if (trace)
            fprintf(stderr, "   blind probe v%d pass %d: gauss sigma %.3f res %.4f | free res %.4f -> %s  R2 %.3f\n", vi.version,
                    pass, MG.sigma, rG, rF, freeForm ? "free" : "gauss", 1.0 - (double)resA * resA / var);
        refineGrid(im, G, M, qw, q, pass + 1);
    }
    out.ver = vi.version;
    memcpy(out.q, qw, sizeof(qw));
    out.msPx = msPx;
    out.r2 = (float)(1.0 - (double)resA * resA / var);
    out.white = G.white;
    out.scale = G.scale;
    out.freeForm = freeForm;
    out.M = M;
    return 2;
}

// The expensive part: alternate modules / kernel / grid and try to decode.
bool blindSolve(const Img& im, const VersionInfo& vi, BlindCand& cand, int effort, bool trace, Result& res) {
    using namespace bd;
    Grid G;
    G.white = cand.white;
    G.scale = cand.scale;
    if (!setup(im, vi, cand.q, cand.msPx, G)) return false;
    const int N = G.N, P = G.P;
    const size_t PP = (size_t)P * P;
    float qw[8], q0[8];
    memcpy(qw, cand.q, sizeof(qw));
    memcpy(q0, cand.q, sizeof(q0));
    Model M = cand.M;
    const bool freeForm = cand.freeForm;
    for (size_t p = 0; p < PP; p++)
        if (G.fr[p] != 0) G.x[p] = std::min(1.0f, std::max(0.0f, G.z[p]));
    std::vector<float> soft((size_t)N * N);
    auto tryDecode = [&]() {
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) soft[(size_t)j * N + i] = G.x[(size_t)(j + PAD) * P + i + PAD] - 0.5f;
        if (!decodeSoft(soft, vi, false, res)) return false;
        memcpy(res.corners, qw, sizeof(qw));
        res.framesUsed = 1;
        return true;
    };
    auto dump = [&](const char* tag, float rr) {
        if (!trace) return;
        fprintf(stderr, "   blind %s: res %.4f sigma %.3f x ", tag, rr, M.sigma);
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) fputc(G.x[(size_t)(j + PAD) * P + i + PAD] > 0.5f ? '1' : '0', stderr);
        fputc('\n', stderr);
    };
    const int rounds = effort >= 2 ? 5 : 3;
    for (int rd = 0; rd < rounds; rd++) {
        applyBias(G, M);
        solveModules(G, M, 150, true);
        if (tryDecode()) return true;
        decide(G);
        fitWeights(G, M);
        float rr;
        if (!freeForm) rr = fitGauss(G, M);
        else rr = fitFree(G, M, rd < 2 ? 2 : KR, 3e-3f);
        if (rr > 1e8f) return false;
        refineGrid(im, G, M, qw, q0, 1);
        dump("round", rr);
    }
    applyBias(G, M);
    solveModules(G, M, 300, true);
    dump("final", 0);
    return tryDecode();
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
    struct Place { P2 c; float size; int used; };
    std::vector<Place> places;  // heavy attempts by place (centre of the hypothesis)
    int extraLeft = 0;          // heavy attempts beyond the budget that places with a small share may still get
    std::vector<BlindCand> blindCands;  // blurred hypotheses for the blind stage (see runBlind)
    int blindProbes = 0;        // remaining probes for such hypotheses
    int blindSolves = 0;        // remaining runs of the expensive blind stage
    int blurOnlyLeft = 0;       // remaining blob triples that are judged by the blur probe alone
    int blindSeen = 0;          // probes that looked like a blurred symbol
    float noise = 0;            // estimated sensor noise sigma of the input
    std::vector<FitEntry> microCand;  // finders to try as Micro QR symbols
    std::vector<P2> loose;            // multi: well fitted finder patterns left over by the passes so far
    bool lastPlausible = true;  // did the last tryVersion pass the function pattern check?
    float detNoise = -1;        // noise of the current detection image if it is not derived from c.noise
    int tryLimit = 0;           // > 0: at most this many triples per pass (cheap extra passes)
    bool negative = false;      // im is the negative of the input image
    bool allowPairs = false;    // also try symbols with a hidden finder (second pass)
    bool trace = false;
    // tiny symbols (see runTiny): small finder candidates of all passes, and the fitted ones
    std::vector<Finder> tinyPool;
    size_t tinySeen = 0;             // pool entries already looked at
    std::vector<Finder> tinyF;       // fitted finders (Finder.ms: module size along the image axes)
    std::vector<FitEntry> tinyFits;  // their frames, index aligned with tinyF
    size_t tinyTried = 0;            // finders that already took part in the triple search
    size_t tinySearched = 0;         // finders already used as seeds
    int tinySeeds = 0;               // seeded searches done
    int tinyBudget = -1;             // heavy attempts left for the tiny pass (-1: not set yet)
};
#define TRACE(...) do { if (c.trace) fprintf(stderr, __VA_ARGS__); } while (0)

// Tiny symbols: decode through the pixel model (see PixModel). q holds the
// registration found so far (symbol corners) and is refined on the way.
//  1. The three finder zones, whose modules are all known, give the blur
//     width, the photometry and an affine registration update. A hypothesis
//     that cannot explain its own finder zones ends here.
//  2. All pixels of the symbol are solved for the module values.
//  3. The solution (alignment patterns, timing, data) drives a registration
//     update of all four corners, and the solve is repeated.
bool decodeTiny(Ctx& c, float q[8], const VersionInfo& vi, Result& res) {
    const int N = vi.size;
    const Img& im = c.im;
    const float Q = (float)PM_Q;
    std::vector<float> kn, x0;
    knownModules(vi, kn);
    x0 = kn;
    for (float& v : x0)
        if (v < 0) v = 0.5f;
    Photo ph;
    ph.cx = 0.25f * (q[0] + q[2] + q[4] + q[6]);
    ph.cy = 0.25f * (q[1] + q[3] + q[5] + q[7]);
    ph.inv = 2.0f / std::max(4.0f, std::hypot(q[4] - q[0], q[5] - q[1]));
    PixModel Z, M;
    std::vector<float> p, e, z;
    // residual in darkness units; false if the photometry is not that of a dark-on-light symbol
    auto residual = [&](const PixModel& m) {
        const int R = m.rows();
        e.resize(R);
        for (int r = 0; r < R; r++) {
            const float g = ph.gain(m.px[r], m.py[r]);
            if (g > -6.0f) return false;
            e[r] = (m.y[r] - ph.white(m.px[r], m.py[r])) / g - p[r];
        }
        return true;
    };
    auto zones = [&](float sigma, bool deriv) {
        Homog H;
        if (!quadToHomog(q, N, H)) return false;
        const PsfTaps T = makeTaps(sigma);
        Z.clear(N);
        if (!addPixRows(im, H, T, -Q, -Q, 8, 8, kn.data(), true, deriv, Z) ||
            !addPixRows(im, H, T, N - 8.0f, -Q, N + Q, 8, kn.data(), true, deriv, Z) ||
            !addPixRows(im, H, T, -Q, N - 8.0f, 8, N + Q, kn.data(), true, deriv, Z))
            return false;
        if (Z.rows() < 60) return false;
        pixApply(Z, x0.data(), Z.val, p);
        return fitPhoto(Z, p, true, ph);
    };
    auto align = [&](float sigma, int steps) {
        for (int i = 0; i < steps; i++) {
            if (!zones(sigma, true) || !residual(Z)) return false;
            if (!registrationStep(Z, x0.data(), e, true, q)) return false;
        }
        return true;
    };
    float sigma = 0.45f;
    const auto t0 = std::chrono::steady_clock::now();
    // A first look before any optimisation: the registration handed in is
    // good to about half a pixel, which leaves a true symbol with most of
    // its finder zones explained. Whatever explains nothing is dropped.
    if (!zones(sigma, false)) return false;
    TRACE("  v%d pixel model: first look r2 %.3f\n", vi.version, ph.r2);
    if (ph.r2 < 0.25f) return false;
    if (!align(sigma, 2)) return false;
    // Blur width: the one that explains the finder zones best. Three widths
    // bracket the minimum of the residual (the bracket moves if the minimum
    // lies at its border); the vertex of the parabola through them is taken.
    {
        const float h = 0.17f;
        float sg[3] = {sigma - h, sigma, sigma + h}, rm[3];
        for (int k = 0; k < 3; k++) {
            if (!zones(sg[k], false)) return false;
            rm[k] = ph.rms;
        }
        for (int shift = 0; shift < 2; shift++) {
            const bool down = rm[0] < rm[1] && rm[0] <= rm[2] && sg[0] - h > 0.05f;
            const bool up = rm[2] < rm[1] && rm[2] < rm[0];
            if (!down && !up) break;
            const int keep = down ? 0 : 2, drop = down ? 2 : 0;
            sg[drop] = sg[1]; rm[drop] = rm[1];
            sg[1] = sg[keep]; rm[1] = rm[keep];
            sg[keep] = sg[1] + (down ? -h : h);
            if (!zones(sg[keep], false)) return false;
            rm[keep] = ph.rms;
        }
        const float den = rm[0] - 2 * rm[1] + rm[2];
        int m = rm[0] < rm[1] ? (rm[0] < rm[2] ? 0 : 2) : (rm[1] <= rm[2] ? 1 : 2);
        sigma = sg[m];
        if (m == 1 && den > 1e-4f) sigma = sg[1] + 0.5f * h * (rm[0] - rm[2]) / den;
        sigma = std::min(sg[2], std::max(sg[0], sigma));
    }
    if (!align(sigma, 1)) return false;
    if (!zones(sigma, false)) return false;
    TRACE("  v%d pixel model: sigma %.2f px, finder zones r2 %.3f rms %.1f (%d px, %.2f ms)\n", vi.version, sigma, ph.r2,
          ph.rms, Z.rows(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (ph.r2 < 0.80f || !residual(Z)) return false;

    std::vector<float> x(x0), soft((size_t)N * N);
    const PsfTaps T = makeTaps(sigma);
    static const int iters[3] = {40, 60, 80};
    for (int round = 0; round < 3; round++) {
        Homog H;
        if (!quadToHomog(q, N, H)) return false;
        M.clear(N);
        const bool more = round < 2;
        if (!addPixRows(im, H, T, -Q, -Q, N + Q, N + Q, kn.data(), false, more, M)) return false;
        if (M.rows() < N * N * 3 / 5) return false;
        const int R = M.rows();
        z.resize(R);
        for (int r = 0; r < R; r++) {
            const float g = ph.gain(M.px[r], M.py[r]);
            if (g > -6.0f) return false;
            z[r] = (M.y[r] - ph.white(M.px[r], M.py[r])) / g;
        }
        solvePix(M, z, kn, iters[round], x);
        const int P = M.P;
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) soft[(size_t)j * N + i] = x[(size_t)(j + PM_Q) * P + i + PM_Q] - 0.5f;
        if (decodeSoft(soft, vi, true, res)) return true;
        if (!more) break;
        // photometry and registration from the whole symbol
        pixApply(M, x.data(), M.val, p);
        Photo ph2 = ph;
        if (fitPhoto(M, p, true, ph2)) ph = ph2;
        TRACE("  v%d pixel model: round %d r2 %.3f rms %.1f (%d px, %.2f ms)\n", vi.version, round, ph.r2, ph.rms, R,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        if (!residual(M) || !registrationStep(M, x.data(), e, false, q)) return false;
    }
    return false;
}

bool sameSymbol(const Result& a, const Result& b);

// Probe a registered hypothesis for the blind stage and remember it when it
// looks like a blurred symbol.
void addBlindCand(Ctx& c, const VersionInfo& vi, const float q[8], float msPx) {
    if (c.blindProbes <= 0) return;
    BlindCand bc;
    auto t0 = std::chrono::steady_clock::now();
    const int st = blindProbe(c.im, vi, q, msPx, c.trace, bc);
    TRACE("   blind probe v%d: %.2f ms\n", vi.version, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (st > 0) c.blindProbes -= std::max(1, vi.size * vi.size / 1000);  // the work grows with the symbol area
    if (st < 2 || bc.r2 < 0.8f) return;
    bc.stamp = ++c.blindSeen;
    if (bc.r2 < 0.85f) return;
    for (BlindCand& o : c.blindCands) {  // seen before: keep the better explained registration
        if (o.ver != bc.ver) continue;
        float d = 0;
        for (int i = 0; i < 8; i++) d = std::max(d, std::fabs(o.q[i] - bc.q[i]));
        if (d < msPx) {
            if (bc.r2 > o.r2 && !o.tried) o = bc;
            return;
        }
    }
    c.blindCands.push_back(bc);
}

inline bool insideQuad(const float* q, float x, float y) {
    bool pos = false, neg = false;
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        float cr = (q[2 * j] - q[2 * i]) * (y - q[2 * i + 1]) - (q[2 * j + 1] - q[2 * i + 1]) * (x - q[2 * i]);
        if (cr > 0) pos = true; else neg = true;
    }
    return !(pos && neg);
}

// Run the expensive blind stage for one hypothesis.
bool solveBlindCand(Ctx& c, BlindCand& bc, Result& res) {
    c.blindSolves--;
    bc.tried = true;
    auto t0 = std::chrono::steady_clock::now();
    const bool ok = blindSolve(c.im, versionInfo(bc.ver), bc, c.opt.effort, c.trace, res);
    TRACE(" blind stage: v%d R2 %.3f %s, %.2f ms\n", bc.ver, bc.r2, ok ? "decoded" : "failed",
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (ok) TRACE("  v%d decoded (blind)\n", bc.ver);
    return ok;
}

// Last resort, after every other strategy: blind deblurring of the remaining
// hypotheses that are best explained by a blurred symbol.
void runBlind(Ctx& c, std::vector<Result>& results) {
    if (c.blindCands.empty() || (!results.empty() && !c.opt.multi)) return;
    std::sort(c.blindCands.begin(), c.blindCands.end(), [](const BlindCand& a, const BlindCand& b) { return a.r2 > b.r2; });
    for (BlindCand& bc : c.blindCands) {
        if (c.blindSolves <= 0) break;
        if (bc.tried) continue;
        float cx = 0, cy = 0;
        for (int i = 0; i < 4; i++) { cx += 0.25f * bc.q[2 * i]; cy += 0.25f * bc.q[2 * i + 1]; }
        bool skip = false;
        for (const Result& r : results) skip |= insideQuad(r.corners, cx, cy);
        // another reading of the same symbol (version, rotation) that the probe explains clearly worse
        for (const BlindCand& o : c.blindCands) skip |= o.tried && insideQuad(o.q, cx, cy) && o.r2 > bc.r2 + 0.03f;
        if (skip) continue;
        Result r;
        if (!solveBlindCand(c, bc, r)) continue;
        bool dup = false;
        for (const Result& o : results) dup |= sameSymbol(o, r);
        if (!dup) results.push_back(std::move(r));
        if (!c.opt.multi) return;
    }
}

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
        if (flattenShadow(samples, N, c.negative)) {
            normalizeSamples(samples, N, z);
            if (decodeDirect(z, vi, res)) return finish("direct, shadow removed");
        }
        if (ver >= 7 && !directOnly && buildMesh(im, H, vi, mesh)) {
            sampleGrid(im, H, N, msPx, samples, &mesh);
            normalizeSamples(samples, N, z);
            if (decodeDirect(z, vi, res)) return finish("mesh");
            if (flattenShadow(samples, N, c.negative)) {
                normalizeSamples(samples, N, z);
                if (decodeDirect(z, vi, res)) return finish("mesh, shadow removed");
            }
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
    {
        // The heavy stages run on a budget per scan. When it is used up, a
        // place that has had little of it still gets a share, so that what
        // else is in the frame (other symbols that cannot be read, clutter)
        // does not decide whether this symbol is read.
        const int cost = std::max(1, (N * N) / 4000);  // grows with the symbol area
        const P2 ctr{0.25f * (tl.x + tr.x + bl.x + br.x), 0.25f * (tl.y + tr.y + bl.y + br.y)};
        const float size = 0.5f * (std::hypot(tr.x - tl.x, tr.y - tl.y) + std::hypot(bl.x - tl.x, bl.y - tl.y));
        Ctx::Place* place = nullptr;
        for (Ctx::Place& pl : c.places)
            if (std::hypot(pl.c.x - ctr.x, pl.c.y - ctr.y) < 0.35f * std::max(size, pl.size)) { place = &pl; break; }
        if (c.heavyBudget <= 0) {
            const int share = c.heavyBudgetInit / 3;
            if ((place ? place->used : 0) >= share || c.extraLeft < cost) return false;
            c.extraLeft -= cost;
        }
        c.heavyBudget -= cost;
        if (!place) {
            c.places.push_back({ctr, size, 0});
            place = &c.places.back();
        }
        place->used += cost;
    }
    c.tried.push_back({tl, tr, bl, br, ver});

    float score = refineQuad(im, q, N, tp, msPx);
    TRACE("  v%d refine score %.3f ms %.2f quad %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f\n", ver, score, msPx, q[0], q[1],
          q[2], q[3], q[4], q[5], q[6], q[7]);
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
    if (!useMesh && ver >= 2 && msPx >= 2.0f) {  // a curved surface, where no alignment mesh follows it
        Mesh bow;
        if (findBow(im, H, N, tp, bow)) {
            std::vector<float> sb, zw;
            sampleGrid(im, H, N, msPx, sb, &bow);
            normalizeSamples(sb, N, zw);
            TRACE("  v%d bowed grid\n", ver);
            if (decodeDirect(zw, vi, res)) return finish("bowed");
        }
    }
    {  // the later stages keep the plain samples: the closing is too rough for the blur model
        std::vector<float> flat(samples), zf;
        if (flattenShadow(flat, N, c.negative)) {
            normalizeSamples(flat, N, zf);
            if (decodeDirect(zf, vi, res)) return finish("refined, shadow removed");
        }
    }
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
    // Tiny modules: resampling the grid loses too much; decode from the pixels.
    if (msPx < 1.75f && c.opt.effort >= 1) {
        float qt[8];
        memcpy(qt, q, sizeof(q));
        if (decodeTiny(c, qt, vi, res)) {
            memcpy(q, qt, sizeof(q));
            return finish("pixel model");
        }
    }
    // heavy defocus / motion blur: remember the hypothesis for the blind stage
    if (c.opt.effort >= 1 && score > 0.4f) addBlindCand(c, vi, q, msPx);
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
    // A mediocre fit may be a neighbouring optimum (frame turned or scaled):
    // another start direction gets its chance before it is taken for good.
    if (best >= 0 && (fits[best].score >= 0.8f || n >= (blob ? 2 : 3) || hit >= 0)) return fits[best];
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
        // Strongly foreshortened pattern: the square start frame is too far
        // off. The covariance of the dark core gives A A^T of the true frame
        // A (the core is the image of a 3x3 module square, covariance 0.75 I),
        // so A = sqrt(cov / 0.75) R; the rotation R is found by trying.
        const Finder& f = fs[idx];
        const double a = f.sxx / 0.75, b = f.sxy / 0.75, d = f.syy / 0.75, det = a * d - b * b;
        if (e.score < 0.75f && det > 1e-6 && a > 0 && d > 0) {
            const double sq = std::sqrt(det), t = std::sqrt(a + d + 2 * sq);
            const float s00 = (float)((a + sq) / t), s01 = (float)(b / t), s11 = (float)((d + sq) / t);
            // start frames by how well they correlate before any optimisation
            FitEntry g[6];
            for (int k = 0; k < 6; k++) {
                const float th = (float)k * (PI / 12), co = std::cos(th), si = std::sin(th);
                g[k] = e;
                g[k].c = P2{f.x, f.y};
                g[k].au = P2{s00 * co + s01 * si, s01 * co + s11 * si};
                g[k].av = P2{-s00 * si + s01 * co, -s01 * si + s11 * co};
                P2 tc = g[k].c, tu = g[k].au, tv = g[k].av;
                g[k].score = fitFinder(c.im, tc, tu, tv, true, true, true);  // score only
            }
            std::sort(g, g + 6, [](const FitEntry& x, const FitEntry& y) { return x.score > y.score; });
            // The two best are fitted, unless they do not resemble a finder
            // pattern at all (texture). Only a clear success replaces the
            // square fit: a mediocre frame would be taken for good and keep
            // other start directions out.
            for (int k = 0; k < 2 && g[k].score >= 0.2f && e.score < 0.85f; k++) {
                const float sc = fitFinder(c.im, g[k].c, g[k].au, g[k].av, true);
                if (sc >= 0.75f && sc > e.score) { e = g[k]; e.score = sc; }
            }
        }
    } else {
        // blob detections carry only a coarse scale: fit from several
        static const float scales[4] = {1.0f, 1.5f, 2.2f, 0.7f};
        e.score = -1;
        for (int k = 0; k < 4; k++) {
            FitEntry t = start(scales[k]);
            t.score = fitFinder(c.im, t.c, t.au, t.av, true, false);
            if (t.score > e.score) e = t;
            if (e.score > 0.7f) break;
        }
    }
    fits.push_back(e);
    return (best >= 0 && fits[best].score >= e.score) ? fits[best] : fits.back();
}

// pick the frame axis closest to direction (dx, dy), pointing the same way
inline P2 axisAlong(const FitEntry& f, float dx, float dy) {
    P2 a = f.au, b = f.av;
    if (std::fabs(a.x * dx + a.y * dy) < std::fabs(b.x * dx + b.y * dy)) a = b;
    if (a.x * dx + a.y * dy < 0) a = P2{-a.x, -a.y};
    return a;
}

// Blind stage for a registered geometry: probe the versions around the
// estimate that were not probed yet (`skip`) and work on the best explained
// reading right away when it is convincingly a blurred symbol - the search
// usually ends here. Less convincing ones wait until everything else has been
// tried (runBlind).
bool blindGeometry(Ctx& c, P2 tl, P2 tr, P2 bl, P2 br, int vEst, const int* skip, int nskip, int stamp0, Result& res) {
    for (int d = -1; d <= 1; d++) {
        const int ver = vEst + d;
        bool seen = ver < 1 || ver > 40;
        for (int k = 0; k < nskip; k++) seen |= skip[k] == ver;
        if (seen) continue;
        const int N = ver * 4 + 17;
        float q[8];
        const P2 mp[4] = {{3.5f, 3.5f}, {N - 3.5f, 3.5f}, {3.5f, N - 3.5f}, {N - 3.5f, N - 3.5f}};
        const P2 ip[4] = {tl, tr, bl, br};
        if (!quadFromPoints(mp, ip, N, q)) continue;
        float msPx = 0.5f * (std::hypot(tr.x - tl.x, tr.y - tl.y) + std::hypot(bl.x - tl.x, bl.y - tl.y)) / (N - 7);
        addBlindCand(c, versionInfo(ver), q, msPx);
    }
    BlindCand* best = nullptr;
    for (BlindCand& bc : c.blindCands)
        if (bc.stamp > stamp0 && !bc.tried && (!best || bc.r2 > best->r2)) best = &bc;
    return best && best->r2 >= 0.9f && c.blindSolves > 0 && solveBlindCand(c, *best, res);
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
    const int blindSeen0 = c.blindSeen;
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
    // Heavy blur wipes out the timing patterns, so the ranking above says
    // nothing about the version: let the blur probe judge the neighbours of
    // the estimate as well.
    if (c.blindSeen != blindSeen0) return blindGeometry(c, tl, tr, bl, br, vEst, tried, nt, blindSeen0, res);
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
    // Blob triples whose finders correlate poorly with the sharp template may
    // still be heavily blurred finders: those go to the blur probe only.
    bool blurOnly = false;
    if (minFit < (blob ? 0.4f : 0.5f)) {
        TRACE(" triple (%.1f,%.1f)(%.1f,%.1f)(%.1f,%.1f) rejected: fit %.2f\n", tl.x, tl.y, tr.x, tr.y, bl.x, bl.y, minFit);
        if (!blob || minFit < 0.2f || c.opt.effort < 2 || c.blindProbes <= 0 || c.blurOnlyLeft <= 0) return false;
        blurOnly = true;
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
    if (blurOnly) {
        // small symbols with modules of a few pixels only: nothing else is readable at this blur
        if (vEst > 10 || 0.5f * (mu + mv) < 2.0f) return false;
        c.blurOnlyLeft--;
        return blindGeometry(c, tl, tr, bl, br, vEst, nullptr, 0, c.blindSeen, res);
    }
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
    fitFinder(c.im, A.c, A.au, A.av, false, true, true);  // exact frame: it is extrapolated below
    const FitEntry* fb = &finderFit(c, fs, fits, ib, A.au.x, A.au.y, false);
    if (fb->score < 0.6f) return false;
    FitEntry B = *fb;
    fitFinder(c.im, B.c, B.au, B.av, false, true, true);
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
    struct Cand { float score; int rot, m, mir; };
    Cand cand[32];
    int nc = 0;
    const float msPx = 0.5f * (std::hypot(f.au.x, f.au.y) + std::hypot(f.av.x, f.av.y));
    auto quad = [&](int rot, int mir, int N, float q[8]) {
        P2 u = f.au, v = f.av;
        if (u.x * v.y - u.y * v.x < 0) v = P2{-v.x, -v.y};  // right-handed frame
        for (int r = 0; r < rot; r++) { P2 t = u; u = v; v = P2{-t.x, -t.y}; }
        if (mir) std::swap(u, v);  // mirrored symbol: module x runs along the other axis
        const float cx[4] = {0, (float)N, (float)N, 0}, cy[4] = {0, 0, (float)N, (float)N};
        for (int i = 0; i < 4; i++) {
            q[2 * i] = f.c.x + (cx[i] - 3.5f) * u.x + (cy[i] - 3.5f) * v.x;
            q[2 * i + 1] = f.c.y + (cx[i] - 3.5f) * u.y + (cy[i] - 3.5f) * v.y;
        }
    };
    // A Micro QR symbol stands alone: the ring of modules around it is light.
    // (A finder that belongs to a regular symbol has data there, and its
    // neighbourhood can imitate a short timing pattern by chance.)
    auto quietRing = [&](const Homog& H, int N) {
        float dark = 0, light = 0, x, y;
        for (int k = -1; k <= 1; k++) {  // finder core and its light ring give the two levels
            H.map(3.5f + k, 3.5f, x, y); dark += bil(im, x, y);
            H.map(3.5f, 3.5f + k, x, y); dark += bil(im, x, y);
            H.map(3.5f + 2 * k, 1.5f, x, y); light += bil(im, x, y);
            H.map(1.5f, 3.5f + 2 * k, x, y); light += bil(im, x, y);
        }
        const float thr = (dark + light) / 12.0f;
        int n = 0, bad = 0;
        for (int i = -1; i <= N; i++) {
            const float px[4] = {i + 0.5f, i + 0.5f, -0.5f, N + 0.5f}, py[4] = {-0.5f, N + 0.5f, i + 0.5f, i + 0.5f};
            for (int k = 0; k < 4; k++) {
                H.map(px[k], py[k], x, y);
                n++;
                bad += bil(im, x, y) < thr;
            }
        }
        return bad * 5 <= n;  // at most 20% dark samples
    };
    for (int mir = 0; mir < 2; mir++)
        for (int rot = 0; rot < 4; rot++)
            for (int m = 1; m <= 4; m++) {
                const VersionInfo& vi = versionInfo(40 + m);
                const TPts& tp = templatePts(40 + m);
                float q[8];
                Homog H;
                quad(rot, mir, vi.size, q);
                if (!quadToHomog(q, vi.size, H)) continue;
                float timing =
                    templateScore(im, H, tp.tx.data(), tp.ty.data(), tp.tt.data(), nullptr, (int)tp.tx.size(), 1);
                if (timing < 0.45f || !quietRing(H, vi.size)) continue;
                // non-mirrored readings first when the scores are close
                cand[nc++] = {funcScore(im, H, tp, 1) + 0.5f * timing - 0.02f * mir, rot, m, mir};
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
        quad(cand[i].rot, cand[i].mir, N, q);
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
                res.fnc1 = 0;
                res.segments = dec.segs;
                res.version = cand[i].m;
                res.micro = true;
                res.ecLevel = "-LMLMLMQ"[sym];
                res.mask = mask;
                res.mirrored = cand[i].mir != 0;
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
                // arms as unequal as 1:3 only for patterns that are foreshortened themselves
                if (ratio < 0.3f || (ratio < 0.4f && f[a].sxx <= 0 && f[b].sxx <= 0 && f[c].sxx <= 0)) continue;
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
    // the same place and about the same size: a small copy next to (or
    // inside) a large symbol with the same content is a symbol of its own
    auto side = [](const Result& r) {
        float s = 0;
        for (int i = 0; i < 4; i++) {
            const int j = (i + 1) & 3;
            s += std::hypot(r.corners[2 * j] - r.corners[2 * i], r.corners[2 * j + 1] - r.corners[2 * i + 1]);
        }
        return 0.25f * s;
    };
    const float sa = side(a), sb = side(b);
    if (sa > 1.6f * sb || sb > 1.6f * sa) return false;
    return std::hypot(ax - bx, ay - by) * 0.25f < 0.4f * std::min(sa, sb);
}

// Is (x, y) inside the outline of the symbol?
bool insideQuad(const Result& r, float x, float y) {
    bool pos = false, neg = false;
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        float cr = (r.corners[2 * j] - r.corners[2 * i]) * (y - r.corners[2 * i + 1]) -
                   (r.corners[2 * j + 1] - r.corners[2 * i + 1]) * (x - r.corners[2 * i]);
        if (cr > 0) pos = true; else neg = true;
    }
    return !(pos && neg);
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
        if (c.detNoise >= 0) dn = c.detNoise;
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
        fs[i].sxx *= inv * inv; fs[i].sxy *= inv * inv; fs[i].syy *= inv * inv;
    }
    // Small candidates are remembered across passes: at about one pixel per
    // module every binarization shows a different subset of the finders.
    if (c.opt.effort >= 1)
        for (size_t i = 0; i < fs.size() && c.tinyPool.size() < 256; i++)
            if (fs[i].ms < 2.2f) {
                c.tinyPool.push_back(fs[i]);
                c.tinyPool.back().count = std::max(1, (int)std::lround(fs[i].count * inv));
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
    auto inside = [](const Result& r, float x, float y) { return insideQuad(r, x, y); };
    for (size_t i = 0; i < fs.size(); i++)
        for (const Result& r : results)
            if (inside(r, fs[i].x, fs[i].y)) used[i] = 1;
    int maxTry = c.opt.effort == 0 ? 6 : (c.opt.effort == 1 ? 30 : 80);
    if (binMode < 0) maxTry = 30;  // blob triples are expensive to verify
    if (c.tryLimit > 0) maxTry = std::min(maxTry, c.tryLimit);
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
    // Remember the remaining well supported finders. They are tried as Micro QR
    // symbols once the regular search of this pass has finished (see runMicro),
    // and when all symbols are wanted they keep the search going: a finder
    // pattern that no symbol accounts for is a symbol still to be read.
    if ((c.opt.micro || c.opt.multi) && binMode >= 0) {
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
            if (c.opt.multi && f->score >= 0.7f && c.loose.size() < 64) c.loose.push_back(f->c);
        }
    }
    return false;
}

// Try the collected single finders as Micro QR symbols.
void runMicro(Ctx& c, std::vector<Result>& results) {
    std::vector<FitEntry> cand;
    cand.swap(c.microCand);
    if (!c.opt.micro) return;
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
        FitEntry exact = f;  // the single frame is extrapolated over the whole symbol
        fitFinder(c.im, exact.c, exact.au, exact.av, false, true, true);
        if (tryMicro(c, exact, r)) {
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            if (!dup) results.push_back(std::move(r));
        }
    }
}

// Correlation of the matched finder template tv (softFinder) with the image
// in the frame (c, au, av), without any optimisation.
float softFinderScore(const Img& im, P2 c, P2 au, P2 av, const float* tv) {
    double sw = 0, sv = 0, svv = 0, st = 0, stt = 0, stv = 0;
    for (int i = 0; i < 81; i++) {
        const int dx = i % 9 - 4, dy = i / 9 - 4;
        const float v = 255.0f - bil(im, c.x + dx * au.x + dy * av.x, c.y + dx * au.y + dy * av.y);
        const float w = std::max(std::abs(dx), std::abs(dy)) == 4 ? 0.5f : 1.0f, t = tv[i];
        sw += w; sv += w * v; svv += w * v * v; st += w * t; stt += w * t * t; stv += w * t * v;
    }
    const double mv = sv / sw, mt = st / sw;
    const double vv = svv / sw - mv * mv, vt = stt / sw - mt * mt;
    if (vv < 4.0) return 0.0f;
    return (float)((stv / sw - mv * mt) / std::sqrt(vv * vt));
}

inline bool inQuad(const float* q, float x, float y) {
    bool pos = false, neg = false;
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        float cr = (q[2 * j] - q[2 * i]) * (y - q[2 * i + 1]) - (q[2 * j + 1] - q[2 * i + 1]) * (x - q[2 * i]);
        if (cr > 0) pos = true; else neg = true;
    }
    return !(pos && neg);
}

// Last resort of the tiny pass. A symbol that lies along the pixel grid at
// one pixel per module, half a pixel out of phase, shows its finders as grey
// squares with a dark dot: no run pattern and no blob at the scales of the
// blob detector. The small candidates of such a frame still gather on the
// symbol (accidental run patterns in the data area), so the densest group of
// them marks a region of interest; in it every dark 3x3 core in a lighter
// 9x9 surround becomes a candidate for the matched-template fit.
void tinyCores(Ctx& c) {
    const Img& im = c.im;
    const std::vector<Finder>& pool = c.tinyPool;
    if (pool.empty()) return;
    size_t best = 0;
    int bestN = -1;
    for (size_t i = 0; i < pool.size(); i++) {
        int n = 0;
        for (const Finder& g : pool) n += std::fabs(g.x - pool[i].x) < 24 && std::fabs(g.y - pool[i].y) < 24;
        if (n > bestN) { bestN = n; best = i; }
    }
    float cx = 0, cy = 0;
    int n = 0;
    for (const Finder& g : pool)
        if (std::fabs(g.x - pool[best].x) < 24 && std::fabs(g.y - pool[best].y) < 24) { cx += g.x; cy += g.y; n++; }
    cx /= n; cy /= n;
    const int R = 44;
    const int x0 = std::max(4, (int)cx - R), x1 = std::min(im.w - 5, (int)cx + R);
    const int y0 = std::max(4, (int)cy - R), y1 = std::min(im.h - 5, (int)cy + R);
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    if (w < 16 || h < 16) return;
    // surround mean minus core mean, from horizontal 3- and 9-sums
    std::vector<int> h3((size_t)w * (h + 8)), h9((size_t)w * (h + 8));
    int lo = 255, hi = 0;
    for (int y = y0 - 4; y <= y1 + 4; y++) {
        const uint8_t* p = im.d + (size_t)y * im.stride;
        int* a3 = h3.data() + (size_t)(y - y0 + 4) * w;
        int* a9 = h9.data() + (size_t)(y - y0 + 4) * w;
        for (int x = x0; x <= x1; x++) {
            int s3 = p[x - 1] + p[x] + p[x + 1];
            a3[x - x0] = s3;
            a9[x - x0] = s3 + p[x - 4] + p[x - 3] + p[x - 2] + p[x + 2] + p[x + 3] + p[x + 4];
            lo = std::min(lo, (int)p[x]); hi = std::max(hi, (int)p[x]);
        }
    }
    std::vector<float> resp((size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int c3 = 0, c9 = 0;
            for (int k = 3; k <= 5; k++) c3 += h3[(size_t)(y + k) * w + x];
            for (int k = 0; k <= 8; k++) c9 += h9[(size_t)(y + k) * w + x];
            resp[(size_t)y * w + x] = (c9 - c3) / 72.0f - c3 / 9.0f;
        }
    struct Peak { float r; int x, y; };
    std::vector<Peak> peaks;
    const float thr = 0.2f * (hi - lo);
    for (int y = 2; y < h - 2; y++)
        for (int x = 2; x < w - 2; x++) {
            const float r = resp[(size_t)y * w + x];
            if (r < thr) continue;
            bool isMax = true;
            for (int j = -2; j <= 2 && isMax; j++)
                for (int i = -2; i <= 2; i++)
                    if (resp[(size_t)(y + j) * w + x + i] > r) { isMax = false; break; }
            if (isMax) peaks.push_back(Peak{r, x, y});
        }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.r > b.r; });
    if (peaks.size() > 12) peaks.resize(12);
    for (const Peak& pk : peaks) c.tinyPool.push_back(Finder{x0 + pk.x + 0.5f, y0 + pk.y + 0.5f, 1.0f, 1});
    TRACE("tiny: %zu dark cores around (%.0f,%.0f) join the candidates\n", peaks.size(), cx, cy);
}

// Tiny symbols (about 1 to 1.7 pixels per module). The run-length detector
// rarely sees all three finders of such a symbol in one binarization, but
// over the passes most of them turn up at least once. This pass
//  1. fits every pooled small candidate with the matched template, which
//     tells true finders from accidental run patterns far better than the
//     binary template does at this size,
//  2. looks for the missing finders along the module axes of the fitted ones
//     (a symbol's finders lie on those axes at equal distance), by template
//     matching in the grey image, and
//  3. sends finder triples through the normal registration and decoding.
// It keeps its state between calls, so calling it again only handles what
// later passes added. Returns true if scanning can stop.
bool runTiny(Ctx& c, std::vector<Result>& results, bool last = false) {
    if (last && results.empty() && c.tinyF.empty()) tinyCores(c);
    if (c.tinyPool.size() == c.tinySeen) return false;
    const Img& im = c.im;
    std::vector<Finder>& fs = c.tinyF;
    std::vector<FitEntry>& fits = c.tinyFits;
    auto t0 = std::chrono::steady_clock::now();
    auto moduleSize = [](const FitEntry& e) { return 0.5f * (std::hypot(e.au.x, e.au.y) + std::hypot(e.av.x, e.av.y)); };
    auto known = [&](P2 p, float tol) {
        for (const FitEntry& e : fits)
            if (std::hypot(e.c.x - p.x, e.c.y - p.y) < tol) return true;
        return false;
    };
    auto decoded = [&](P2 p) {
        for (const Result& r : results)
            if (inQuad(r.corners, p.x, p.y)) return true;
        return false;
    };
    // take a fitted frame into the list unless it is poor, implausible or already there
    auto accept = [&](FitEntry e, int count) {
        const float lu = std::hypot(e.au.x, e.au.y), lv = std::hypot(e.av.x, e.av.y), ms = 0.5f * (lu + lv);
        if (e.score < 0.6f || ms < 0.7f || ms >= 2.0f) return false;
        const float cosang = std::fabs(e.au.x * e.av.x + e.au.y * e.av.y) / (lu * lv);
        if (std::min(lu, lv) < 0.6f * std::max(lu, lv) || cosang > 0.5f) return false;
        if (known(e.c, 1.5f * ms) || decoded(e.c)) return false;
        e.finder = (int)fs.size();
        e.bin = 0;
        // Finder.ms is the run length along the image axes (see tryTriple)
        const float dir = std::max(std::fabs(e.au.x), std::fabs(e.au.y)) / lu;
        fs.push_back(Finder{e.c.x, e.c.y, ms / dir, count});
        fits.push_back(e);
        return true;
    };

    // 1. new pool entries, the best supported first
    std::vector<int> order;
    for (size_t i = c.tinySeen; i < c.tinyPool.size(); i++) order.push_back((int)i);
    c.tinySeen = c.tinyPool.size();
    std::sort(order.begin(), order.end(), [&](int a, int b) { return c.tinyPool[a].count > c.tinyPool[b].count; });
    int nfit = 0;
    for (int id : order) {
        const Finder& f = c.tinyPool[id];
        if (known(P2{f.x, f.y}, 1.5f * f.ms) || decoded(P2{f.x, f.y})) continue;
        if (nfit++ >= 16) break;
        // A fit from the detected position first. If that is not convincing,
        // the position may be off by more than the fit can make up for (a
        // single scan line, or a blob peak, which leans towards the quiet
        // zone) or the orientation may be the problem: look at the template
        // response on a small grid of positions, orientations and sizes and
        // fit again from the best of them.
        auto fitFrom = [&](P2 pos, float ang, float ms) {
            const float dx = std::cos(ang), dy = std::sin(ang);
            FitEntry t;
            t.finder = 0; t.bin = 0;
            t.c = pos;
            t.au = P2{dx * ms, dy * ms};
            t.av = P2{-t.au.y, t.au.x};
            t.score = fitFinder(im, t.c, t.au, t.av);
            return t;
        };
        FitEntry best = fitFrom(P2{f.x, f.y}, 0.0f, f.ms);
        if (best.score < 0.8f) {
            float gs = 0.45f, ga = 0, gm = 0;
            P2 gp{0, 0};
            for (int k = 0; k < 2; k++) {
                const float ms = k == 0 ? 1.0f : 1.35f;
                const float* tv = softFinder(ms);
                for (int o = 0; o < 3; o++) {
                    const float ang = o * 0.5235988f, dx = std::cos(ang) * ms, dy = std::sin(ang) * ms;
                    for (int j = -2; j <= 2; j++)
                        for (int i = -2; i <= 2; i++) {
                            const P2 pos{f.x + i, f.y + j};
                            if (pos.x < 6 || pos.y < 6 || pos.x >= im.w - 6 || pos.y >= im.h - 6) continue;
                            const float sc = softFinderScore(im, pos, P2{dx, dy}, P2{-dy, dx}, tv);
                            if (sc > gs) { gs = sc; gp = pos; ga = ang; gm = ms; }
                        }
                }
            }
            if (gm > 0) {
                const FitEntry t = fitFrom(gp, ga, gm);
                if (t.score > best.score) best = t;
            }
        }
        accept(best, f.count);
    }
    TRACE("tiny: %zu pooled candidates, %zu fitted finders (%.2f ms)\n", c.tinyPool.size(), fs.size(),
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (c.trace)
        for (const FitEntry& e : fits) TRACE("   tiny finder (%.1f,%.1f) ms %.2f fit %.2f\n", e.c.x, e.c.y, moduleSize(e), e.score);

    // The pass has a work budget of its own, so that the passes after it find
    // theirs untouched: half the usual budget per round of triples (a round
    // of poor triples must not starve the one after the seeded search), and
    // the usual budget in total.
    const int savedBudget = c.heavyBudget;
    if (c.tinyBudget < 0) c.tinyBudget = c.heavyBudgetInit;
    bool stop = false;
    // 3. triples that contain a finder which was not there the last time
    auto triples = [&]() {
        if (fs.size() < 3 || fs.size() == c.tinyTried) return;
        std::vector<float> qual(fs.size());
        std::vector<char> used(fs.size(), 0);
        for (size_t i = 0; i < fs.size(); i++) {
            qual[i] = std::min(1.0f, fits[i].score);
            used[i] = decoded(fits[i].c);
        }
        std::vector<Triple> tr;
        buildTriples(fs, qual, used, false, 60, tr);
        const int grant = std::min(c.tinyBudget, std::max(2, c.heavyBudgetInit / 2));
        c.heavyBudget = grant;
        int tries = 0;
        for (const Triple& t : tr) {
            if (used[t.a] || used[t.b] || used[t.c]) continue;
            if ((size_t)std::max(t.a, std::max(t.b, t.c)) < c.tinyTried) continue;  // tried before
            if (tries++ >= 16) break;
            Result r;
            if (!tryTriple(c, fs, fits, t.a, t.b, t.c, false, r)) continue;
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            for (size_t i = 0; i < fs.size(); i++)
                if (inQuad(r.corners, fs[i].x, fs[i].y)) used[i] = 1;
            used[t.a] = used[t.b] = used[t.c] = 1;
            if (!dup) results.push_back(std::move(r));
            if (!c.opt.multi) { stop = true; break; }
            c.heavyBudget = grant;  // every further symbol gets a fresh budget
            c.tinyBudget = c.heavyBudgetInit;
        }
        c.tinyBudget -= grant - std::max(0, c.heavyBudget);
        c.tinyTried = fs.size();
    };
    triples();

    // 2. seeded search: the strongest finders look for their partners. The
    // frame of a seed gives the module size well but the orientation only to
    // some ten degrees (a blurred 7-pixel square is nearly round), so the
    // whole ring of possible partner positions is searched.
    int seeds = 0;
    while (!stop && c.tinySearched < fs.size() && c.tinySeeds < 6) {
        const FitEntry s = fits[c.tinySearched++];
        if (s.score < 0.7f || decoded(s.c)) continue;
        c.tinySeeds++;
        seeds++;
        const float ms = moduleSize(s);
        const float* tv = softFinder(ms);
        // grey levels of the seed, for a cheap test before the template is evaluated
        float lo = 255, hi = 0;
        for (int dy = -4; dy <= 4; dy++)
            for (int dx = -4; dx <= 4; dx++) {
                float v = bil(im, s.c.x + dx * s.au.x + dy * s.av.x, s.c.y + dx * s.au.y + dy * s.av.y);
                lo = std::min(lo, v); hi = std::max(hi, v);
            }
        const float dark = lo + 0.5f * (hi - lo), ring = 0.18f * (hi - lo);
        struct Peak { float sc; P2 p; };
        enum { NPK = 6 };
        Peak pk[NPK];
        for (int k = 0; k < NPK; k++) pk[k] = Peak{0, P2{0, 0}};
        // finder centres of versions 1 to 11 are 14 to 54 modules apart
        const float rmin = 12.0f, rmax = 57.0f, margin = 4 * ms;
        for (float j = -rmax; j <= rmax; j += 0.5f)
            for (float i = -rmax; i <= rmax; i += 0.5f) {
                const float r2 = i * i + j * j;
                if (r2 < rmin * rmin || r2 > rmax * rmax) continue;
                const P2 p{s.c.x + i * s.au.x + j * s.av.x, s.c.y + i * s.au.y + j * s.av.y};
                if (p.x < margin || p.y < margin || p.x >= im.w - margin || p.y >= im.h - margin) continue;
                // dark core, lighter ring two modules out
                const float cv = bil(im, p.x, p.y);
                if (cv > dark) continue;
                const float rv = 0.25f * (bil(im, p.x + 2 * s.au.x, p.y + 2 * s.au.y) + bil(im, p.x - 2 * s.au.x, p.y - 2 * s.au.y) +
                                          bil(im, p.x + 2 * s.av.x, p.y + 2 * s.av.y) + bil(im, p.x - 2 * s.av.x, p.y - 2 * s.av.y));
                if (rv < cv + ring) continue;
                const float sc = softFinderScore(im, p, s.au, s.av, tv);
                if (sc < 0.45f) continue;
                // keep the best responses that are at least three modules apart
                int near = -1, weakest = 0;
                for (int k = 0; k < NPK; k++) {
                    if (pk[k].sc > 0 && std::hypot(pk[k].p.x - p.x, pk[k].p.y - p.y) < 3 * ms) near = k;
                    if (pk[k].sc < pk[weakest].sc) weakest = k;
                }
                if (near >= 0) { if (sc > pk[near].sc) pk[near] = Peak{sc, p}; }
                else if (sc > pk[weakest].sc) pk[weakest] = Peak{sc, p};
            }
        const size_t before = fs.size();
        for (int k = 0; k < NPK && fs.size() < 24; k++) {
            if (pk[k].sc <= 0 || known(pk[k].p, 1.5f * ms)) continue;
            FitEntry t;
            t.finder = 0; t.bin = 0;
            t.c = pk[k].p; t.au = s.au; t.av = s.av;
            t.score = fitFinder(im, t.c, t.au, t.av, true);
            const float tm = moduleSize(t);
            if (tm > 1.35f * ms || ms > 1.35f * tm) continue;
            if (accept(t, 1))
                TRACE("   seed (%.1f,%.1f): partner (%.1f,%.1f) ms %.2f fit %.2f\n", s.c.x, s.c.y, t.c.x, t.c.y, tm, t.score);
        }
        if (fs.size() > before) triples();
    }
    TRACE("tiny: done, %zu finders, %d seeds (%.2f ms)\n", fs.size(), seeds,
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    c.heavyBudget = savedBudget;
    return stop;
}

// stage 0: the whole search. Stages 1 and 2 are the two cheap passes on the
// negative image (`im` is the negative then): 1 the plain pass, 2 the
// contrast-normalised one.
void scanCore(const Img& im, const Options& opt, std::vector<Result>& results,
              std::vector<Collected>* collect, int stage) {
    const bool pass1Only = stage != 0;
    results.clear();
    // also rejects negative sizes and rows that overlap (stride < width)
    if (!im.d || im.w < 21 || im.h < 21 || im.stride < im.w) return;
    Ctx c;
    c.im = im;
    c.opt = opt;
    c.collect = collect;
    c.heavyBudget = c.heavyBudgetInit = opt.effort >= 2 ? 14 : (opt.effort == 1 ? 6 : 2);
    c.extraLeft = 3 * c.heavyBudgetInit;
    c.blindProbes = opt.effort >= 2 ? 14 : (opt.effort == 1 ? 5 : 0);
    c.blurOnlyLeft = 6;
    c.blindSolves = opt.effort >= 2 ? 3 : 1;
    c.trace = getenv("FQR_TRACE") != nullptr;
    c.allowPairs = true;
    c.negative = pass1Only;
    if (pass1Only && opt.effort == 0) {  // negative image in fast mode: plain attempts only
        c.heavyBudget = c.heavyBudgetInit = 0;
        c.allowPairs = false;
    }
    // Blind deblurring runs when the search below is through, whichever way it ends.
    struct BlindAtExit {
        Ctx& c;
        std::vector<Result>& r;
        ~BlindAtExit() {
            // not while another exception unwinds, and nothing may leave a destructor
            if (std::uncaught_exceptions() > 0) return;
            try { runBlind(c, r); } catch (...) {}
        }
    } blindAtExit{c, results};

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
    // Is the search over? With the first symbol, unless all symbols are wanted:
    // then it goes on through the later passes while a well fitted finder
    // pattern is left that no symbol read so far accounts for.
    auto finished = [&]() {
        if (results.empty()) return false;
        if (!opt.multi) return true;
        for (const P2& f : c.loose) {
            bool in = false;
            for (const Result& r : results) in |= insideQuad(r, f.x, f.y);
            if (!in) return false;
        }
        return true;
    };

    // Low contrast and hard shadows: detection on copies that are divided by
    // their white level (which takes out shadows and uneven lighting) and then
    // brought to one local contrast. Decoding still samples `im`. Returns true
    // when the search is over.
    auto normalisedPass = [&]() -> bool {
        int kb = 0;
        while (kb + 1 < nl && pixels(kb) > 6e5) kb++;
        Buf nrm, flat, white;
        for (int k = nl - 1; k >= kb && !finished(); k--) {
            if (std::min(lv[k].w, lv[k].h) < 100) continue;
            // At full resolution a noisy image is smoothed first: the gain that
            // brings 20 grey levels up to full contrast does the same to the noise.
            const bool pre = k == 0 && noise >= 2.5f && noise < 30.0f;  // (from 30 on lv[0] is smoothed already)
            const Img& src = pre ? getSmooth() : lv[k];
            const float nk = (pre ? noise / 3 : noise) / (float)(1 << k);  // noise left at this level
            const float smin = std::max(5.0f, 6.0f * nk);
            // white level from the next coarser level where there is one
            const int sh = k + 1 < nl ? 1 : 0;
            closeGray(lv[k + sh], sh ? 4 : 8, white.d);
            white.w = lv[k + sh].w; white.h = lv[k + sh].h;
            flatField(src, white.img(), sh, c.negative, flat.d);
            flat.w = lv[k].w; flat.h = lv[k].h;
            normalizeContrast(flat.img(), 14, smin, nrm.d);
            nrm.w = lv[k].w; nrm.h = lv[k].h;
            c.detNoise = 50.0f * nk / smin;
            c.tryLimit = 24;  // the patterns of a symbol stand out here; texture is not searched at length
            const bool stop = scanAt(c, nrm.img(), 1.0f / (1 << k), 0, results);
            c.detNoise = -1;
            c.tryLimit = 0;
            if (stop) return true;
        }
        runMicro(c, results);
        return false;
    };
    if (stage == 2) {
        normalisedPass();
        return;
    }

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
    // tiny modules: the small candidates of this pass (also on the negative image)
    if (opt.effort >= 1 && (!done() || opt.multi) && runTiny(c, results)) return;
    if (stage == 1) return;
    // Light-on-dark symbols: the cheap passes on the negative image.
    std::vector<uint8_t> neg;
    auto negativePass = [&](int st) {
        if (neg.empty()) {
            neg.resize((size_t)im.w * im.h);
            for (int y = 0; y < im.h; y++) {
                const uint8_t* p = im.d + (size_t)y * im.stride;
                uint8_t* o = neg.data() + (size_t)y * im.w;
                for (int x = 0; x < im.w; x++) o[x] = (uint8_t)(255 - p[x]);
            }
        }
        std::vector<Result> inv;
        scanCore(Img{neg.data(), im.w, im.h, im.w}, opt, inv, nullptr, st);
        for (Result& r : inv) {
            r.inverted = true;
            bool dup = false;
            for (const Result& o : results) dup |= sameSymbol(o, r);
            if (!dup) results.push_back(std::move(r));
        }
    };
    if (opt.tryInvert && !done()) negativePass(1);
    if (opt.effort >= 2 && !finished()) {
        if (normalisedPass()) return;
        if (opt.tryInvert && !done()) negativePass(2);
    }
    if (finished() || opt.effort <= 0) return;

    // Pass 2: robustness strategies on a working level of moderate size.
    int b = 0;
    while (b + 1 < nl && pixels(b) > 1.6e6) b++;
    const float bs = 1.0f / (1 << b);
    Buf up, blur;
    if (noise >= 30.0f && scanAt(c, im, 1.0f, 0, results)) return;  // in case smoothing hurt
    if (finished()) return;
    if (pixels(b) <= 1.2e6) {  // tiny modules: detect on an enlarged copy
        upscale(lv[b], 2, up);
        if (scanAt(c, up.img(), 2.0f * bs, 0, results) || finished()) return;
        if (runTiny(c, results) || finished()) return;
        runMicro(c, results);
        if (finished()) return;
    }
    if (opt.effort <= 1) return;
    // low contrast / strong illumination gradients: local-mean binarization
    if (scanAt(c, lv[b], bs, 12, results) || finished()) return;
    int bb = b;  // heavy blur: blob detector (on at most ~0.7 MP)
    while (bb + 1 < nl && pixels(bb) > 7e5) bb++;
    c.heavyBudget = c.heavyBudgetInit;  // the blob pass is the one that needs the heavy stages
    if (scanAt(c, lv[bb], 1.0f / (1 << bb), -1, results) || finished()) return;
    if (!wantSmooth) {  // sensor noise below the estimate threshold
        boxBlur3(lv[b], blur);
        if (scanAt(c, blur.img(), bs, 0, results) || finished()) return;
    }
    if (pixels(b) <= 4e5) {
        upscale(lv[b], 3, up);
        if (scanAt(c, up.img(), 3.0f * bs, 0, results)) return;
    }
    if (runTiny(c, results, true)) return;  // candidates of the later passes
    runMicro(c, results);
}

void scanImpl(const Img& im, const Options& opt0, std::vector<Result>& results,
              std::vector<Collected>* collect) {
    Options opt = opt0;
    opt.effort = std::min(2, std::max(0, opt.effort));
    scanCore(im, opt, results, collect, 0);
}

// Corners are reported in the order of the symbol (TL, TR, BR, BL as printed).
// A mirrored QR symbol is decoded as its transpose, which exchanges TR and BL.
void orderCorners(Result& r) {
    if (!r.mirrored || r.micro) return;  // Micro QR builds its quad in symbol order already
    std::swap(r.corners[2], r.corners[6]);
    std::swap(r.corners[3], r.corners[7]);
}

} // namespace

std::vector<Result> scan(const uint8_t* gray, int width, int height, int stride, const Options& opt) {
    std::vector<Result> out;
    scanImpl(Img{gray, width, height, stride}, opt, out, nullptr);
    for (Result& r : out) orderCorners(r);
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
    // Image stack: the frames themselves, aligned by their translation and
    // averaged. It is what remains when no single frame is good enough even
    // to find the symbol (strong blur with noise): the average has the blur
    // of one frame and a fraction of its noise.
    int sw = 0, sh = 0, stackN = 0;
    std::vector<float> acc;      // sum of the aligned frames, in the coordinates of the first one
};

MultiFrameScanner::MultiFrameScanner(const Options& opt) : impl_(new Impl) { impl_->opt = opt; }
MultiFrameScanner::~MultiFrameScanner() = default;
void MultiFrameScanner::reset() {
    impl_->tracks.clear();
    impl_->stackN = 0;
}

namespace {
// box-reduced float copy (factor f) of a w x h image
void reduceBox(const float* src, int w, int h, int f, std::vector<float>& out, int& ow, int& oh) {
    ow = w / f; oh = h / f;
    out.assign((size_t)ow * oh, 0.0f);
    for (int y = 0; y < oh * f; y++) {
        const float* p = src + (size_t)y * w;
        float* o = out.data() + (size_t)(y / f) * ow;
        for (int x = 0; x < ow * f; x++) o[x / f] += p[x];
    }
    const float inv = 1.0f / (f * f);
    for (float& v : out) v *= inv;
}

// correlation coefficient of a and b shifted by (dx, dy): b(x + dx, y + dy) against a(x, y)
double shiftCorr(const std::vector<float>& a, const std::vector<float>& b, int w, int h, int dx, int dy, int margin) {
    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    long n = 0;
    for (int y = margin; y < h - margin; y++) {
        const float* pa = a.data() + (size_t)y * w;
        const float* pb = b.data() + (size_t)(y + dy) * w + dx;
        for (int x = margin; x < w - margin; x++) {
            const double u = pa[x], v = pb[x];
            sa += u; sb += v; saa += u * u; sbb += v * v; sab += u * v;
        }
        n += w - 2 * margin;
    }
    if (n <= 0) return -2;
    const double va = saa - sa * sa / n, vb = sbb - sb * sb / n;
    return (va > 1e-9 && vb > 1e-9) ? (sab - sa * sb / n) / std::sqrt(va * vb) : -2;
}

// Translation of frame `b` against the reference `a` (both w x h): the content
// of a at (x, y) is found in b at (x + dx, y + dy). Coarse to fine on box
// reductions, then a parabola through the correlation for the fraction of a
// pixel. False if the shift runs into the search limit (not the same scene).
bool alignShift(const std::vector<float>& a, const std::vector<float>& b, int w, int h, float& dx, float& dy) {
    int ix = 0, iy = 0;
    std::vector<float> ra, rb;
    for (int f : {4, 2, 1}) {
        if (f > 1 && std::min(w, h) / f < 48) continue;
        int rw = w, rh = h;
        const std::vector<float>* pa = &a;
        const std::vector<float>* pb = &b;
        if (f > 1) {
            reduceBox(a.data(), w, h, f, ra, rw, rh);
            reduceBox(b.data(), w, h, f, rb, rw, rh);
            pa = &ra; pb = &rb;
        }
        const int cx = ix / f, cy = iy / f, R = f == 4 ? 4 : 2, margin = std::abs(cx) + std::abs(cy) + R + 2;
        if (rw <= 2 * margin + 8 || rh <= 2 * margin + 8) return false;
        double best = -3, cc[3][3] = {{0}};
        int bx = 0, by = 0;
        auto corr = [&](int sx, int sy) {
            // only shifts that keep the window inside the image
            if (std::abs(sx) > margin - 1 || std::abs(sy) > margin - 1) return -2.0;
            return shiftCorr(*pa, *pb, rw, rh, sx, sy, margin);
        };
        for (int sy = -R; sy <= R; sy++)
            for (int sx = -R; sx <= R; sx++) {
                const double v = corr(cx + sx, cy + sy);
                if (v > best) { best = v; bx = cx + sx; by = cy + sy; }
            }
        if (std::abs(bx - cx) == R || std::abs(by - cy) == R) {
            if (f == 4) return false;  // at the limit of the coarse search: a different scene
        }
        ix = bx * f; iy = by * f;
        if (f == 1) {
            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++) cc[j + 1][i + 1] = corr(bx + i, by + j);
            auto vertex = [](double l, double c, double r) {
                const double den = l - 2 * c + r;
                return (den < -1e-12 && l > -1.5 && r > -1.5) ? std::max(-0.5, std::min(0.5, 0.5 * (l - r) / den)) : 0.0;
            };
            dx = (float)(bx + vertex(cc[1][0], cc[1][1], cc[1][2]));
            dy = (float)(by + vertex(cc[0][1], cc[1][1], cc[2][1]));
        }
    }
    return true;
}
} // namespace

// centre and mean side of a quad
static void quadPlace(const float* q, float& cx, float& cy, float& side) {
    cx = cy = side = 0;
    for (int i = 0; i < 4; i++) {
        const int j = (i + 1) & 3;
        cx += 0.25f * q[2 * i]; cy += 0.25f * q[2 * i + 1];
        side += 0.25f * std::hypot(q[2 * j] - q[2 * i], q[2 * j + 1] - q[2 * i + 1]);
    }
}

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
        float cx, cy, cs;
        quadPlace(cz.quad, cx, cy, cs);
        for (size_t i = 0; i < s.tracks.size(); i++) {
            if (s.tracks[i].version != cz.version) continue;
            // the same symbol is about where it was in its last frame (two
            // symbols of one version share their function patterns, so the
            // correlation alone cannot keep neighbours apart)
            float tx, ty, ts;
            quadPlace(s.tracks[i].quad, tx, ty, ts);
            if (std::hypot(cx - tx, cy - ty) > 0.6f * std::max(cs, ts) || cs > 1.5f * ts || ts > 1.5f * cs) continue;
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
        // (a scanner for one symbol at a time is done when the frame itself gave a result)
        if (touched[i] && t.frames >= 2 && (s.opt.multi || results.empty())) {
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

    // Image stack (frames of up to 2 megapixels).
    const Img im{gray, width, height, stride};
    if (im.d && width >= 32 && height >= 32 && stride >= width && (double)width * height <= 2.1e6) {
        std::vector<float> cur((size_t)width * height);
        for (int y = 0; y < height; y++) {
            const uint8_t* p = gray + (size_t)y * stride;
            float* o = cur.data() + (size_t)y * width;
            for (int x = 0; x < width; x++) o[x] = p[x];
        }
        float dx = 0, dy = 0;
        bool joined = false;
        if (s.stackN > 0 && s.stackN < 32 && s.sw == width && s.sh == height) {
            std::vector<float> mean(s.acc.size());
            const float inv = 1.0f / s.stackN;
            for (size_t i = 0; i < mean.size(); i++) mean[i] = s.acc[i] * inv;
            joined = alignShift(mean, cur, width, height, dx, dy);
        }
        if (joined) {
            // add the frame, moved back onto the first one
            const Img ci{gray, width, height, stride};
            for (int y = 0; y < height; y++) {
                float* o = s.acc.data() + (size_t)y * width;
                for (int x = 0; x < width; x++) o[x] += bil(ci, x + 0.5f + dx, y + 0.5f + dy);
            }
            s.stackN++;
        } else {
            s.acc.swap(cur);
            s.sw = width; s.sh = height; s.stackN = 1;
        }
        // Scan the average when the frame itself gave nothing, at frame counts
        // that each lower the noise by a useful step.
        static const int when[] = {2, 3, 4, 6, 8, 11, 16, 22, 31};
        const bool due = std::find(std::begin(when), std::end(when), s.stackN) != std::end(when);
        if (results.empty() && due && s.opt.effort >= 1) {
            std::vector<uint8_t> avg((size_t)width * height);
            const float inv = 1.0f / s.stackN;
            for (size_t i = 0; i < avg.size(); i++) avg[i] = (uint8_t)std::min(255.0f, s.acc[i] * inv + 0.5f);
            std::vector<Result> sr;
            scanImpl(Img{avg.data(), width, height, width}, s.opt, sr, nullptr);
            for (Result& r : sr) {
                r.framesUsed = s.stackN;
                for (int i = 0; i < 4; i++) {  // into the coordinates of this frame
                    r.corners[2 * i] += dx;
                    r.corners[2 * i + 1] += dy;
                }
                results.push_back(std::move(r));
            }
            if (!sr.empty()) s.stackN = 0;  // read: the next symbol starts a new stack
        }
    }
    for (Result& r : results) orderCorners(r);
    return results;
}

} // namespace fqr

// --------------------------------------------------------------------- C API
struct fqr_results { std::vector<fqr::Result> r; };
struct fqr_multiframe { fqr::MultiFrameScanner* s; };

// Nothing may propagate out of the C functions: an allocation failure is
// reported as a NULL result.
extern "C" {
fqr_results* fqr_scan(const uint8_t* gray, int width, int height, int stride, int effort, int multi) {
    try {
        fqr::Options o;
        o.effort = effort;
        o.multi = (multi & 1) != 0;
        o.tryInvert = (multi & 2) == 0;
        o.micro = (multi & 4) == 0;
        return new fqr_results{fqr::scan(gray, width, height, stride, o)};
    } catch (...) {
        return nullptr;
    }
}
int fqr_count(const fqr_results* r) { return r ? (int)r->r.size() : 0; }
const uint8_t* fqr_data(const fqr_results* r, int index, int* length) {
    if (!r || index < 0 || (size_t)index >= r->r.size()) {
        if (length) *length = 0;
        return nullptr;
    }
    const std::string& s = r->r[index].bytes;
    if (length) *length = (int)s.size();
    return (const uint8_t*)s.data();
}
void fqr_info(const fqr_results* r, int index, int info[8], float corners[8]) {
    if (!r || index < 0 || (size_t)index >= r->r.size()) return;
    const fqr::Result& x = r->r[index];
    if (info) {
        info[0] = x.version; info[1] = x.ecLevel; info[2] = x.mask;
        info[3] = x.mirrored; info[4] = x.eci; info[5] = x.framesUsed;
        info[6] = x.inverted; info[7] = x.micro;
    }
    if (corners) memcpy(corners, x.corners, sizeof(x.corners));
}
int fqr_segments(const fqr_results* r, int index, int* out, int max_segments) {
    if (!r || index < 0 || (size_t)index >= r->r.size()) return 0;
    const std::vector<fqr::Segment>& sg = r->r[index].segments;
    for (int i = 0; out && i < max_segments && i < (int)sg.size(); i++) {
        out[4 * i] = sg[i].mode; out[4 * i + 1] = sg[i].eci;
        out[4 * i + 2] = sg[i].offset; out[4 * i + 3] = sg[i].length;
    }
    return (int)sg.size();
}
int fqr_fnc1(const fqr_results* r, int index) {
    if (!r || index < 0 || (size_t)index >= r->r.size()) return 0;
    return r->r[index].fnc1;
}
void fqr_free(fqr_results* r) { delete r; }
fqr_multiframe* fqr_mf_new(int effort, int multi) {
    try {
        fqr::Options o;
        o.effort = effort;
        o.multi = (multi & 1) != 0;
        o.tryInvert = (multi & 2) == 0;
        o.micro = (multi & 4) == 0;
        std::unique_ptr<fqr::MultiFrameScanner> s(new fqr::MultiFrameScanner(o));
        fqr_multiframe* mf = new fqr_multiframe{s.get()};
        s.release();
        return mf;
    } catch (...) {
        return nullptr;
    }
}
fqr_results* fqr_mf_feed(fqr_multiframe* mf, const uint8_t* gray, int width, int height, int stride) {
    if (!mf) return nullptr;
    try {
        return new fqr_results{mf->s->feed(gray, width, height, stride)};
    } catch (...) {
        return nullptr;
    }
}
void fqr_mf_reset(fqr_multiframe* mf) {
    if (mf) mf->s->reset();
}
void fqr_mf_free(fqr_multiframe* mf) {
    if (mf) { delete mf->s; delete mf; }
}
const char* fqr_version(void) { return fqr::version(); }
}
