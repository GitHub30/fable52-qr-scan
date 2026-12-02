/* fqr Scan: decoding worker (classic worker, so that the Emscripten glue can be
   loaded with importScripts in every browser). All image data stays inside
   this worker; nothing is sent over the network. */
"use strict";

const MAX_PIXELS = 4.2e6;       // hard cap on the size of an image handed to the decoder
let M = null;                   // Emscripten module
let mf = 0;                     // fqr MultiFrameScanner for the camera stream
let grayPtr = 0, grayCap = 0, rgbaPtr = 0, rgbaCap = 0, scratch = 0;
let canvas = null, ctx = null;
let simd = false;

// WebAssembly SIMD support (a module that uses i8x16.splat)
function hasSimd() {
  try {
    return WebAssembly.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10,
      10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11]));
  } catch (e) {
    return false;
  }
}

async function init() {
  if (M) return;
  simd = hasSimd();
  const name = simd ? "fqr-simd" : "fqr";
  const base = new URL("../wasm/", self.location.href).href;
  importScripts(base + name + ".js");
  // eslint-disable-next-line no-undef
  M = await createFqr({ locateFile: (p) => base + p });
  scratch = M._malloc(256);
  mf = M._fqr_mf_new(1, 0);     // effort 1, first symbol only
  // The decoder is loaded: nothing in this worker needs the network from here on. The page's
  // Content-Security-Policy does not reach a worker, so the ways out are removed here
  // (a precaution, not a guarantee).
  for (const k of ["fetch", "XMLHttpRequest", "WebSocket", "EventSource", "importScripts", "WebTransport", "BroadcastChannel"]) {
    try { Object.defineProperty(self, k, { value: undefined, configurable: false, writable: false }); } catch (e) { /* stays */ }
  }
}

function ensure(ptrName, need) {
  if (ptrName === "gray") {
    if (need > grayCap) { if (grayPtr) M._free(grayPtr); grayPtr = M._malloc(need); grayCap = grayPtr ? need : 0; }
    return grayPtr;
  }
  if (need > rgbaCap) { if (rgbaPtr) M._free(rgbaPtr); rgbaPtr = M._malloc(need); rgbaCap = rgbaPtr ? need : 0; }
  return rgbaPtr;
}

// RGBA pixels of a bitmap (drawn on an OffscreenCanvas)
function pixelsOf(bitmap, w, h) {
  if (!canvas) {
    canvas = new OffscreenCanvas(w, h);
    ctx = canvas.getContext("2d", { willReadFrequently: true, alpha: false });
  }
  if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
  ctx.drawImage(bitmap, 0, 0, w, h);
  return ctx.getImageData(0, 0, w, h).data;
}

// --- text of a payload ------------------------------------------------------
const ECI = { 1: "iso-8859-1", 3: "iso-8859-1", 4: "iso-8859-2", 5: "iso-8859-3", 6: "iso-8859-4", 7: "iso-8859-5",
  8: "iso-8859-6", 9: "iso-8859-7", 10: "iso-8859-8", 11: "iso-8859-9", 12: "iso-8859-10", 13: "iso-8859-11",
  15: "iso-8859-13", 16: "iso-8859-14", 17: "iso-8859-15", 18: "iso-8859-16", 20: "shift_jis", 21: "windows-1250",
  22: "windows-1251", 23: "windows-1252", 24: "windows-1256", 25: "utf-16be", 26: "utf-8", 27: "utf-8", 28: "big5",
  29: "gb18030", 30: "euc-kr" };

function dec(bytes, label, fatal) {
  return new TextDecoder(label, { fatal: !!fatal }).decode(bytes);
}

// Byte-mode data without ECI: UTF-8 if valid, else Shift-JIS or ISO 8859-1
// (the two defaults of the standard's editions), whichever fits.
function guess(bytes) {
  try { return dec(bytes, "utf-8", true); } catch (e) { /* not UTF-8 */ }
  let latin = true;
  for (let i = 0; i < bytes.length; i++) {
    if (bytes[i] >= 0x80 && !(bytes[i] >= 0xa0 && (i + 1 === bytes.length || bytes[i + 1] < 0x80))) { latin = false; break; }
  }
  if (!latin) {
    try { return dec(bytes, "shift_jis", true); } catch (e) { /* not Shift-JIS */ }
  }
  return dec(bytes, "iso-8859-1");
}

function textOf(bytes, segs) {
  if (!segs.length) return guess(bytes);
  let out = "";
  for (const [mode, eci, off, len] of segs) {
    const b = bytes.subarray(off, off + len);
    if (mode === 8) out += dec(b, "shift_jis");
    else if (mode === 1 || mode === 2) out += dec(b, "iso-8859-1");
    else if (ECI[eci]) { try { out += dec(b, ECI[eci]); } catch (e) { out += guess(b); } }
    else out += guess(b);
  }
  return out;
}

