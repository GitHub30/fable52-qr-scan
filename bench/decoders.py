"""Uniform wrappers around the QR decoders being compared.

Every decoder is a callable  gray_uint8_image -> list[str].
"""
import os
import sys

import cv2
import numpy as np

cv2.setNumThreads(1)
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python"))

MODEL_DIR = os.environ.get("WECHAT_MODELS", "")


def _text(b):
    for enc in ("utf-8", "shift_jis", "latin-1"):
        try:
            return b.decode(enc)
        except UnicodeDecodeError:
            pass
    return b.decode("latin-1")


def _c(pts):
    a = np.asarray(pts, dtype=np.float64).reshape(-1, 2)
    return float(a[:, 0].mean()), float(a[:, 1].mean())


def _qrscan(libpath, effort, max_symbols):
    """qrscan (github.com/GitHub30/opus55-qr-scan) through its C API.

    Library defaults are kept (QR + Micro QR, inverted symbols enabled); only the
    effort level and, for single-symbol tests, max_symbols are set.
    """
    import ctypes as C

    class Opt(C.Structure):
        _fields_ = [("formats", C.c_int), ("effort", C.c_int), ("try_invert", C.c_int), ("max_symbols", C.c_int)]

    class Res(C.Structure):
        _fields_ = [("format", C.c_int), ("version", C.c_int), ("ec_level", C.c_char), ("mask", C.c_int),
                    ("mirrored", C.c_int), ("inverted", C.c_int), ("corners", C.c_float * 8),
                    ("text", C.c_void_p), ("text_len", C.c_size_t), ("bytes", C.c_void_p), ("bytes_len", C.c_size_t),
                    ("eci", C.c_int), ("sa_index", C.c_int), ("sa_count", C.c_int), ("sa_parity", C.c_int),
                    ("errors_corrected", C.c_int), ("module_size", C.c_float)]

    lib = C.CDLL(libpath)
    lib.qrscan_decode_gray.restype = C.c_void_p
    lib.qrscan_decode_gray.argtypes = [C.c_void_p, C.c_int, C.c_int, C.c_int, C.POINTER(Opt)]
    lib.qrscan_results_count.argtypes = [C.c_void_p]
    lib.qrscan_results_get.restype = C.POINTER(Res)
    lib.qrscan_results_get.argtypes = [C.c_void_p, C.c_int]
    lib.qrscan_results_free.argtypes = [C.c_void_p]
    opt = Opt()
    lib.qrscan_default_options(C.byref(opt))
    opt.effort = effort
    opt.max_symbols = max_symbols

    def f(im):
        a = np.ascontiguousarray(im)
        h, w = a.shape
        r = lib.qrscan_decode_gray(a.ctypes.data, w, h, a.strides[0], C.byref(opt))
        out = []
        for i in range(lib.qrscan_results_count(r)):
            x = lib.qrscan_results_get(r, i).contents
            out.append((_text(C.string_at(x.bytes, x.bytes_len)), *_c(list(x.corners))))
        lib.qrscan_results_free(r)
        return out
    return f


class _NeonOpt(__import__("ctypes").Structure):
    _fields_ = [("mode", __import__("ctypes").c_int), ("max_codes", __import__("ctypes").c_int),
                ("try_inverted", __import__("ctypes").c_int), ("try_harder_soft_rs", __import__("ctypes").c_int),
                ("enable_deconvolution", __import__("ctypes").c_int)]


def _neon_lib(libpath):
    """libneonqr (github.com/GitHub30/gemini4-neon-qr-scan) through its C API."""
    import ctypes as C

    class Res(C.Structure):
        _fields_ = [("text", C.c_void_p), ("text_len", C.c_size_t), ("raw_bytes", C.c_void_p),
                    ("raw_len", C.c_size_t), ("version", C.c_int), ("ec_level", C.c_int), ("mask_pattern", C.c_int),
                    ("corners", C.c_float * 8), ("module_size_px", C.c_float), ("confidence", C.c_float),
                    ("rs_errors_corrected", C.c_int), ("rs_erasures_corrected", C.c_int), ("frames_used", C.c_int),
                    ("decode_time_ms", C.c_double), ("pipeline_stage", C.c_char * 64)]

    class ResList(C.Structure):
        _fields_ = [("items", C.POINTER(Res)), ("count", C.c_size_t)]

    lib = C.CDLL(libpath)
    lib.neonqr_default_options.restype = _NeonOpt
    lib.neonqr_scanner_create.restype = C.c_void_p
    lib.neonqr_scanner_scan.argtypes = [C.c_void_p, C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int,
                                        C.POINTER(_NeonOpt), C.POINTER(ResList)]
    lib.neonqr_multiframe_create.restype = C.c_void_p
    lib.neonqr_multiframe_create.argtypes = [C.c_int]
    lib.neonqr_multiframe_destroy.argtypes = [C.c_void_p]
    lib.neonqr_multiframe_push.argtypes = lib.neonqr_scanner_scan.argtypes
    lib.neonqr_result_list_free.argtypes = [C.POINTER(ResList)]

    def collect(rl):
        out = []
        for i in range(rl.count):
            x = rl.items[i]
            raw = C.string_at(x.raw_bytes, x.raw_len) if x.raw_len else C.string_at(x.text, x.text_len)
            out.append((_text(raw), *_c(list(x.corners))))
        lib.neonqr_result_list_free(C.byref(rl))
        return out
    return lib, ResList, collect


