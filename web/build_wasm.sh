#!/usr/bin/env bash
# Builds fqr for the web app: src/wasm/fqr-simd.{js,wasm} (WebAssembly SIMD) and
# src/wasm/fqr.{js,wasm} (fallback for browsers without SIMD).
# Needs Emscripten (em++); tested with 3.1.6 (Ubuntu 24.04: apt install emscripten).
set -euo pipefail
cd "$(dirname "$0")"
ROOT=..
OUT=src/wasm
mkdir -p "$OUT"
EXPORTS=_malloc,_free,_fqr_scan,_fqr_count,_fqr_data,_fqr_info,_fqr_segments,_fqr_fnc1,_fqr_free,_fqr_mf_new,_fqr_mf_feed,_fqr_mf_reset,_fqr_mf_free,_fqr_version,_fqr_gray_from_rgba
COMMON=(-std=c++17 -O3 -fno-rtti -DNDEBUG -I"$ROOT/include"
        "$ROOT/src/codec.cpp" "$ROOT/src/detect.cpp" "$ROOT/src/scan.cpp" wasm_api.cpp
        -sMODULARIZE=1 -sEXPORT_NAME=createFqr -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=33554432
        -sENVIRONMENT=web,worker,node -sFILESYSTEM=0
        "-sEXPORTED_FUNCTIONS=$EXPORTS" -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP32,HEAPF32,UTF8ToString)
em++ "${COMMON[@]}" -msimd128 -o "$OUT/fqr-simd.js"
em++ "${COMMON[@]}" -o "$OUT/fqr.js"
ls -l "$OUT"
