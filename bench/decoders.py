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


def make_decoders(names=None):
    dec = {}

    import fqr
    dec["fqr"] = lambda im: [r.text for r in fqr.scan(im, effort=2)]
    dec["fqr-fast"] = lambda im: [r.text for r in fqr.scan(im, effort=0)]

    try:
        import zxingcpp
        fmt = zxingcpp.BarcodeFormat.QRCode
        dec["zxing-cpp"] = lambda im: [_text(r.bytes) for r in zxingcpp.read_barcodes(im, formats=fmt)]
        dec["zxing-cpp+denoise"] = lambda im: [
            _text(r.bytes) for r in zxingcpp.read_barcodes(im, formats=fmt, try_denoise=True)]
    except ImportError:
        pass

    try:
        from pyzbar import pyzbar
        sym = [pyzbar.ZBarSymbol.QRCODE]
        dec["zbar"] = lambda im: [_text(r.data) for r in pyzbar.decode(im, symbols=sym)]
    except Exception:
        pass

    cvd = cv2.QRCodeDetector()

    def opencv(im):
        try:
            ok, texts, _, _ = cvd.detectAndDecodeMulti(im)
        except cv2.error:
            return []
        return [t for t in texts if t] if ok else []
    dec["opencv"] = opencv

    if hasattr(cv2, "QRCodeDetectorAruco"):
        cva = cv2.QRCodeDetectorAruco()

        def aruco(im):
            try:
                ok, texts, _, _ = cva.detectAndDecodeMulti(im)
            except cv2.error:
                return []
            return [t for t in texts if t] if ok else []
        dec["opencv-aruco"] = aruco

    if MODEL_DIR and hasattr(cv2, "wechat_qrcode_WeChatQRCode"):
        p = lambda f: os.path.join(MODEL_DIR, f)
        wc = cv2.wechat_qrcode_WeChatQRCode(p("detect.prototxt"), p("detect.caffemodel"),
                                            p("sr.prototxt"), p("sr.caffemodel"))
        dec["wechat"] = lambda im: [t for t in wc.detectAndDecode(im)[0] if t]

    if names:
        dec = {k: v for k, v in dec.items() if k in names}
    return dec
