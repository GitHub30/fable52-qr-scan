// QR symbol structure, Reed-Solomon (errors + erasures) and bit stream decoding.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "internal.h"

namespace fqr {

// ------------------------------------------------------------------ GF(256)
namespace {
struct GF {
    uint8_t exp[512];
    uint8_t log[256];
    GF() {
        int x = 1;
        for (int i = 0; i < 255; i++) {
            exp[i] = (uint8_t)x;
            log[x] = (uint8_t)i;
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;
        }
        for (int i = 255; i < 512; i++) exp[i] = exp[i - 255];
        log[0] = 0;
    }
};
const GF gf;
inline uint8_t gmul(uint8_t a, uint8_t b) {
    return (a && b) ? gf.exp[gf.log[a] + gf.log[b]] : 0;
}
inline uint8_t gdiv(uint8_t a, uint8_t b) {  // b != 0
    return a ? gf.exp[gf.log[a] + 255 - gf.log[b]] : 0;
}
// evaluate polynomial with ascending coefficients at x
inline uint8_t polyEval(const uint8_t* p, int len, uint8_t x) {
    uint8_t y = 0;
    for (int i = len - 1; i >= 0; i--) y = gmul(y, x) ^ p[i];
    return y;
}
bool syndromes(const uint8_t* cw, int n, int nsym, uint8_t* S) {
    bool any = false;
    for (int j = 0; j < nsym; j++) {
        uint8_t s = 0, a = gf.exp[j];
        for (int i = 0; i < n; i++) s = gmul(s, a) ^ cw[i];
        S[j] = s;
        any |= (s != 0);
    }
    return any;
}
} // namespace

int rsDecode(uint8_t* cw, int n, int nsym, const int* eras, int ne, int margin) {
    enum { MAXS = 72 };
    if (nsym > 68 || n > 255) return -1;
    uint8_t S[MAXS];
    if (!syndromes(cw, n, nsym, S)) return 0;
    if (ne > nsym - margin) return -1;

    // erasure locator  G(x) = prod (1 + X_k x)
    uint8_t gamma[MAXS] = {1};
    int glen = 1;
    for (int k = 0; k < ne; k++) {
        uint8_t X = gf.exp[(n - 1 - eras[k]) % 255];
        gamma[glen] = 0;
        for (int i = glen; i >= 1; i--) gamma[i] ^= gmul(gamma[i - 1], X);
        glen++;
    }
    // Forney syndromes: coefficients ne..nsym-1 of S(x)G(x)
    uint8_t T[MAXS];
    int NT = nsym - ne;
    for (int k = ne; k < nsym; k++) {
        uint8_t v = 0;
        for (int i = 0; i <= ne; i++) v ^= gmul(gamma[i], S[k - i]);
        T[k - ne] = v;
    }
    // Berlekamp-Massey on T
    uint8_t C[MAXS] = {1}, B[MAXS] = {1}, tmp[MAXS];
    int L = 0, m = 1;
    uint8_t b = 1;
    for (int i = 0; i < NT; i++) {
        uint8_t d = T[i];
        for (int k = 1; k <= L; k++) d ^= gmul(C[k], T[i - k]);
        if (d == 0) {
            m++;
        } else {
            uint8_t coef = gdiv(d, b);
            if (2 * L <= i) {
                memcpy(tmp, C, sizeof(tmp));
                for (int k = 0; k + m < MAXS; k++) C[k + m] ^= gmul(coef, B[k]);
                L = i + 1 - L;
                memcpy(B, tmp, sizeof(B));
                b = d;
                m = 1;
            } else {
                for (int k = 0; k + m < MAXS; k++) C[k + m] ^= gmul(coef, B[k]);
                m++;
            }
        }
    }
    if (2 * L + ne > nsym - margin) return -1;

    // errata locator Psi = C * Gamma
    uint8_t psi[2 * MAXS] = {0};
    for (int i = 0; i <= L; i++)
        for (int k = 0; k < glen; k++) psi[i + k] ^= gmul(C[i], gamma[k]);
    int deg = L + ne;
    if (deg == 0) return -1;
    if (psi[deg] == 0) return -1;

    // Chien search
    int pos[MAXS];
    int np = 0;
    for (int i = 0; i < n; i++) {
        int e = (n - 1 - i) % 255;
        uint8_t xinv = gf.exp[(255 - e) % 255];
        if (polyEval(psi, deg + 1, xinv) == 0) {
            if (np >= deg) return -1;
            pos[np++] = i;
        }
    }
    if (np != deg) return -1;

    // evaluator Omega = S * Psi mod x^nsym
    uint8_t omega[MAXS] = {0};
    for (int i = 0; i < nsym; i++) {
        uint8_t v = 0;
        for (int k = 0; k <= i && k <= deg; k++) v ^= gmul(psi[k], S[i - k]);
        omega[i] = v;
    }
    // formal derivative of Psi (only odd powers survive)
    uint8_t dpsi[2 * MAXS] = {0};
    for (int k = 1; k <= deg; k += 2) dpsi[k - 1] = psi[k];

    uint8_t fixed[255];
    memcpy(fixed, cw, n);
    for (int k = 0; k < np; k++) {
        int e = (n - 1 - pos[k]) % 255;
        uint8_t X = gf.exp[e];
        uint8_t xinv = gf.exp[(255 - e) % 255];
        uint8_t den = polyEval(dpsi, deg, xinv);
        if (den == 0) return -1;
        uint8_t num = polyEval(omega, nsym, xinv);
        fixed[pos[k]] ^= gmul(X, gdiv(num, den));
    }
    uint8_t S2[MAXS];
    if (syndromes(fixed, n, nsym, S2)) return -1;
    memcpy(cw, fixed, n);
    return deg;
}

// --------------------------------------------------------- symbol structure
namespace {
const int8_t ECC_PER_BLOCK[4][41] = {
    {-1, 7,  10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
     28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
     26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
    {-1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30,
     28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {-1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28,
     30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30}};
const int8_t NUM_BLOCKS[4][41] = {
    {-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4,  4,  4,  4,  4,  6,  6,  6,  6,  7,  8,
     8,  9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
    {-1, 1,  1,  1,  2,  2,  4,  4,  4,  5,  5,  5,  8,  9,  9,  10, 10, 11, 13, 14, 16,
     17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
    {-1, 1,  1,  2,  2,  4,  4,  6,  6,  8,  8,  8,  10, 12, 16, 12, 17, 16, 18, 21, 20,
     23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
    {-1, 1,  1,  2,  4,  4,  4,  5,  6,  8,  8,  11, 11, 16, 16, 18, 16, 19, 21, 25, 25,
     25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81}};

VersionInfo g_versions[45];  // 1..40: QR versions, 41..44: Micro QR M1..M4
std::once_flag g_once[45];

void buildMicro(int ver) {
    VersionInfo& vi = g_versions[ver];
    vi.version = ver;
    const int N = vi.size = (ver - 40) * 2 + 9;
    vi.tmpl.assign((size_t)N * N, 0);
    vi.func.assign((size_t)N * N, 0);
    auto set = [&](int x, int y, int v) {
        if (x < 0 || y < 0 || x >= N || y >= N) return;
        vi.func[(size_t)y * N + x] = 1;
        vi.tmpl[(size_t)y * N + x] = (int8_t)v;
    };
    for (int i = 8; i < N; i++) {  // timing along the top and left edges
        set(i, 0, (i & 1) ? -1 : 1);
        set(0, i, (i & 1) ? -1 : 1);
    }
    for (int dy = -4; dy <= 4; dy++)  // finder + separator
        for (int dx = -4; dx <= 4; dx++) {
            int d = std::max(std::abs(dx), std::abs(dy));
            set(3 + dx, 3 + dy, (d == 2 || d == 4) ? -1 : 1);
        }
    for (int i = 1; i <= 8; i++) {  // format information
        set(i, 8, 0);
        set(8, i, 0);
    }
    bool up = true;
    for (int right = N - 1; right >= 1; right -= 2, up = !up)
        for (int vert = 0; vert < N; vert++)
            for (int j = 0; j < 2; j++) {
                int x = right - j, y = up ? N - 1 - vert : vert;
                if (!vi.func[(size_t)y * N + x]) vi.dataIdx.push_back(y * N + x);
            }
    vi.rawCodewords = (int)vi.dataIdx.size() / 8;
}

void buildVersion(int ver) {
    if (ver > 40) {
        buildMicro(ver);
        return;
    }
    VersionInfo& vi = g_versions[ver];
    vi.version = ver;
    int N = vi.size = ver * 4 + 17;
    vi.tmpl.assign((size_t)N * N, 0);
    vi.func.assign((size_t)N * N, 0);
    auto set = [&](int x, int y, int v) {
        if (x < 0 || y < 0 || x >= N || y >= N) return;
        vi.func[(size_t)y * N + x] = 1;
        vi.tmpl[(size_t)y * N + x] = (int8_t)v;
    };
    // timing
    for (int i = 0; i < N; i++) {
        set(i, 6, (i & 1) ? -1 : 1);
        set(6, i, (i & 1) ? -1 : 1);
    }
    // finders + separators
    const int fx[3] = {3, N - 4, 3}, fy[3] = {3, 3, N - 4};
    for (int k = 0; k < 3; k++)
        for (int dy = -4; dy <= 4; dy++)
            for (int dx = -4; dx <= 4; dx++) {
                int d = std::max(std::abs(dx), std::abs(dy));
                set(fx[k] + dx, fy[k] + dy, (d == 2 || d == 4) ? -1 : 1);
            }
    // alignment
    if (ver >= 2) {
        int na = ver / 7 + 2;
        int step = (ver == 32) ? 26 : (ver * 4 + na * 2 + 1) / (na * 2 - 2) * 2;
        vi.align.assign(na, 6);
        for (int i = na - 1, p = N - 7; i >= 1; i--, p -= step) vi.align[i] = p;
        for (int i = 0; i < na; i++)
            for (int j = 0; j < na; j++) {
                if ((i == 0 && j == 0) || (i == 0 && j == na - 1) || (i == na - 1 && j == 0))
                    continue;
                for (int dy = -2; dy <= 2; dy++)
                    for (int dx = -2; dx <= 2; dx++)
                        set(vi.align[i] + dx, vi.align[j] + dy,
                            std::max(std::abs(dx), std::abs(dy)) == 1 ? -1 : 1);
            }
    }
    // format info (values unknown), dark module
    for (int i = 0; i <= 8; i++) {
        if (i != 6) {
            set(8, i, 0);
            set(i, 8, 0);
        }
        if (i < 8) {
            set(N - 1 - i, 8, 0);
            set(8, N - 1 - i, 0);
        }
    }
    set(8, N - 8, 1);
    // version info
    if (ver >= 7)
        for (int i = 0; i < 18; i++) {
            set(N - 11 + i % 3, i / 3, 0);
            set(i / 3, N - 11 + i % 3, 0);
        }
    // data module order
    for (int right = N - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < N; vert++)
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                bool upward = ((right + 1) & 2) == 0;
                int y = upward ? N - 1 - vert : vert;
                if (!vi.func[(size_t)y * N + x]) vi.dataIdx.push_back(y * N + x);
            }
    }
    vi.rawCodewords = (int)vi.dataIdx.size() / 8;
}

inline bool maskBit(int mask, int x, int y) {
    switch (mask) {
        case 0: return (x + y) % 2 == 0;
        case 1: return y % 2 == 0;
        case 2: return x % 3 == 0;
        case 3: return (x + y) % 3 == 0;
        case 4: return (x / 3 + y / 2) % 2 == 0;
        case 5: return x * y % 2 + x * y % 3 == 0;
        case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
        default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

int bchFormat(int data5) {
    int rem = data5;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return ((data5 << 10) | rem) ^ 0x5412;
}
int bchVersion(int ver) {
    int rem = ver;
    for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    return (ver << 12) | rem;
}
// module coordinates of format bit i in both copies
inline void formatPos(int i, int N, int& x1, int& y1, int& x2, int& y2) {
    if (i <= 5) { x1 = 8; y1 = i; }
    else if (i == 6) { x1 = 8; y1 = 7; }
    else if (i == 7) { x1 = 8; y1 = 8; }
    else if (i == 8) { x1 = 7; y1 = 8; }
    else { x1 = 14 - i; y1 = 8; }
    if (i <= 7) { x2 = N - 1 - i; y2 = 8; }
    else { x2 = 8; y2 = N - 15 + i; }
}

struct BitReader {
    const uint8_t* d;
    int nbits, pos = 0;
    int left() const { return nbits - pos; }
    int get(int n) {
        int v = 0;
        for (int i = 0; i < n; i++, pos++) v = (v << 1) | ((d[pos >> 3] >> (7 - (pos & 7))) & 1);
        return v;
    }
};

// In FNC1 mode '%' in alphanumeric data stands for the separator GS and "%%"
// for a literal '%'.
void appendAlnum(std::string& s, const std::string& t, bool fnc1) {
    if (!fnc1) { s += t; return; }
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] != '%') s += t[i];
        else if (i + 1 < t.size() && t[i + 1] == '%') { s += '%'; i++; }
        else s += (char)0x1D;
    }
}

// Parses the data bit stream. padBytes receives the number of whole codewords
// after the terminator if they are padding as encoders write it (see below),
// and -1 if they are not. A wrong codeword that slipped through error
// correction almost never has valid padding.
bool parseBitStream(const uint8_t* data, int len, int ver, Decoded& out, int& padBytes) {
    static const char ALNUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    BitReader br{data, len * 8};
    int vc = ver <= 9 ? 0 : (ver <= 26 ? 1 : 2);
    std::string& s = out.bytes;
    s.clear();
    out.segs.clear();
    out.fnc1 = 0;
    padBytes = 0;
    bool sawSegment = false;
    auto seg = [&](int mode, size_t start) {
        out.segs.push_back(Segment{mode, out.eci, (int)start, (int)(s.size() - start)});
        sawSegment = true;
    };
    for (;;) {
        if (br.left() < 4) break;
        int mode = br.get(4);
        if (mode == 0) break;
        const size_t start = s.size();
        switch (mode) {
            case 1: {  // numeric
                static const int cb[3] = {10, 12, 14};
                if (br.left() < cb[vc]) return false;
                int n = br.get(cb[vc]);
                while (n >= 3) {
                    if (br.left() < 10) return false;
                    int v = br.get(10);
                    if (v >= 1000) return false;
                    s += (char)('0' + v / 100);
                    s += (char)('0' + v / 10 % 10);
                    s += (char)('0' + v % 10);
                    n -= 3;
                }
                if (n == 2) {
                    if (br.left() < 7) return false;
                    int v = br.get(7);
                    if (v >= 100) return false;
                    s += (char)('0' + v / 10);
                    s += (char)('0' + v % 10);
                } else if (n == 1) {
                    if (br.left() < 4) return false;
                    int v = br.get(4);
                    if (v >= 10) return false;
                    s += (char)('0' + v);
                }
                seg(1, start);
                break;
            }
            case 2: {  // alphanumeric
                static const int cb[3] = {9, 11, 13};
                if (br.left() < cb[vc]) return false;
                int n = br.get(cb[vc]);
                std::string t;
                while (n >= 2) {
                    if (br.left() < 11) return false;
                    int v = br.get(11);
                    if (v >= 45 * 45) return false;
                    t += ALNUM[v / 45];
                    t += ALNUM[v % 45];
                    n -= 2;
                }
                if (n == 1) {
                    if (br.left() < 6) return false;
                    int v = br.get(6);
                    if (v >= 45) return false;
                    t += ALNUM[v];
                }
                appendAlnum(s, t, out.fnc1 != 0);
                seg(2, start);
                break;
            }
            case 4: {  // byte
                static const int cb[3] = {8, 16, 16};
                if (br.left() < cb[vc]) return false;
                int n = br.get(cb[vc]);
                if (br.left() < n * 8) return false;
                for (int i = 0; i < n; i++) s += (char)br.get(8);
                seg(4, start);
                break;
            }
            case 8: {  // kanji (Shift-JIS)
                static const int cb[3] = {8, 10, 12};
                if (br.left() < cb[vc]) return false;
                int n = br.get(cb[vc]);
                if (br.left() < n * 13) return false;
                for (int i = 0; i < n; i++) {
                    int v = br.get(13);
                    int c = ((v / 0xC0) << 8) | (v % 0xC0);
                    c += (c < 0x1F00) ? 0x8140 : 0xC140;
                    s += (char)(c >> 8);
                    s += (char)(c & 0xFF);
                }
                seg(8, start);
                break;
            }
            case 7: {  // ECI
                if (br.left() < 8) return false;
                int v = br.get(8);
                if ((v & 0x80) == 0) {
                    out.eci = v;
                } else if ((v & 0xC0) == 0x80) {
                    if (br.left() < 8) return false;
                    out.eci = ((v & 0x3F) << 8) | br.get(8);
                } else if ((v & 0xE0) == 0xC0) {
                    if (br.left() < 16) return false;
                    out.eci = ((v & 0x1F) << 16) | br.get(16);
                } else {
                    return false;
                }
                break;
            }
            case 3:  // structured append: sequence + parity
                if (br.left() < 16) return false;
                br.get(16);
                break;
            case 5:  // FNC1 first position (GS1)
                out.fnc1 = 1;
                break;
            case 9:  // FNC1 second position: application indicator follows
                if (br.left() < 8) return false;
                br.get(8);
                out.fnc1 = 2;
                break;
            default:
                return false;
        }
    }
    // padding after the terminator: zero bits to the byte boundary, then the
    // pad codewords. Zero bytes ahead of them are accepted as well (segno
    // writes one when the terminator ends on a byte boundary; some encoders
    // pad with zeros only).
    {
        bool ok = true;
        while (br.left() > 0 && (br.pos & 7)) ok &= br.get(1) == 0;
        int k = -1, n = 0;  // k: index of the pad codeword, -1 while still in the zero bytes
        while (br.left() >= 8) {
            const int v = br.get(8);
            n++;
            if (k < 0 && v == 0) continue;
            k++;
            ok &= v == ((k & 1) ? 0x11 : 0xEC);
        }
        padBytes = ok ? n : -1;
    }
    return sawSegment && !s.empty();
}
// Micro QR bit stream: mode indicator of m-1 bits, shorter character counts,
// a zero count terminates.
bool parseMicroStream(const uint8_t* data, int nbits, int m, Decoded& out) {
    static const char ALNUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    BitReader br{data, nbits};
    std::string& s = out.bytes;
    s.clear();
    out.segs.clear();
    out.fnc1 = 0;
    for (;;) {
        const size_t start = s.size();
        int mode = 0;
        if (m > 1) {
            if (br.left() < m - 1) break;
            mode = br.get(m - 1);
            // M2: numeric / alphanumeric; M3, M4: + byte and Kanji. M4 has a
            // 3-bit indicator of which only 0..3 are defined.
            if (mode > 3) return false;
        }
        const int cb = (mode == 0 ? 3 : mode == 1 ? 2 : mode == 2 ? 2 : 1) + (m - 1);
        if (br.left() < cb) break;
        int n = br.get(cb);
        if (n == 0) break;
        if (mode == 0) {
            while (n >= 3) {
                if (br.left() < 10) return false;
                int v = br.get(10);
                if (v >= 1000) return false;
                s += (char)('0' + v / 100); s += (char)('0' + v / 10 % 10); s += (char)('0' + v % 10);
                n -= 3;
            }
            if (n == 2) {
                if (br.left() < 7) return false;
                int v = br.get(7);
                if (v >= 100) return false;
                s += (char)('0' + v / 10); s += (char)('0' + v % 10);
            } else if (n == 1) {
                if (br.left() < 4) return false;
                int v = br.get(4);
                if (v >= 10) return false;
                s += (char)('0' + v);
            }
        } else if (mode == 1) {
            while (n >= 2) {
                if (br.left() < 11) return false;
                int v = br.get(11);
                if (v >= 45 * 45) return false;
                s += ALNUM[v / 45]; s += ALNUM[v % 45];
                n -= 2;
            }
            if (n == 1) {
                if (br.left() < 6) return false;
                int v = br.get(6);
                if (v >= 45) return false;
                s += ALNUM[v];
            }
        } else if (mode == 2) {
            if (br.left() < n * 8) return false;
            for (int i = 0; i < n; i++) s += (char)br.get(8);
        } else {
            if (br.left() < n * 13) return false;
            for (int i = 0; i < n; i++) {
                int v = br.get(13);
                int c = ((v / 0xC0) << 8) | (v % 0xC0);
                c += (c < 0x1F00) ? 0x8140 : 0xC140;
                s += (char)(c >> 8); s += (char)(c & 0xFF);
            }
        }
        out.segs.push_back(Segment{1 << mode, -1, (int)start, (int)(s.size() - start)});
    }
    return !s.empty();
}
} // namespace

bool decodeMicroSoft(const float* soft, const VersionInfo& vi, Decoded& out, int& symbolOut, int& maskOut) {
    // symbol number -> M version, EC level, data codewords, EC codewords, RS check margin
    static const struct { int m; char ecl; int data, ecc, margin; } SYM[8] = {
        {1, '-', 3, 2, 2}, {2, 'L', 5, 5, 3}, {2, 'M', 4, 6, 2}, {3, 'L', 11, 6, 2},
        {3, 'M', 9, 8, 0}, {4, 'L', 16, 8, 2}, {4, 'M', 14, 10, 0}, {4, 'Q', 10, 14, 0}};
    const int N = vi.size, m = vi.version - 40;
    // format information: 15 bits, MSB first along row 8 then up column 8
    float fs[15];
    for (int i = 0; i < 8; i++) fs[i] = soft[8 * N + 1 + i];
    for (int i = 0; i < 7; i++) fs[8 + i] = soft[(7 - i) * N + 8];
    int bestF = -1, bestMm = 99;
    float bestScore = -1e30f;
    for (int f = 0; f < 32; f++) {
        int w = bchFormat(f) ^ 0x5412 ^ 0x4445;  // bchFormat applies the QR mask; swap it for the Micro QR one
        float sc = 0;
        int mm = 0;
        for (int i = 0; i < 15; i++) {
            bool bit = (w >> (14 - i)) & 1;
            sc += bit ? fs[i] : -fs[i];
            mm += (fs[i] > 0) != bit;
        }
        if (sc > bestScore) { bestScore = sc; bestF = f; bestMm = mm; }
    }
    if (bestF < 0 || bestMm > 2) return false;
    const int sym = bestF >> 2, mask = bestF & 3;
    if (SYM[sym].m != m) return false;
    // M1 only detects errors, with two check codewords: one garbage word in
    // 65536 passes. It is therefore read from clean samples only: an exact
    // format word and no module near the black / white threshold.
    if (sym == 0 && bestMm != 0) return false;
    static const int qrMask[4] = {1, 4, 6, 7};
    const int D = SYM[sym].data, E = SYM[sym].ecc;
    const bool shortLast = (m == 1 || m == 3);
    const int dataBits = 8 * D - (shortLast ? 4 : 0);
    if ((int)vi.dataIdx.size() < dataBits + 8 * E) return false;
    uint8_t cw[32];
    int pos = 0;
    float absSum = 0, absMin = 1e9f;
    for (int k = 0; k < D + E; k++) {
        int nb = (shortLast && k == D - 1) ? 4 : 8, byte = 0;
        for (int b = 0; b < nb; b++) {
            int idx = vi.dataIdx[pos++];
            float sv = soft[idx];
            absSum += std::fabs(sv);
            absMin = std::min(absMin, std::fabs(sv));
            if (maskBit(qrMask[mask], idx % N, idx / N)) sv = -sv;
            byte = (byte << 1) | (sv > 0);
        }
        cw[k] = (uint8_t)(nb == 4 ? byte << 4 : byte);
    }
    if (sym == 0 && absMin < 0.15f * absSum / (float)pos) return false;
    int r = rsDecode(cw, D + E, E, nullptr, 0, SYM[sym].margin);
    if (r < 0) return false;
    if (shortLast && (cw[D - 1] & 0x0F)) return false;  // the padding nibble cannot be set
    out.corrected = r;
    out.eci = -1;
    symbolOut = sym;
    maskOut = mask;
    return parseMicroStream(cw, dataBits, m, out);
}

const VersionInfo& versionInfo(int version) {
    std::call_once(g_once[version], buildVersion, version);
    return g_versions[version];
}
int eccPerBlock(int version, int ecl) { return ECC_PER_BLOCK[ecl][version]; }
int numBlocks(int version, int ecl) { return NUM_BLOCKS[ecl][version]; }

int decodeFormat(const float* soft, int N, int* fmt, int* mism, int maxCand) {
    float s[30];
    for (int i = 0; i < 15; i++) {
        int x1, y1, x2, y2;
        formatPos(i, N, x1, y1, x2, y2);
        s[i] = soft[y1 * N + x1];
        s[15 + i] = soft[y2 * N + x2];
    }
    float norm = 1e-6f;
    for (float v : s) norm += std::fabs(v);
    struct C { float score; int f, mm; } c[32];
    for (int f = 0; f < 32; f++) {
        int w = bchFormat(f);
        float sc = 0;
        int mm = 0;
        for (int i = 0; i < 15; i++) {
            bool bit = (w >> i) & 1;
            sc += bit ? s[i] + s[15 + i] : -(s[i] + s[15 + i]);
            mm += ((s[i] > 0) != bit) + ((s[15 + i] > 0) != bit);
        }
        c[f] = {sc / norm, f, mm};
    }
    std::sort(c, c + 32, [](const C& a, const C& b) { return a.score > b.score; });
    int n = std::min(maxCand, 32);
    for (int i = 0; i < n; i++) {
        fmt[i] = c[i].f;
        mism[i] = c[i].mm;
    }
    return n;
}

int decodeVersionBits(const float* soft, int N) {
    int best = -1, bestMm = 99;
    float bestScore = -1e30f;
    for (int v = 7; v <= 40; v++) {
        int w = bchVersion(v);
        float sc = 0;
        int mm = 0;
        for (int i = 0; i < 18; i++) {
            bool bit = (w >> i) & 1;
            float a = soft[(i / 3) * N + (N - 11 + i % 3)];
            float b = soft[(N - 11 + i % 3) * N + (i / 3)];
            sc += bit ? a + b : -(a + b);
            mm += ((a > 0) != bit) + ((b > 0) != bit);
        }
        if (sc > bestScore) {
            bestScore = sc;
            best = v;
            bestMm = mm;
        }
    }
    return bestMm <= 9 ? best : -1;
}

bool decodeSoftMatrix(const float* soft, const VersionInfo& vi, int fmt5, Decoded& out) {
    const int N = vi.size, ver = vi.version;
    const int mask = fmt5 & 7, ecl = eclFromFormat(fmt5);
    const int raw = vi.rawCodewords;
    std::vector<uint8_t> cw(raw);
    std::vector<float> rel(raw);
    for (int k = 0; k < raw; k++) {
        int byte = 0;
        float r = 1e9f;
        for (int b = 0; b < 8; b++) {
            int idx = vi.dataIdx[(size_t)k * 8 + b];
            float s = soft[idx];
            if (maskBit(mask, idx % N, idx / N)) s = -s;
            byte = (byte << 1) | (s > 0);
            float a = std::fabs(s);
            if (a < r) r = a;
        }
        cw[k] = (uint8_t)byte;
        rel[k] = r;
    }
    const int nb = numBlocks(ver, ecl), ecc = eccPerBlock(ver, ecl);
    const int shortLen = raw / nb, numShort = nb - raw % nb;
    const int shortData = shortLen - ecc;
    if (shortData <= 0) return false;

    std::vector<uint8_t> data;
    data.reserve(raw);
    uint8_t blk[255], work[255];
    float brel[255];
    int order[255], eras[72];
    int corrected = 0;
    int minSpare = 99;  // unused check symbols of the weakest block
    for (int j = 0; j < nb; j++) {
        int dlen = shortData + (j >= numShort ? 1 : 0);
        int n = dlen + ecc;
        // de-interleave block j
        for (int i = 0; i < shortData; i++) {
            blk[i] = cw[(size_t)i * nb + j];
            brel[i] = rel[(size_t)i * nb + j];
        }
        if (j >= numShort) {
            int src = shortData * nb + (j - numShort);
            blk[shortData] = cw[src];
            brel[shortData] = rel[src];
        }
        int eccBase = shortData * nb + (nb - numShort);
        for (int i = 0; i < ecc; i++) {
            blk[dlen + i] = cw[(size_t)eccBase + (size_t)i * nb + j];
            brel[dlen + i] = rel[(size_t)eccBase + (size_t)i * nb + j];
        }
        memcpy(work, blk, n);
        int r = rsDecode(work, n, ecc, nullptr, 0, 0);
        int spare = ecc - 2 * r;
        if (r < 0) {
            spare = 3;  // the erasure attempts below always keep three
            // errors-and-erasures: declare the least reliable codewords erased
            for (int i = 0; i < n; i++) order[i] = i;
            std::sort(order, order + n, [&](int a, int b) { return brel[a] < brel[b]; });
            const int tries[4] = {ecc / 4, ecc / 2, ecc * 3 / 4, ecc - 3};
            int last = 0;
            for (int t = 0; t < 4 && r < 0; t++) {
                int ne = std::min(tries[t], n);
                if (ne <= last) continue;
                last = ne;
                for (int i = 0; i < ne; i++) eras[i] = order[i];
                memcpy(work, blk, n);
                r = rsDecode(work, n, ecc, eras, ne, 3);
            }
        }
        if (r < 0) return false;
        corrected += r;
        if (spare < minSpare) minSpare = spare;
        data.insert(data.end(), work, work + dlen);
    }
    out.corrected = corrected;
    out.eci = -1;
    int padBytes = 0;
    if (!parseBitStream(data.data(), (int)data.size(), ver, out, padBytes)) return false;
    // A block corrected right up to its capacity leaves at most one check
    // symbol to tell a wrong codeword from the right one (about one in a
    // million garbage words passes for the short blocks of versions 1-2, and
    // the scanner makes many attempts per image). Such a result must at least
    // carry valid padding.
    if (minSpare < 2 && padBytes < 0) return false;
    // ISO/IEC 18004 (table 9) reserves p check codewords of the shortest
    // blocks against misdecoding. Going beyond that is accepted only when as
    // many pad codewords vouch for the result instead.
    const int p = ver == 1 ? (ecl == 0 ? 3 : (ecl == 1 ? 2 : 1))
                           : ((ver == 2 && ecl == 0) ? 2 : ((ver == 3 && ecl == 0) ? 1 : 0));
    if (minSpare < p && padBytes < p) return false;
    return true;
}

} // namespace fqr
