"""Stage 1: what is in a wallpaper. No snow decisions here.

Every layer is measured on fixed scales: nothing is stretched to the range of the
picture at hand, so a flat image gives weak layers instead of amplified noise.
"""
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage as nd

W, H = 960, 540

MODEL_URL = "https://huggingface.co/Xenova/segformer-b0-finetuned-ade-512-512/resolve/main/onnx/model.onnx"
MODEL_CACHE = Path.home() / ".cache/hyprland-xmas/models/segformer-b0-ade/model.onnx"


def ensure_model():
    """Local SegFormer-b0 ADE20K ONNX, downloaded to the cache once if absent."""
    local = Path(__file__).with_name("model.onnx")
    if local.is_file():
        return local
    if MODEL_CACHE.is_file():
        return MODEL_CACHE
    import shutil
    import urllib.request

    MODEL_CACHE.parent.mkdir(parents=True, exist_ok=True)
    tmp = MODEL_CACHE.with_suffix(".tmp")
    print(f"downloading SegFormer-b0 ADE20K -> {MODEL_CACHE}", flush=True)
    with urllib.request.urlopen(MODEL_URL, timeout=300) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    tmp.replace(MODEL_CACHE)
    return MODEL_CACHE


def load(path):
    return np.asarray(Image.open(path).convert("RGB").resize((W, H), Image.Resampling.LANCZOS), np.float32) / 255


def guided(guide, p, r, eps=1e-3):
    m = lambda a: nd.uniform_filter(a, 2 * r + 1)
    mi, mp = m(guide), m(p)
    a = (m(guide * p) - mi * mp) / (m(guide * guide) - mi * mi + eps)
    return m(a) * guide + m(mp - a * mi)


# ADE20K indices -> material; used when a segmentation model is given.
# Natural ground and man-made pavement are separate: a square or road is not a
# field. Wall is separate from building: a facade does not collect snow, a roof
# and its ledges do. Plant is separate from tree: a texture labelled "plant" is
# not a forest.
MATERIALS = {
    "sky": [2], "water": [21, 26, 60, 109, 113, 128],
    "ground": [9, 13, 29, 46, 94], "pavement": [3, 6, 11, 52, 54, 91],
    "tree": [4], "plant": [17, 66, 72], "rock": [16, 34, 68],
    "building": [1, 25, 32, 48, 61, 84], "wall": [0],
    "living": [12, 126], "light": [36, 82, 85, 87, 134],
}


def segment(photo, model, with_confidence=False):
    """Class index per pixel from a SegFormer-style ONNX model (ADE20K)."""
    import onnxruntime as ort

    x = np.asarray(Image.fromarray((photo * 255).astype(np.uint8)).resize((512, 512), Image.Resampling.BILINEAR), np.float32) / 255
    x = ((x - [0.485, 0.456, 0.406]) / [0.229, 0.224, 0.225]).transpose(2, 0, 1)[None].astype(np.float32)
    sess = ort.InferenceSession(str(model), providers=["CPUExecutionProvider"])
    out = sess.run(None, {sess.get_inputs()[0].name: x})[0][0]
    e = np.exp(out - out.max(0, keepdims=True))
    prob = e / e.sum(0, keepdims=True)
    cls = prob.argmax(0).astype(np.uint8)
    cls = np.asarray(Image.fromarray(cls).resize((W, H), Image.Resampling.NEAREST))
    if not with_confidence:
        return cls
    conf = np.asarray(Image.fromarray(prob.max(0).astype(np.float32), mode="F").resize((W, H), Image.Resampling.BILINEAR))
    return cls, conf


def analyze(folder, model=None):
    folder = Path(folder)
    return analyze_images(next(folder.glob("wallpaper.*")), folder / "skwd/drawing.png", model)


def analyze_images(photo_path, drawing_path, model=None):
    photo = load(photo_path)
    drawing = load(drawing_path)
    lum = photo @ np.array([0.299, 0.587, 0.114], np.float32)
    near = np.clip(guided(lum, 1 - drawing[..., 2], 6), 0, 1)

    classes = {}
    abstract = False
    if model:
        cls, conf = segment(photo, model, with_confidence=True)
        # a pattern or abstract picture gives the model nothing it can name with
        # confidence; low-confidence pixels should not act as solid ground
        q = (0.35 + 0.65 * np.clip((conf - 0.30) / 0.50, 0, 1)).astype(np.float32)
        classes = {name: nd.gaussian_filter(np.isin(cls, ids).astype(np.float32) * q, 1.5) for name, ids in MATERIALS.items()}
        # A close-up pattern is confidently named plant/water or wall, but has no
        # scene around it: no sky, ground, tree or building to stand on. Snow on
        # a flat texture is always put in random places.
        frac = lambda ids: float(np.isin(cls, ids).mean())
        flat = frac(MATERIALS["plant"]) > 0.45 and frac(MATERIALS["tree"]) < 0.05 and \
            frac(MATERIALS["ground"]) < 0.05 and frac(MATERIALS["building"]) < 0.05 and frac(MATERIALS["sky"]) < 0.03
        abstract = frac(MATERIALS["wall"]) > 0.55 or flat
    else:
        # Fallback: only the sky can be guessed without a model: far, smooth, reaching the top.
        detail = nd.uniform_filter(np.abs(lum - nd.gaussian_filter(lum, 1.5)), 9)
        open_far = nd.binary_opening((nd.gaussian_filter(near, 2) < 0.10) & (detail < 0.035), iterations=2)
        labels, _ = nd.label(open_far)
        top = np.unique(labels[:4])
        classes["sky"] = nd.gaussian_filter(np.isin(labels, top[top > 0]).astype(np.float32), 1.5)

    return {"photo": photo, "lum": lum, "near": near, "classes": classes, "abstract": abstract}
