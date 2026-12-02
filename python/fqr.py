"""ctypes binding for libfqr (fast robust QR scanner)."""
import ctypes
import os

import numpy as np

_here = os.path.dirname(os.path.abspath(__file__))
_candidates = [os.environ.get("FQR_LIB", ""), os.path.join(_here, "libfqr.so"),
               os.path.join(_here, "..", "build", "libfqr.so")]
_lib = None
for _p in _candidates:
    if _p and os.path.exists(_p):
        _lib = ctypes.CDLL(_p)
        break
if _lib is None:
    raise ImportError("libfqr.so not found; build it with cmake or set FQR_LIB")

_u8p = ctypes.POINTER(ctypes.c_uint8)
_lib.fqr_scan.restype = ctypes.c_void_p
_lib.fqr_scan.argtypes = [_u8p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int]
_lib.fqr_count.argtypes = [ctypes.c_void_p]
_lib.fqr_data.restype = _u8p
_lib.fqr_data.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
_lib.fqr_info.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int * 8),
                          ctypes.POINTER(ctypes.c_float * 8)]
_lib.fqr_segments.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int), ctypes.c_int]
_lib.fqr_fnc1.argtypes = [ctypes.c_void_p, ctypes.c_int]
_lib.fqr_free.argtypes = [ctypes.c_void_p]
_lib.fqr_mf_new.restype = ctypes.c_void_p
_lib.fqr_mf_new.argtypes = [ctypes.c_int, ctypes.c_int]
_lib.fqr_mf_feed.restype = ctypes.c_void_p
_lib.fqr_mf_feed.argtypes = [ctypes.c_void_p, _u8p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
_lib.fqr_mf_reset.argtypes = [ctypes.c_void_p]
_lib.fqr_mf_free.argtypes = [ctypes.c_void_p]


# ECI assignment number -> Python codec
_ECI_CODEC = {1: "iso8859-1", 3: "iso8859-1", 4: "iso8859-2", 5: "iso8859-3", 6: "iso8859-4", 7: "iso8859-5",
              8: "iso8859-6", 9: "iso8859-7", 10: "iso8859-8", 11: "iso8859-9", 12: "iso8859-10", 13: "iso8859-11",
              15: "iso8859-13", 16: "iso8859-14", 17: "iso8859-15", 18: "iso8859-16", 20: "shift_jis", 21: "cp1250",
              22: "cp1251", 23: "cp1252", 24: "cp1256", 25: "utf-16-be", 26: "utf-8", 27: "ascii", 28: "big5",
              29: "gb18030", 30: "euc-kr", 899: "latin-1"}


def _guess(b):
    """Text of a byte-mode segment without ECI: UTF-8 if valid, else Shift-JIS or
    ISO 8859-1 (the two defaults of the standard's editions), whichever fits."""
    try:
        return b.decode("utf-8")
    except UnicodeDecodeError:
        pass
    # European text: accented letters (0xA0..0xFF) standing alone between ASCII
    hi = [i for i, c in enumerate(b) if c >= 0x80]
    latin = all(b[i] >= 0xA0 and (i + 1 == len(b) or b[i + 1] < 0x80) for i in hi)
    if not latin:
        try:
            return b.decode("shift_jis")
        except UnicodeDecodeError:
            pass
    return b.decode("latin-1")


class Result:
    __slots__ = ("bytes", "version", "ec_level", "mask", "mirrored", "inverted", "micro", "eci", "frames_used",
                 "corners", "segments", "fnc1")

    @property
    def text(self):
        """Payload as text. Each segment is decoded on its own: Kanji segments are
        Shift-JIS, byte segments follow their ECI assignment if there is one and
        are guessed otherwise (UTF-8, then Shift-JIS / ISO 8859-1). `bytes` holds
        the exact payload."""
        if not self.segments:
            return _guess(self.bytes)
        out = []
        for mode, eci, off, n in self.segments:
            b = self.bytes[off:off + n]
            if mode == 8:
                out.append(b.decode("shift_jis", "replace"))
            elif mode in (1, 2):
                out.append(b.decode("latin-1"))
            elif eci in _ECI_CODEC:
                out.append(b.decode(_ECI_CODEC[eci], "replace"))
            else:
                out.append(_guess(b))
        return "".join(out)

    def __repr__(self):
        return f"<fqr.Result {'M' if self.micro else 'v'}{self.version}-{self.ec_level} {self.text!r}>"


def _gray(img):
    """8-bit grey image for the scanner. Colour is averaged. bool and float
    images (0..1, or 0..255 if they go beyond 1) and uint16 images (by the
    number of bits they use: 10, 12 or 16) are scaled to 0..255; other integer
    types are taken as 0..255 and clipped."""
    a = np.asarray(img)
    if a.ndim == 3 and a.shape[2] in (1, 3, 4):
        a = a[..., 0] if a.shape[2] == 1 else a[..., :3].mean(axis=2)
    if a.ndim != 2:
        raise ValueError("expected a (H, W) grey or (H, W, 3|4) colour image, got shape %r" % (a.shape,))
    if a.dtype == np.bool_:
        a = a.astype(np.uint8) * 255
    elif a.dtype.kind == "f":
        # floating point images are 0..1 by convention unless they clearly use
        # 0..255 (a few overshooting pixels do not make a 0..1 image a 0..255 one)
        scale = 255.0 if a.size and float(np.nanpercentile(a, 99)) <= 1.0 else 1.0
        a = np.clip(np.nan_to_num(a * scale) + 0.5, 0, 255).astype(np.uint8)
    elif a.dtype == np.uint16:
        # 10- and 12-bit sensor data is usually stored unscaled
        top = int(a.max()) if a.size else 0
        shift = 0 if top < 256 else (2 if top < 1024 else (4 if top < 4096 else 8))
        a = (a >> shift).astype(np.uint8)
    elif a.dtype != np.uint8:
        if a.dtype.kind not in "iu":
            raise TypeError("unsupported image dtype %s" % a.dtype)
        a = np.clip(a, 0, 255).astype(np.uint8)
    return np.ascontiguousarray(a)


def _collect(h):
    if not h:
        raise MemoryError("libfqr could not allocate memory for this scan")
    out = []
    try:
        for i in range(_lib.fqr_count(h)):
            n = ctypes.c_int()
            p = _lib.fqr_data(h, i, ctypes.byref(n))
            info = (ctypes.c_int * 8)()
            corners = (ctypes.c_float * 8)()
            _lib.fqr_info(h, i, ctypes.byref(info), ctypes.byref(corners))
            r = Result()
            r.bytes = ctypes.string_at(p, n.value)
            r.version, r.ec_level, r.mask = info[0], chr(info[1]), info[2]
            r.mirrored, r.eci, r.frames_used = bool(info[3]), info[4], info[5]
            r.inverted = bool(info[6])
            r.micro = bool(info[7])
            nseg = _lib.fqr_segments(h, i, None, 0)
            buf = (ctypes.c_int * (4 * max(nseg, 1)))()
            _lib.fqr_segments(h, i, buf, nseg)
            r.segments = [tuple(buf[4 * k:4 * k + 4]) for k in range(nseg)]
            r.fnc1 = _lib.fqr_fnc1(h, i)
            r.corners = [(corners[2 * k], corners[2 * k + 1]) for k in range(4)]
            out.append(r)
    finally:
        _lib.fqr_free(h)
    return out


def _flags(multi, try_invert, micro=True):
    return (1 if multi else 0) | (0 if try_invert else 2) | (0 if micro else 4)


def scan(img, effort=2, multi=False, try_invert=True, micro=True):
    """Scan a grayscale (H,W) or colour (H,W,3) uint8 array. Returns a list of Result."""
    a = _gray(img)
    h, w = a.shape
    return _collect(_lib.fqr_scan(a.ctypes.data_as(_u8p), w, h, a.strides[0], effort, _flags(multi, try_invert, micro)))


class MultiFrameScanner:
    """Fuses several frames of the same symbol when single frames are unreadable."""

    def __init__(self, effort=2, multi=False, try_invert=True, micro=True):
        self._h = _lib.fqr_mf_new(effort, _flags(multi, try_invert, micro))

    def feed(self, img):
        a = _gray(img)
        h, w = a.shape
        return _collect(_lib.fqr_mf_feed(self._h, a.ctypes.data_as(_u8p), w, h, a.strides[0]))

    def reset(self):
        _lib.fqr_mf_reset(self._h)

    def __del__(self):
        if getattr(self, "_h", None):
            _lib.fqr_mf_free(self._h)
            self._h = None