def _neonqr(libpath, mode, max_codes):
    """Library defaults (inverted symbols, soft RS, deconvolution on); only mode and max_codes are set."""
    import ctypes as C
    lib, ResList, collect = _neon_lib(libpath)
    opt = lib.neonqr_default_options()
    opt.mode = mode
    opt.max_codes = max_codes
    sc = lib.neonqr_scanner_create()

    def f(im):
        a = np.ascontiguousarray(im)
        h, w = a.shape
        rl = ResList()
        lib.neonqr_scanner_scan(sc, a.ctypes.data, w, h, a.strides[0], 0, C.byref(opt), C.byref(rl))
        return collect(rl)
    return f


class NeonMultiFrame:
    """neonqr MultiFrameScanner (Robust mode, as in its own benchmark)."""

    def __init__(self, libpath, mode=2, history=16):
        import ctypes as C
        self._C = C
        self.lib, self.ResList, self.collect = _neon_lib(libpath)
        self.opt = self.lib.neonqr_default_options()
        self.opt.mode = mode
        self.opt.max_codes = 1
        self.h = self.lib.neonqr_multiframe_create(history)

    def feed(self, im):
        a = np.ascontiguousarray(im)
        h, w = a.shape
        rl = self.ResList()
        self.lib.neonqr_multiframe_push(self.h, a.ctypes.data, w, h, a.strides[0], 0, self._C.byref(self.opt),
                                        self._C.byref(rl))
        return self.collect(rl)

    def __del__(self):
        if getattr(self, "h", None):
            self.lib.neonqr_multiframe_destroy(self.h)
            self.h = None


def make_decoders(names=None, multi=False):
    """Decoders return a list of (text, centre_x, centre_y)."""
    dec = {}

    import fqr
    dec["fqr"] = lambda im: [(r.text, *_c(r.corners)) for r in fqr.scan(im, effort=2, multi=multi)]
    dec["fqr-fast"] = lambda im: [(r.text, *_c(r.corners)) for r in fqr.scan(im, effort=0, multi=multi)]

    try:
        import zxingcpp
        fmt = zxingcpp.BarcodeFormat.QRCode

        def zx(im, **kw):
            out = []
            # single-symbol mode uses the single-symbol call of the library
            found = zxingcpp.read_barcodes(im, formats=fmt, **kw) if multi else [zxingcpp.read_barcode(im, formats=fmt, **kw)]
            for r in found:
                if r is None or not r.valid:
                    continue
                p = r.position
                out.append((_text(r.bytes), *_c([(q.x, q.y) for q in (p.top_left, p.top_right, p.bottom_right, p.bottom_left)])))
            return out
        dec["zxing-cpp"] = zx
        dec["zxing-cpp+denoise"] = lambda im: zx(im, try_denoise=True)
    except ImportError:
        pass

    try:
        from pyzbar import pyzbar
        sym = [pyzbar.ZBarSymbol.QRCODE]
        dec["zbar"] = lambda im: [(_text(r.data), *_c([(q.x, q.y) for q in r.polygon])) for r in pyzbar.decode(im, symbols=sym)]
    except Exception:
        pass

    def _cv(det):
        def f(im):
            try:
                if not multi:   # the single-symbol call reads a little more than the multi one
                    t, p, _ = det.detectAndDecode(im)
                    return [(t, *_c(p.reshape(-1, 2)))] if t else []
                ok, texts, pts, _ = det.detectAndDecodeMulti(im)
            except cv2.error:
                return []
            if not ok:
                return []
            return [(t, *_c(p)) for t, p in zip(texts, pts) if t]
        return f
    dec["opencv"] = _cv(cv2.QRCodeDetector())
    if hasattr(cv2, "QRCodeDetectorAruco"):
        dec["opencv-aruco"] = _cv(cv2.QRCodeDetectorAruco())

    if MODEL_DIR and hasattr(cv2, "wechat_qrcode_WeChatQRCode"):
        p = lambda f: os.path.join(MODEL_DIR, f)
        wc = cv2.wechat_qrcode_WeChatQRCode(p("detect.prototxt"), p("detect.caffemodel"),
                                            p("sr.prototxt"), p("sr.caffemodel"))

        def wechat(im):
            texts, pts = wc.detectAndDecode(im)
            return [(t, *_c(q)) for t, q in zip(texts, pts) if t]
        dec["wechat"] = wechat

    qlib = os.environ.get("QRSCAN_LIB", "")
    if qlib and os.path.exists(qlib):
        for nm, eff in (("qrscan", 1), ("qrscan-fast", 0), ("qrscan-thorough", 2)):
            dec[nm] = _qrscan(qlib, eff, 0 if multi else 1)

    nlib = os.environ.get("NEONQR_LIB", "")
    if nlib and os.path.exists(nlib):
        for nm, mode in (("neonqr", 1), ("neonqr-fast", 0), ("neonqr-robust", 2)):
            dec[nm] = _neonqr(nlib, mode, 0 if multi else 1)

    if not names and os.environ.get("BENCH_DECODERS"):
        names = os.environ["BENCH_DECODERS"].split(",")
    if names:
        dec = {k: v for k, v in dec.items() if k in names}
    return dec
