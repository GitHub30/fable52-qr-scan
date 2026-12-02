// fqr - fast, robust QR Code scanner (dependency-free C++17)
//
// Reads QR Code Model 2 (versions 1-40) and Micro QR Code (M1-M4) from 8-bit
// grayscale images.
// Designed for tiny, blurred and noisy symbols:
//   * soft-decision sampling + errors-and-erasures Reed-Solomon
//   * sub-module grid registration against the function patterns
//   * blur estimation and module-domain deconvolution
//   * optional fusion of several frames of the same symbol
#ifndef FQR_H
#define FQR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <memory>
#include <string>
#include <vector>

namespace fqr {

struct Options {
    // 0: fast path only (clean images), 1: + grid refinement / deblurring,
    // 2: + extra image scales and binarizations (default, most robust).
    // Other values are clamped to 0..2.
    int effort = 2;
    // false: stop after the first decoded symbol. true: find all symbols; the
    // search then goes on through the later passes while a finder pattern is
    // left that no symbol read so far accounts for.
    bool multi = false;
    // also look for light-on-dark (inverted) symbols when no dark-on-light
    // symbol was found (a frame with both kinds yields the dark-on-light ones)
    bool tryInvert = true;
    // also read Micro QR symbols (M1..M4)
    bool micro = true;
};

// One data segment of the payload: bytes [offset, offset + length) of
// Result::bytes. mode: 1 numeric, 2 alphanumeric, 4 byte, 8 Kanji (the bytes
// are Shift-JIS). eci: ECI assignment in effect for the segment, -1 if none.
struct Segment {
    int mode = 0;
    int eci = -1;
    int offset = 0;
    int length = 0;
};

struct Result {
    std::string bytes;   // decoded payload (raw bytes; Kanji segments are Shift-JIS). Symbols
                         // with an empty payload are not reported.
    int version = 0;     // 1..40, or 1..4 (M1..M4) for Micro QR
    bool micro = false;  // Micro QR symbol
    char ecLevel = 'L';  // 'L','M','Q','H' ('-' for Micro QR M1, which has error detection only:
                         // two check codewords. M1 is therefore read from clean samples only,
                         // and a damaged M1 symbol can still be returned with a wrong payload.)
    int mask = 0;        // 0..7
    bool mirrored = false;
    bool inverted = false; // light modules on a dark background
    int eci = -1;        // last ECI assignment seen, -1 if none
    int fnc1 = 0;        // 1: FNC1 in first position (GS1), 2: second position (AIM); '%' in
                         // alphanumeric data is then already translated to GS (0x1D)
    std::vector<Segment> segments; // how the payload was encoded (needed to turn bytes into text)
    float corners[8] = {0}; // TL, TR, BR, BL of the symbol as printed (x,y) in image pixels;
                            // a mirrored symbol therefore runs the other way round in the image
    int framesUsed = 1;  // >1 when decoded from fused frames
};

// Scan one grayscale image (row-major, 0 = black, 255 = white). `stride` is the
// distance between rows in bytes and must be >= width. Images smaller than
// 21x21 pixels yield no result. scan() keeps no state and may be called from
// several threads at once; a MultiFrameScanner object must not be shared
// between threads without locking.
std::vector<Result> scan(const uint8_t* gray, int width, int height, int stride,
                         const Options& opt = Options());

// Multi-frame scanner: feed successive frames of the same scene. Symbols that
// cannot be decoded from a single frame are registered on their module grid
// and accumulated; decoding is retried on the fused soft data.
class MultiFrameScanner {
public:
    explicit MultiFrameScanner(const Options& opt = Options());
    ~MultiFrameScanner();
    MultiFrameScanner(const MultiFrameScanner&) = delete;
    MultiFrameScanner& operator=(const MultiFrameScanner&) = delete;

    std::vector<Result> feed(const uint8_t* gray, int width, int height, int stride);
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

const char* version();

} // namespace fqr

extern "C" {
#endif

// ---- C API ---------------------------------------------------------------
// fqr_scan / fqr_mf_new / fqr_mf_feed return NULL if memory could not be
// allocated. fqr_count(NULL) is 0; fqr_data returns NULL (length 0) and
// fqr_info writes nothing for a NULL handle or an index outside 0..count-1.
typedef struct fqr_results fqr_results;
typedef struct fqr_multiframe fqr_multiframe;

#if defined(_WIN32)
#define FQR_API __declspec(dllexport)
#else
#define FQR_API __attribute__((visibility("default")))
#endif

// flags: bit 0 = find all symbols, bit 1 = do not look for inverted symbols,
//        bit 2 = do not look for Micro QR symbols
FQR_API fqr_results* fqr_scan(const uint8_t* gray, int width, int height, int stride,
                              int effort, int flags);
FQR_API int fqr_count(const fqr_results* r);
FQR_API const uint8_t* fqr_data(const fqr_results* r, int index, int* length);
// info: version, ecLevel (ASCII), mask, mirrored, eci, framesUsed, inverted, micro
FQR_API void fqr_info(const fqr_results* r, int index, int info[8], float corners[8]);
// Segments of result `index`: writes up to max_segments quadruples
// (mode, eci, offset, length) to out and returns the number of segments.
FQR_API int fqr_segments(const fqr_results* r, int index, int* out, int max_segments);
// 0: none, 1: FNC1 in first position (GS1), 2: FNC1 in second position (AIM)
FQR_API int fqr_fnc1(const fqr_results* r, int index);
FQR_API void fqr_free(fqr_results* r);

FQR_API fqr_multiframe* fqr_mf_new(int effort, int flags);
FQR_API fqr_results* fqr_mf_feed(fqr_multiframe* mf, const uint8_t* gray, int width,
                                 int height, int stride);
FQR_API void fqr_mf_reset(fqr_multiframe* mf);
FQR_API void fqr_mf_free(fqr_multiframe* mf);
FQR_API const char* fqr_version(void);

#ifdef __cplusplus
}
#endif
#endif // FQR_H
