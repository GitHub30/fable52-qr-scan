// Internal declarations shared between the fqr translation units.
#ifndef FQR_INTERNAL_H
#define FQR_INTERNAL_H

#include <cstdint>
#include <string>
#include <vector>

#include "fqr.h"

namespace fqr {

// ---------------------------------------------------------------- codec.cpp
// Reed-Solomon over GF(256), generator roots a^0..a^(nsym-1) (QR convention).
// Corrects cw[0..n) in place. `eras` are known-unreliable positions.
// `margin` syndromes are held back as a check, so decoding only succeeds if
// 2*errors + erasures <= nsym - margin. Returns number of corrected symbols
// or -1 on failure.
int rsDecode(uint8_t* cw, int n, int nsym, const int* eras, int ne, int margin);

struct VersionInfo {
    int version = 0;
    int size = 0;                 // modules per side
    std::vector<int8_t> tmpl;     // +1 dark, -1 light, 0 unknown (size*size)
    std::vector<uint8_t> func;    // 1 = function / reserved module
    std::vector<int32_t> dataIdx; // data module indices (y*size+x) in read order
    std::vector<int> align;       // alignment pattern centre coordinates
    int rawCodewords = 0;
};
const VersionInfo& versionInfo(int version);  // 1..40: QR, 41..44: Micro QR M1..M4

int eccPerBlock(int version, int ecl);  // ecl: 0=L 1=M 2=Q 3=H
int numBlocks(int version, int ecl);

// Format info: returns up to `maxCand` candidates (5-bit format = ecBits<<3|mask)
// ordered by soft likelihood. soft: >0 dark. `mism` receives the hard bit
// mismatch count (of 30) for each candidate.
int decodeFormat(const float* soft, int size, int* fmt, int* mism, int maxCand);
inline int eclFromFormat(int fmt5) {  // format ecBits -> 0..3 (L,M,Q,H)
    static const int map[4] = {1, 0, 3, 2};
    return map[(fmt5 >> 3) & 3];
}
// Version info (v>=7): best matching version from soft matrix, -1 if poor.
int decodeVersionBits(const float* soft, int size);

struct Decoded {
    std::string bytes;
    int eci = -1;
    int fnc1 = 0;
    int corrected = 0;  // total corrected codewords
    std::vector<Segment> segs;
};
// Full decode from a soft module matrix (soft > 0 means dark, |soft| is the
// confidence). Tries the given format. Returns true on success.
bool decodeSoftMatrix(const float* soft, const VersionInfo& vi, int fmt5, Decoded& out);

// Micro QR: decode from a soft module matrix sampled for versionInfo(40 + m).
// symbol receives the symbol number (0 = M1, 1 = M2-L ... 7 = M4-Q).
bool decodeMicroSoft(const float* soft, const VersionInfo& vi, Decoded& out, int& symbol, int& mask);

// --------------------------------------------------------------- detect.cpp
struct Img {
    const uint8_t* d = nullptr;
    int w = 0, h = 0, stride = 0;
};
struct Finder {
    float x, y;   // centre (pixel-edge coordinates: pixel i covers [i, i+1))
    float ms;     // estimated module size along the scan axes
    int count;    // number of confirming scan lines
    // covariance of the dark 3x3-module core in pixels^2 (0: not measured);
    // gives the local affine shape of a strongly foreshortened pattern
    float sxx = 0, sxy = 0, syy = 0;
};
void binarize(const Img& im, std::vector<uint8_t>& bin, float noise);  // block-adaptive
void binarizeMean(const Img& im, std::vector<uint8_t>& bin, int radius); // local mean
void normalizeContrast(const Img& im, int r, float smin, std::vector<uint8_t>& out);  // local contrast
void closeGray(const Img& im, int r, std::vector<uint8_t>& out);                     // white level
void flatField(const Img& im, const Img& white, int sh, bool negative, std::vector<uint8_t>& out);
void findFinders(const uint8_t* bin, int w, int h, std::vector<Finder>& out);
void findFindersBlob(const Img& im, std::vector<Finder>& out);  // blur-tolerant

} // namespace fqr
#endif
