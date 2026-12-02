// Binarization and finder pattern detection.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "internal.h"

namespace fqr {

// Block-adaptive threshold (8x8 blocks, 5x5 block neighbourhood). Flat blocks
// inherit the threshold of their neighbours so that large uniform areas do not
// turn into noise. Output: 1 = dark, 0 = light.
void binarize(const Img& im, std::vector<uint8_t>& bin, float noise) {
    const int w = im.w, h = im.h, B = 8;
    const int bw = (w + B - 1) / B, bh = (h + B - 1) / B;
    bin.resize((size_t)w * h);
    std::vector<int> avg((size_t)bw * bh);
    std::vector<uint8_t> bmin((size_t)bw * bh), bmax((size_t)bw * bh);
    int maxRange = 0;
    {
        // column-wise accumulation over the rows of a block row (vectorises),
        // then a short reduction per block
        std::vector<uint8_t> cmn(w), cmx(w);
        std::vector<uint16_t> csum(w);
        for (int by = 0; by < bh; by++) {
            int y0 = std::min(by * B, std::max(0, h - B));
            int y1 = std::min(y0 + B, h);
            uint8_t* mn = cmn.data();
            uint8_t* mx = cmx.data();
            uint16_t* sm = csum.data();
            const uint8_t* p0 = im.d + (size_t)y0 * im.stride;
            for (int x = 0; x < w; x++) { mn[x] = p0[x]; mx[x] = p0[x]; sm[x] = p0[x]; }
            for (int y = y0 + 1; y < y1; y++) {
                const uint8_t* p = im.d + (size_t)y * im.stride;
                for (int x = 0; x < w; x++) {
                    uint8_t v = p[x];
                    mn[x] = v < mn[x] ? v : mn[x];
                    mx[x] = v > mx[x] ? v : mx[x];
                    sm[x] = (uint16_t)(sm[x] + v);
                }
            }
            for (int bx = 0; bx < bw; bx++) {
                int x0 = std::min(bx * B, std::max(0, w - B));
                int x1 = std::min(x0 + B, w);
                int lo = 255, hi = 0, sum = 0;
                for (int x = x0; x < x1; x++) {
                    lo = mn[x] < lo ? mn[x] : lo;
                    hi = mx[x] > hi ? mx[x] : hi;
                    sum += sm[x];
                }
                avg[(size_t)by * bw + bx] = sum / ((y1 - y0) * (x1 - x0));
                bmin[(size_t)by * bw + bx] = (uint8_t)lo;
                bmax[(size_t)by * bw + bx] = (uint8_t)hi;
                maxRange = std::max(maxRange, hi - lo);
            }
        }
    }
    // blocks whose dynamic range is small compared to the image contrast are
    // treated as flat (suppresses sensor-noise speckle in uniform areas)
    // The limit follows the sensor noise (a flat 8x8 block spans about five
    // sigma), so that clean low-contrast symbols are not mistaken for flat areas.
    (void)maxRange;
    const int flat = std::min(48, std::max(24, (int)(5.0f * noise + 7.0f)));
    for (int by = 0; by < bh; by++)
        for (int bx = 0; bx < bw; bx++) {
            size_t i = (size_t)by * bw + bx;
            int mn = bmin[i];
            if (bmax[i] - mn <= flat) {
                int a = mn / 2;
                if (by > 0 && bx > 0) {
                    int nb = (avg[i - bw] + 2 * avg[i - 1] + avg[i - bw - 1]) / 4;
                    if (mn < nb) a = nb;
                }
                avg[i] = a;
            }
        }
    std::vector<uint8_t> thr((size_t)bw * bh);
    for (int by = 0; by < bh; by++) {
        int cy = std::min(std::max(by, 2), std::max(bh - 3, 0));
        for (int bx = 0; bx < bw; bx++) {
            int cx = std::min(std::max(bx, 2), std::max(bw - 3, 0));
            int sum = 0, cnt = 0;
            for (int dy = -2; dy <= 2; dy++) {
                int yy = cy + dy;
                if (yy < 0 || yy >= bh) continue;
                for (int dx = -2; dx <= 2; dx++) {
                    int xx = cx + dx;
                    if (xx < 0 || xx >= bw) continue;
                    sum += avg[(size_t)yy * bw + xx];
                    cnt++;
                }
            }
            thr[(size_t)by * bw + bx] = (uint8_t)(sum / cnt);
        }
    }
    std::vector<uint8_t> trow(w);
    for (int y = 0; y < h; y++) {
        if (y % B == 0 && y / B < bh) {  // expand block thresholds to pixels
            const uint8_t* t = thr.data() + (size_t)(y / B) * bw;
            for (int x = 0; x < w; x++) trow[x] = t[x / B];
        }
        const uint8_t* p = im.d + (size_t)y * im.stride;
        uint8_t* o = bin.data() + (size_t)y * w;
        const uint8_t* tr = trow.data();
        for (int x = 0; x < w; x++) o[x] = p[x] <= tr[x];
    }
}

// Local contrast normalisation: out = 128 + 50 (p - mean) / max(sd, smin) with
// mean and standard deviation over a window of about (2r+1)^2 pixels. Brings
// symbols of low contrast to one common contrast so that the block binarizer
// can find their finder patterns. smin keeps flat, noisy areas from being
// amplified. The statistics are taken per 4x4 block and interpolated.
void normalizeContrast(const Img& im, int r, float smin, std::vector<uint8_t>& out) {
    const int w = im.w, h = im.h, B = 4;
    const int bw = (w + B - 1) / B, bh = (h + B - 1) / B, R = std::max(1, r / B), iw = bw + 1;
    out.resize((size_t)w * h);
    // integrals of the block sums of p and p^2
    std::vector<uint64_t> i1((size_t)iw * (bh + 1), 0), i2((size_t)iw * (bh + 1), 0);
    std::vector<uint32_t> r1(bw), r2(bw);
    for (int by = 0; by < bh; by++) {
        std::fill(r1.begin(), r1.end(), 0u);
        std::fill(r2.begin(), r2.end(), 0u);
        for (int y = by * B; y < std::min(h, by * B + B); y++) {
            const uint8_t* p = im.d + (size_t)y * im.stride;
            for (int x = 0; x < w; x++) {
                r1[x >> 2] += p[x];
                r2[x >> 2] += (uint32_t)p[x] * p[x];
            }
        }
        uint64_t* c1 = i1.data() + (size_t)(by + 1) * iw;
        uint64_t* c2 = i2.data() + (size_t)(by + 1) * iw;
        uint64_t a1 = 0, a2 = 0;
        for (int bx = 0; bx < bw; bx++) {
            a1 += r1[bx];
            a2 += r2[bx];
            c1[bx + 1] = c1[bx + 1 - iw] + a1;
            c2[bx + 1] = c2[bx + 1 - iw] + a2;
        }
    }
    // mean and gain per block
    std::vector<float> M((size_t)bw * bh), G((size_t)bw * bh);
    const float smin2 = smin * smin;
    for (int by = 0; by < bh; by++) {
        const int y0 = std::max(0, by - R), y1 = std::min(bh, by + R + 1);
        const int py = std::min(h, y1 * B) - y0 * B;
        for (int bx = 0; bx < bw; bx++) {
            const int x0 = std::max(0, bx - R), x1 = std::min(bw, bx + R + 1);
            const float inv = 1.0f / (float)(py * (std::min(w, x1 * B) - x0 * B));
            const size_t a = (size_t)y0 * iw, b = (size_t)y1 * iw;
            const float mean = (float)(i1[b + x1] - i1[b + x0] - i1[a + x1] + i1[a + x0]) * inv;
            const float var = (float)(i2[b + x1] - i2[b + x0] - i2[a + x1] + i2[a + x0]) * inv - mean * mean;
            M[(size_t)by * bw + bx] = mean;
            G[(size_t)by * bw + bx] = 50.0f / std::sqrt(var > smin2 ? var : smin2);
        }
    }
    // per pixel, with the block values interpolated between the block centres
    std::vector<float> mb(bw), gb(bw), mx(w), gx(w);
    for (int y = 0; y < h; y++) {
        const float fy = ((float)y - 1.5f) / B;
        int b0 = (int)std::floor(fy);
        float ty = fy - (float)b0;
        if (b0 < 0) { b0 = 0; ty = 0; }
        if (b0 >= bh - 1) { b0 = bh - 1; ty = 0; }
        const float* m0 = &M[(size_t)b0 * bw];
        const float* g0 = &G[(size_t)b0 * bw];
        const float* m1 = ty > 0 ? m0 + bw : m0;
        const float* g1 = ty > 0 ? g0 + bw : g0;
        for (int bx = 0; bx < bw; bx++) {
            mb[bx] = m0[bx] + ty * (m1[bx] - m0[bx]);
            gb[bx] = g0[bx] + ty * (g1[bx] - g0[bx]);
        }
        for (int x = 0; x < std::min(w, 2); x++) { mx[x] = mb[0]; gx[x] = gb[0]; }
        for (int bx = 0; bx < bw; bx++) {
            const int nx = std::min(bx + 1, bw - 1);
            const float dm = mb[nx] - mb[bx], dg = gb[nx] - gb[bx];
            const int xe = std::min(w, bx * B + 2 + B);
            for (int x = bx * B + 2, j = 0; x < xe; x++, j++) {
                const float t = ((float)j + 0.5f) / B;
                mx[x] = mb[bx] + t * dm;
                gx[x] = gb[bx] + t * dg;
            }
        }
        const uint8_t* p = im.d + (size_t)y * im.stride;
        uint8_t* o = out.data() + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            const float v = 128.0f + gx[x] * ((float)p[x] - mx[x]);
            o[x] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
    }
}

namespace {
// Running maximum (or minimum) over a (2r+1)^2 square, van Herk / Gil-Werman:
// three comparisons per pixel and direction whatever the radius.
void morph(const uint8_t* in, int w, int h, int stride, int r, bool isMax, std::vector<uint8_t>& out) {
    const int k = 2 * r + 1;
    const uint8_t pad = isMax ? 0 : 255;
    auto join = [isMax](const uint8_t* a, const uint8_t* b, uint8_t* o, int n) {
        if (isMax)
            for (int i = 0; i < n; i++) o[i] = a[i] > b[i] ? a[i] : b[i];
        else
            for (int i = 0; i < n; i++) o[i] = a[i] < b[i] ? a[i] : b[i];
    };
    std::vector<uint8_t> tmp((size_t)w * h);
    {
        const int n = w + 2 * r;
        std::vector<uint8_t> p(n), g(n), q(n);
        for (int y = 0; y < h; y++) {
            memset(p.data(), pad, r);
            memcpy(p.data() + r, in + (size_t)y * stride, w);
            memset(p.data() + r + w, pad, r);
            for (int b = 0; b < n; b += k) {
                const int e = std::min(n, b + k);
                g[b] = p[b];
                q[e - 1] = p[e - 1];
                if (isMax) {
                    for (int i = b + 1; i < e; i++) g[i] = std::max(g[i - 1], p[i]);
                    for (int i = e - 2; i >= b; i--) q[i] = std::max(q[i + 1], p[i]);
                } else {
                    for (int i = b + 1; i < e; i++) g[i] = std::min(g[i - 1], p[i]);
                    for (int i = e - 2; i >= b; i--) q[i] = std::min(q[i + 1], p[i]);
                }
            }
            join(q.data(), g.data() + 2 * r, tmp.data() + (size_t)y * w, w);
        }
    }
    const int n = h + 2 * r;
    std::vector<uint8_t> G((size_t)n * w), Q((size_t)n * w), padRow(w, pad);
    auto row = [&](int i) { return (i < r || i >= r + h) ? padRow.data() : tmp.data() + (size_t)(i - r) * w; };
    for (int b = 0; b < n; b += k) {
        const int e = std::min(n, b + k);
        memcpy(&G[(size_t)b * w], row(b), w);
        for (int i = b + 1; i < e; i++) join(&G[(size_t)(i - 1) * w], row(i), &G[(size_t)i * w], w);
        memcpy(&Q[(size_t)(e - 1) * w], row(e - 1), w);
        for (int i = e - 2; i >= b; i--) join(&Q[(size_t)(i + 1) * w], row(i), &Q[(size_t)i * w], w);
    }
    out.resize((size_t)w * h);
    for (int y = 0; y < h; y++) join(&Q[(size_t)y * w], &G[(size_t)(y + 2 * r) * w], out.data() + (size_t)y * w, w);
}
} // namespace

// Grey-level closing with a (2r+1)^2 square: the white level of the image
// wherever dark structures are narrower than the square. Unlike a local
// maximum or mean it keeps the step of a hard shadow edge in place.
void closeGray(const Img& im, int r, std::vector<uint8_t>& out) {
    std::vector<uint8_t> d;
    morph(im.d, im.w, im.h, im.stride, r, true, d);
    morph(d.data(), im.w, im.h, im.w, r, false, out);
}

// Flat-field correction: im divided by its white level `white`, which is given
// at 1 / (1 << sh) of the size. Takes out shadows and uneven lighting, which
// are multiplicative. negative: im is the negative of the camera image; there
// the lighting scales 255 - im, and `white` is the closing of the negative.
void flatField(const Img& im, const Img& white, int sh, bool negative, std::vector<uint8_t>& out) {
    out.resize((size_t)im.w * im.h);
    float lut[256];
    for (int i = 0; i < 256; i++) {
        const int ref = negative ? 255 - i : i;  // light level in camera terms
        lut[i] = (negative ? 300.0f : 220.0f) / (float)std::max(ref, 40);  // no gain beyond 5.5
    }
    for (int y = 0; y < im.h; y++) {
        const uint8_t* p = im.d + (size_t)y * im.stride;
        const uint8_t* wl = white.d + (size_t)std::min(y >> sh, white.h - 1) * white.stride;
        uint8_t* o = out.data() + (size_t)y * im.w;
        const int wmax = white.w - 1;
        if (negative) {
            for (int x = 0; x < im.w; x++) {
                const float v = 530.0f - (float)(255 - p[x]) * lut[wl[std::min(x >> sh, wmax)]];
                o[x] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
        } else {
            for (int x = 0; x < im.w; x++) {
                const float v = (float)p[x] * lut[wl[std::min(x >> sh, wmax)]];
                o[x] = (uint8_t)(v > 255 ? 255 : v);
            }
        }
    }
}

// Local-mean threshold over a (2r+1)^2 window (integral image). Slower but
// follows illumination gradients more closely; used as a fallback.
void binarizeMean(const Img& im, std::vector<uint8_t>& bin, int r) {
    const int w = im.w, h = im.h;
    bin.resize((size_t)w * h);
    std::vector<uint32_t> integ((size_t)(w + 1) * (h + 1), 0);
    for (int y = 0; y < h; y++) {
        const uint8_t* p = im.d + (size_t)y * im.stride;
        uint32_t* cur = integ.data() + (size_t)(y + 1) * (w + 1);
        const uint32_t* prev = cur - (w + 1);
        uint32_t row = 0;
        for (int x = 0; x < w; x++) {
            row += p[x];
            cur[x + 1] = prev[x + 1] + row;
        }
    }
    for (int y = 0; y < h; y++) {
        int y0 = std::max(0, y - r), y1 = std::min(h, y + r + 1);
        const uint32_t* a = integ.data() + (size_t)y0 * (w + 1);
        const uint32_t* b = integ.data() + (size_t)y1 * (w + 1);
        const uint8_t* p = im.d + (size_t)y * im.stride;
        uint8_t* o = bin.data() + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int x0 = std::max(0, x - r), x1 = std::min(w, x + r + 1);
            uint32_t sum = b[x1] - b[x0] - a[x1] + a[x0];
            uint32_t area = (uint32_t)((y1 - y0) * (x1 - x0));
            // dark if clearly below the local mean
            o[x] = (uint32_t)(p[x] + 4) * area <= sum;
        }
    }
}

namespace {

// Ratio test for five runs dark-light-dark-light-dark = 1:1:3:1:1. Uses sums
// of adjacent runs (edge-to-similar-edge distances), which are invariant to
// the dark/light bias introduced by blur and thresholding.
inline bool finderRatio(int b1, int w1, int c, int w2, int b2, float& ms) {
    int p1 = b1 + w1, p2 = w1 + c, p3 = c + w2, p4 = w2 + b2;
    float m = (p1 + p2 + p3 + p4) * (1.0f / 12.0f);
    if (m < 0.6f) return false;
    float t = 0.80f * m + 0.5f;
    if (std::fabs(p1 - 2 * m) > t || std::fabs(p4 - 2 * m) > t) return false;
    float t2 = 1.0f * m + 0.5f;
    if (std::fabs(p2 - 4 * m) > t2 || std::fabs(p3 - 4 * m) > t2) return false;
    if (c < b1 || c < b2 || c < w1 || c < w2) return false;
    if (c > 4.6f * m + 1 || c < 1.6f * m - 1) return false;
    ms = m;
    return true;
}

struct Scan {
    const uint8_t* bin;
    int w, h;
    inline int at(int x, int y) const { return bin[(size_t)y * w + x]; }