// --- results ----------------------------------------------------------------
function collect(handle) {
  const out = [];
  if (!handle) return out;
  const n = M._fqr_count(handle);
  for (let i = 0; i < n; i++) {
    const dp = M._fqr_data(handle, i, scratch);
    const len = M.HEAP32[scratch >> 2];
    const bytes = M.HEAPU8.slice(dp, dp + len);
    M._fqr_info(handle, i, scratch, scratch + 32);
    const info = Array.from(M.HEAP32.subarray(scratch >> 2, (scratch >> 2) + 8));
    const corners = Array.from(M.HEAPF32.subarray((scratch + 32) >> 2, ((scratch + 32) >> 2) + 8));
    const ns = Math.min(M._fqr_segments(handle, i, 0, 0), 32);
    const segs = [];
    if (ns > 0) {
      M._fqr_segments(handle, i, scratch + 64, ns > 12 ? 12 : ns);   // room for 12 quadruples in the scratch area
      const s = M.HEAP32.subarray((scratch + 64) >> 2, ((scratch + 64) >> 2) + 4 * Math.min(ns, 12));
      for (let k = 0; k + 3 < s.length; k += 4) segs.push([s[k], s[k + 1], s[k + 2], s[k + 3]]);
    }
    out.push({
      text: textOf(bytes, ns <= 12 ? segs : []),
      bytes,
      version: info[0], ec: String.fromCharCode(info[1]), mirrored: !!info[3], frames: info[5],
      inverted: !!info[6], micro: !!info[7], gs1: M._fqr_fnc1(handle, i) === 1, corners,
    });
  }
  M._fqr_free(handle);
  return out;
}

function toGray(rgba, w, h) {
  const n = w * h;
  const rp = ensure("rgba", n * 4), gp = ensure("gray", n);
  if (!rp || !gp) throw new Error("out of memory");
  M.HEAPU8.set(rgba, rp);
  M._fqr_gray_from_rgba(rp, gp, n);
  return gp;
}

function sizeOk(w, h) {
  return Number.isInteger(w) && Number.isInteger(h) && w >= 21 && h >= 21 && w * h <= MAX_PIXELS;
}

self.onmessage = async (ev) => {
  const m = ev.data || {};
  try {
    if (m.type === "init") {
      await init();
      self.postMessage({ type: "ready", simd, offscreen: typeof OffscreenCanvas !== "undefined",
        version: M.UTF8ToString(M._fqr_version()) });
      return;
    }
    if (m.type === "reset") {
      if (M && mf) M._fqr_mf_reset(mf);
      return;
    }
    if (m.type === "frame" || m.type === "image") {
      await init();
      const t0 = performance.now();
      let w = m.w, h = m.h, rgba = m.rgba ? new Uint8ClampedArray(m.rgba) : null;
      if (m.bitmap) {
        w = m.bitmap.width; h = m.bitmap.height;
        if (sizeOk(w, h)) rgba = pixelsOf(m.bitmap, w, h);
        m.bitmap.close();
      }
      if (!rgba || !sizeOk(w, h) || rgba.length !== w * h * 4) {
        self.postMessage({ type: "result", id: m.id, kind: m.type, results: [], ms: 0, w, h, error: "size" });
        return;
      }
      const gp = toGray(rgba, w, h);
      let results;
      if (m.type === "frame") {
        // Camera: frames go through the multi-frame scanner. Every now and then the page sends a
        // "deep" frame instead (the middle of the picture at full resolution), which gets the full search.
        results = m.deep ? collect(M._fqr_scan(gp, w, h, w, 2, 0))
          : m.crop ? collect(M._fqr_scan(gp, w, h, w, 1, 0))       // the middle at full resolution, quick search
            : collect(M._fqr_mf_feed(mf, gp, w, h, w));
      } else if (m.quick) {
        results = collect(M._fqr_scan(gp, w, h, w, 2, 1));   // a tile of a large photo: everything, all symbols
      } else {
        // Still image: all dark-on-light symbols, then all light-on-dark ones on the negative
        // (the decoder itself only looks for the latter when it found none of the former).
        results = collect(M._fqr_scan(gp, w, h, w, 2, 1 | 2));
        const px = M.HEAPU8.subarray(gp, gp + w * h);
        for (let i = 0; i < px.length; i++) px[i] = 255 - px[i];
        for (const r of collect(M._fqr_scan(gp, w, h, w, 2, 1 | 2))) {
          r.inverted = true;
          if (!results.some((x) => x.text === r.text && Math.hypot(x.corners[0] - r.corners[0], x.corners[1] - r.corners[1]) < 8)) results.push(r);
        }
      }
      self.postMessage({ type: "result", id: m.id, kind: m.type, results, ms: performance.now() - t0, w, h },
        results.map((r) => r.bytes.buffer));
      return;
    }
  } catch (err) {
    // a trap inside the WebAssembly module leaves it unusable: tell the page to start a new worker
    self.postMessage({ type: "fatal", id: m.id, message: String((err && err.message) || err) });
  }
};
