// Helpers for the WebAssembly build of fqr (see build_wasm.sh).
#include <stdint.h>

extern "C" {

// Grey levels of an RGBA image (ITU-R BT.601 weights, as the canvas delivers it).
__attribute__((used)) void fqr_gray_from_rgba(const uint8_t* rgba, uint8_t* gray, int n) {
    for (int i = 0; i < n; i++)
        gray[i] = (uint8_t)((77 * rgba[4 * i] + 150 * rgba[4 * i + 1] + 29 * rgba[4 * i + 2] + 128) >> 8);
}

} // extern "C"
