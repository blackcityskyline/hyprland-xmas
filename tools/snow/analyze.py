"""Stage 1: what is in a wallpaper. No snow decisions here.

Every layer is measured on fixed scales: nothing is stretched to the range of the
picture at hand, so a flat image gives weak layers instead of amplified noise.
"""
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage as nd

W, H = 960, 540


def load(path):
    return np.asarray(Image.open(path).convert("RGB").resize((W, H), Image.Resampling.LANCZOS), np.float32) / 255


def guided(guide, p, r, eps=1e-3):
    m = lambda a: nd.uniform_filter(a, 2 * r + 1)
    mi, mp = m(guide), m(p)
    a = (m(guide * p) - mi * mp) / (m(guide * guide) - mi * mi + eps)
    return m(a) * guide + m(mp - a * mi)


# ADE20K indices -> material; used when a segmentation model is given
MATERIALS = {
    "sky": [2], "water": [21, 26, 60, 109, 113, 128], "ground": [6, 9, 11, 13, 29, 46, 52, 94],
    "vegetation": [4, 17, 66, 72], "rock": [16, 34, 68], "structure": [0, 1, 25, 32, 61, 84],
    "living": [12, 126], "light": [36, 82, 85, 87, 134],
}


def segment(photo, model):
    """Class index per pixel from a SegFormer-style ONNX model (ADE20K)."""
    import onnxruntime as ort

    x = np.asarray(Image.fromarray((photo * 255).astype(np.uint8)).resize((512, 512), Image.Resampling.BILINEAR), np.float32) / 255
    x = ((x - [0.485, 0.456, 0.406]) / [0.229, 0.224, 0.225]).transpose(2, 0, 1)[None].astype(np.float32)
    sess = ort.InferenceSession(str(model), providers=["CPUExecutionProvider"])
    out = sess.run(None, {sess.get_inputs()[0].name: x})[0][0]
    cls = out.argmax(0).astype(np.uint8)
    return np.asarray(Image.fromarray(cls).resize((W, H), Image.Resampling.NEAREST))


def analyze(folder, model=None):
    folder = Path(folder)
    photo = load(next(folder.glob("wallpaper.*")))
    drawing = load(folder / "skwd/drawing.png")
    lum = photo @ np.array([0.299, 0.587, 0.114], np.float32)
    near = np.clip(guided(lum, 1 - drawing[..., 2], 6), 0, 1)

    classes = {}
    if model:
        cls = segment(photo, model)
        classes = {name: nd.gaussian_filter(np.isin(cls, ids).astype(np.float32), 1.5) for name, ids in MATERIALS.items()}
    else:
        # Fallback: only the sky can be guessed without a model: far, smooth, reaching the top.
        detail = nd.uniform_filter(np.abs(lum - nd.gaussian_filter(lum, 1.5)), 9)
        open_far = nd.binary_opening((nd.gaussian_filter(near, 2) < 0.10) & (detail < 0.035), iterations=2)
        labels, _ = nd.label(open_far)
        top = np.unique(labels[:4])
        classes["sky"] = nd.gaussian_filter(np.isin(labels, top[top > 0]).astype(np.float32), 1.5)

    return {"photo": photo, "lum": lum, "near": near, "classes": classes}