    // Walk from (x,y) (dark) along direction (dx,dy) both ways and collect the
    // five runs. Returns false if the image border is hit or runs are too long.
    bool cross(int x, int y, int dx, int dy, int maxRun, float& centre, float& ms) const {
        int r[5] = {0, 0, 0, 0, 0};
        int cx = x, cy = y;
        // backward: centre, white, dark
        int n = 0;
        while (cx >= 0 && cy >= 0 && cx < w && cy < h && at(cx, cy) && n <= maxRun * 3) { n++; cx -= dx; cy -= dy; }
        int back = n;
        if (n > maxRun * 3) return false;
        n = 0;
        while (cx >= 0 && cy >= 0 && cx < w && cy < h && !at(cx, cy) && n <= maxRun) { n++; cx -= dx; cy -= dy; }
        if (n == 0 || n > maxRun) return false;
        r[1] = n;
        n = 0;
        while (cx >= 0 && cy >= 0 && cx < w && cy < h && at(cx, cy) && n <= maxRun) { n++; cx -= dx; cy -= dy; }
        if (n == 0 || n > maxRun) return false;
        r[0] = n;
        // forward
        cx = x + dx; cy = y + dy;
        n = 0;
        while (cx >= 0 && cy >= 0 && cx < w && cy < h && at(cx, cy) && n <= maxRun * 3) { n++; cx += dx; cy += dy; }
        int fwd = n;
        if (n > maxRun * 3) return false;
        r[2] = back + fwd;
        n = 0;
        while (cx >= 0 && cy >= 0 && cx < w && cy < h && !at(cx, cy) && n <= maxRun) { n++; cx += dx; cy += dy; }
        if (n == 0 || n > maxRun) return false;
        r[3] = n;
        n = 0;
        while (cx >= 0 && cy >= 0 && cx < w && cy < h && at(cx, cy) && n <= maxRun) { n++; cx += dx; cy += dy; }
        if (n == 0 || n > maxRun) return false;
        r[4] = n;
        if (!finderRatio(r[0], r[1], r[2], r[3], r[4], ms)) return false;
        // centre of the middle run, in steps relative to the start pixel centre
        centre = (fwd - back + 1) * 0.5f;
        return true;
    }
};

// Second moments of the dark blob around (x0, y0): the core of a finder
// pattern, which its light ring encloses. False if the blob leaves the search
// box (then it is not an enclosed core, or the ring is broken).
bool coreMoments(const uint8_t* bin, int w, int h, int x0, int y0, int rad, std::vector<uint8_t>& seen,
                 std::vector<int>& stack, double& area, float& sxx, float& sxy, float& syy) {
    const int bx0 = x0 - rad, by0 = y0 - rad, side = 2 * rad + 1;
    if (bx0 < 0 || by0 < 0 || x0 + rad >= w || y0 + rad >= h || !bin[(size_t)y0 * w + x0]) return false;
    seen.assign((size_t)side * side, 0);
    stack.clear();
    stack.push_back(rad * side + rad);
    seen[(size_t)rad * side + rad] = 1;
    double n = 0, mx = 0, my = 0, mxx = 0, mxy = 0, myy = 0;
    while (!stack.empty()) {
        const int id = stack.back();
        stack.pop_back();
        const int lx = id % side, ly = id / side;
        if (lx == 0 || ly == 0 || lx == side - 1 || ly == side - 1) return false;
        const double dx = lx - rad, dy = ly - rad;
        n += 1; mx += dx; my += dy; mxx += dx * dx; mxy += dx * dy; myy += dy * dy;
        static const int ox[4] = {1, -1, 0, 0}, oy[4] = {0, 0, 1, -1};
        for (int k = 0; k < 4; k++) {
            const int nx = lx + ox[k], ny = ly + oy[k];
            const size_t ni = (size_t)ny * side + nx;
            if (seen[ni] || !bin[(size_t)(by0 + ny) * w + bx0 + nx]) continue;
            seen[ni] = 1;
            stack.push_back((int)ni);
        }
    }
    mx /= n; my /= n;
    area = n;
    sxx = (float)(mxx / n - mx * mx + 1.0 / 12);
    sxy = (float)(mxy / n - mx * my);
    syy = (float)(myy / n - my * my + 1.0 / 12);
    return true;
}

} // namespace

void findFinders(const uint8_t* bin, int w, int h, std::vector<Finder>& out) {
    out.clear();
    if (w < 12 || h < 12) return;
    Scan sc{bin, w, h};
    std::vector<int> edges;
    edges.reserve(w + 2);
    struct Acc { double x, y, ms; int n; float rx, ry; int hits; float sxx, sxy, syy; };
    std::vector<Acc> acc;
    std::vector<uint8_t> seen;
    std::vector<int> stack;
    // coarse spatial index over the candidates (textured images can produce thousands)
    const int CS = 32, gw = w / CS + 1, gh = h / CS + 1;
    std::vector<std::vector<int>> grid((size_t)gw * gh);
    const size_t maxAcc = 4000;
    // visit candidates near (x, y); f returns true to stop
    auto nearby = [&](float x, float y, float radius, auto&& f) {
        int x0 = std::max(0, (int)((x - radius) / CS)), x1 = std::min(gw - 1, (int)((x + radius) / CS));
        int y0 = std::max(0, (int)((y - radius) / CS)), y1 = std::min(gh - 1, (int)((y + radius) / CS));
        for (int gy = y0; gy <= y1; gy++)
            for (int gx = x0; gx <= x1; gx++)
                for (int id : grid[(size_t)gy * gw + gx])
                    if (f(acc[id])) return true;
        return false;
    };

    for (int y = 0; y < h; y++) {
        const uint8_t* row = bin + (size_t)y * w;
        // collect run boundaries using 8-byte words
        edges.clear();
        edges.push_back(0);
        int x = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && (defined(__GNUC__) || defined(__clang__))
        // eight pixels at a time (byte k of the word is pixel x + k on little-endian targets)
        for (; x + 9 <= w; x += 8) {
            uint64_t a, b;
            memcpy(&a, row + x, 8);
            memcpy(&b, row + x + 1, 8);
            uint64_t d = a ^ b;
            while (d) {
                int k = __builtin_ctzll(d) >> 3;
                edges.push_back(x + k + 1);
                d &= d - 1;
            }
        }
#endif
        for (; x + 1 < w; x++)
            if (row[x] != row[x + 1]) edges.push_back(x + 1);
        edges.push_back(w);
        int nr = (int)edges.size() - 1;
        if (nr < 5) continue;
        for (int j = row[0] ? 0 : 1; j + 5 <= nr; j += 2) {
            const int* e = edges.data() + j;
            float ms;
            if (!finderRatio(e[1] - e[0], e[2] - e[1], e[3] - e[2], e[4] - e[3], e[5] - e[4], ms))
                continue;
            float cx = (e[2] + e[3]) * 0.5f;
            const float fy = y + 0.5f;
            // already known? (cheap rejection of repeated hits)
            if (nearby(cx, fy, ms * 1.5f + 2, [&](Acc& a) {
                    if (std::fabs(cx - (float)(a.x / a.n)) <= a.rx && std::fabs(fy - (float)(a.y / a.n)) <= a.ry) {
                        a.hits++;
                        return true;
                    }
                    return false;
                }))
                continue;
            int ix = std::min(w - 1, (int)cx);
            // the pattern may be foreshortened up to about 1:3
            const float AN = 3.3f;
            int maxRun = (int)(ms * (AN + 0.3f)) + 3;
            float cv, mv;
            if (!sc.cross(ix, y, 0, 1, maxRun, cv, mv)) continue;
            if (mv > ms * AN || ms > mv * AN) continue;
            float cy = y + 0.5f + cv;
            int iy = std::min(h - 1, std::max(0, (int)cy));
            float ch, mh;
            if (!sc.cross(ix, iy, 1, 0, maxRun, ch, mh)) continue;
            cx = ix + 0.5f + ch;
            float m = (mh + mv) * 0.5f;
            if (nearby(cx, cy, m * 2.0f + 2, [&](Acc& a) {
                    float lim = std::max((float)(a.ms / a.n), m) * 2.0f;
                    if (std::fabs(cx - (float)(a.x / a.n)) <= lim && std::fabs(cy - (float)(a.y / a.n)) <= lim) {
                        a.x += cx; a.y += cy; a.ms += m; a.n++; a.hits++;
                        return true;
                    }
                    return false;
                }))
                continue;
            if (acc.size() >= maxAcc) continue;
            acc.push_back({cx, cy, m, 1, m * 1.2f, m * 1.2f, 1, 0, 0, 0});
            if (mh > 1.4f * mv || mv > 1.4f * mh) {  // clearly not square: measure the shape of the core
                double area;
                float sxx, sxy, syy;
                const int rad = (int)(3.5f * std::max(mh, mv)) + 2;
                if (coreMoments(bin, w, h, std::min(w - 1, (int)cx), std::min(h - 1, std::max(0, (int)cy)), rad, seen,
                                stack, area, sxx, sxy, syy) &&
                    area > 3.0 * mh * mv && area < 20.0 * mh * mv) {
                    acc.back().sxx = sxx; acc.back().sxy = sxy; acc.back().syy = syy;
                }
            }
            int gx = std::min(gw - 1, std::max(0, (int)(cx / CS))), gy = std::min(gh - 1, std::max(0, (int)(cy / CS)));
            grid[(size_t)gy * gw + gx].push_back((int)acc.size() - 1);
        }
    }
    out.reserve(acc.size());
    for (const Acc& a : acc)
        out.push_back({(float)(a.x / a.n), (float)(a.y / a.n), (float)(a.ms / a.n), a.hits, a.sxx, a.sxy, a.syy});
}

// Blob based finder detector for heavily blurred images, where the 1:1:3:1:1
// run pattern no longer survives binarization. A finder still shows up as a
// dark 3x3-module core inside a lighter 9x9-module neighbourhood; the
// centre/surround contrast is evaluated with box filters at several module
// sizes and the strongest local maxima are returned.
void findFindersBlob(const Img& im, std::vector<Finder>& out) {
    out.clear();
    const int w = im.w, h = im.h;
    if (w < 24 || h < 24) return;
    std::vector<uint32_t> integ((size_t)(w + 1) * (h + 1), 0);
    uint32_t hist[256] = {0};
    for (int y = 0; y < h; y++) {
        const uint8_t* p = im.d + (size_t)y * im.stride;
        uint32_t* cur = integ.data() + (size_t)(y + 1) * (w + 1);
        const uint32_t* prev = cur - (w + 1);
        uint32_t row = 0;
        for (int x = 0; x < w; x++) {
            row += p[x];
            cur[x + 1] = prev[x + 1] + row;
            hist[p[x]]++;
        }
    }
    // robust global contrast
    uint32_t total = (uint32_t)w * h, accu = 0;
    int p5 = 0, p95 = 255;
    for (int i = 0; i < 256; i++) {
        accu += hist[i];
        if (accu < total / 20) p5 = i;
        if (accu < total - total / 20) p95 = i;
    }
    const float contrast = std::max(16.0f, (float)(p95 - p5));
    const float darkLimit = p5 + 0.45f * contrast;
    auto boxSum = [&](int x0, int y0, int x1, int y1, int& area) {
        x0 = std::max(0, x0); y0 = std::max(0, y0);
        x1 = std::min(w, x1); y1 = std::min(h, y1);
        area = (x1 - x0) * (y1 - y0);
        const uint32_t* a = integ.data() + (size_t)y0 * (w + 1);
        const uint32_t* b = integ.data() + (size_t)y1 * (w + 1);
        return (float)(b[x1] - b[x0] - a[x1] + a[x0]);
    };
    struct Peak { float x, y, s, r; };
    std::vector<Peak> peaks;
    std::vector<float> R;
    for (float s = 1.4f; s * 9 < std::min(w, h) && s <= 12.0f; s *= 1.3f) {
        const int step = std::max(1, (int)std::lround(s / 1.3f));
        const int gw = w / step, gh = h / step;
        const int rc = std::max(1, (int)std::lround(1.5f * s)), ro = (int)std::lround(4.5f * s);
        R.assign((size_t)gw * gh, -1e9f);
        for (int gy = 0; gy < gh; gy++)
            for (int gx = 0; gx < gw; gx++) {
                int x = gx * step + step / 2, y = gy * step + step / 2;
                int ac, ao;
                float cs = boxSum(x - rc, y - rc, x + rc + 1, y + rc + 1, ac);
                if (cs > darkLimit * ac) continue;  // the core of a finder is dark
                float os = boxSum(x - ro, y - ro, x + ro + 1, y + ro + 1, ao);
                if (ao - ac < ac * 4) continue;  // mostly outside the image
                R[(size_t)gy * gw + gx] = (os - cs) / (ao - ac) - cs / ac;
            }
        const int nr = std::max(1, (int)std::ceil(3.0f * s / step));
        const float thr = 0.25f * contrast;
        for (int gy = 0; gy < gh; gy++)
            for (int gx = 0; gx < gw; gx++) {
                float r = R[(size_t)gy * gw + gx];
                if (r < thr) continue;
                bool isMax = true;
                for (int j = std::max(0, gy - nr); j <= std::min(gh - 1, gy + nr) && isMax; j++)
                    for (int i = std::max(0, gx - nr); i <= std::min(gw - 1, gx + nr); i++)
                        if (R[(size_t)j * gw + i] > r) { isMax = false; break; }
                if (isMax) peaks.push_back({gx * step + step / 2 + 0.5f, gy * step + step / 2 + 0.5f, s, r});
            }
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.r > b.r; });
    std::vector<Peak> kept;
    for (const Peak& p : peaks) {
        bool dup = false;
        for (const Peak& k : kept)
            if (std::fabs(p.x - k.x) < 3 * std::max(p.s, k.s) && std::fabs(p.y - k.y) < 3 * std::max(p.s, k.s)) {
                dup = true;
                break;
            }
        if (!dup) kept.push_back(p);
        if (kept.size() >= 20) break;
    }
    // The strongest blobs of a cluttered frame may all be clutter (solid dots
    // respond more strongly than a blurred finder pattern). Every part of the
    // image keeps its own best ones as well.
    {
        const int T = 4;
        int perTile[T * T] = {0};
        for (const Peak& k : kept) perTile[std::min(T - 1, (int)(k.y * T / h)) * T + std::min(T - 1, (int)(k.x * T / w))]++;
        for (const Peak& p : peaks) {
            if (kept.size() >= 32) break;
            int& n = perTile[std::min(T - 1, (int)(p.y * T / h)) * T + std::min(T - 1, (int)(p.x * T / w))];
            if (n >= 2) continue;
            bool dup = false;
            for (const Peak& k : kept)
                if (std::fabs(p.x - k.x) < 3 * std::max(p.s, k.s) && std::fabs(p.y - k.y) < 3 * std::max(p.s, k.s)) {
                    dup = true;
                    break;
                }
            if (dup) continue;
            kept.push_back(p);
            n++;
        }
    }
    for (const Peak& p : kept) out.push_back({p.x, p.y, p.s, (int)std::ceil(3 * p.s)});
}

} // namespace fqr
