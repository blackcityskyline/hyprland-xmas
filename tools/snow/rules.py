"""Stage 2: the same physics for every wallpaper -> the snow map.

rate    how fast a pixel collects snow (0 = never)
shade   what lies under something nearer, for lighting and shelter
"""
import numpy as np
from scipy import ndimage as nd

from analyze import H, W

# material -> (dusting on any face, gain on ledges and level ground)
CATCH = {
    "sky": (0.0, 0.0), "water": (0.0, 0.0),
    "ground": (0.50, 0.45), "pavement": (0.10, 0.20),
    "tree": (0.34, 0.75), "plant": (0.08, 0.20),
    "rock": (0.24, 0.70),
    "building": (0.07, 0.80), "wall": (0.02, 0.10),
    "living": (0.08, 0.28), "light": (0.10, 0.25),
}
# how much a level surface of each material can hold; walls and square facades
# only hold snow on real ledges, not over the whole plane
LEVEL = {
    "ground": 0.90, "pavement": 0.25, "tree": 0.40, "plant": 0.25, "rock": 0.85,
    "building": 0.12, "wall": 0.0, "living": 0.20, "light": 0.0,
}
UNKNOWN = (0.04, 0.18)


def up(a, k):  # the value k px above
    return np.concatenate([np.repeat(a[:1], k, 0), a[:-k]], 0)


def ramp(a, lo, hi):
    return np.clip((a - lo) / (hi - lo), 0, 1)


def build(layers, seed=3):
    lum, near, classes = layers["lum"], layers["near"], layers["classes"]
    sn = nd.gaussian_filter(near, 1.5)

    # the top of something nearer than what is behind it
    ledge = np.max([ramp(sn - up(sn, k), 0.02, 0.12) * w for k, w in ((3, 1.0), (7, 0.9), (14, 0.7))], 0)
    ledge = nd.gaussian_filter(ledge, (1.0, 2.5))
    # a surface that comes closer downwards faces the sky: ground, slopes, roofs
    soft = nd.gaussian_filter(near, 6)
    level = ramp(soft - up(soft, 16), 0.008, 0.05)
    shelter = np.max([ramp(up(sn, k) - sn, 0.03, 0.15) * w for k, w in ((4, 1.0), (9, 0.9), (18, 0.7))], 0)
    shelter = nd.gaussian_filter(shelter, 1.5)
    # is there anything at all: a black backdrop is not a surface
    surface = np.maximum(ramp(nd.gaussian_filter(lum, 3), 0.025, 0.09), ramp(near, 0.3, 0.6))

    dust = np.zeros((H, W), np.float32)
    ledgeGain = np.zeros((H, W), np.float32)
    known = np.zeros((H, W), np.float32)
    for name, mask in classes.items():
        d, g = CATCH[name]
        dust += mask * d
        ledgeGain += mask * g * np.maximum(ledge, LEVEL.get(name, 0.5) * level)
        known += mask
    rest = np.clip(1 - known, 0, 1)
    dust += rest * UNKNOWN[0]
    ledgeGain += rest * UNKNOWN[1] * np.maximum(ledge, 0.35 * level)

    rng = np.random.default_rng(seed)

    def noise(s):
        n = nd.gaussian_filter(rng.random((H, W)).astype(np.float32), s)
        return (n - n.mean()) / n.std()

    clump = np.clip(1 + 0.2 * noise(10) + 0.16 * noise(4), 0.4, 1.6)
    water = nd.gaussian_filter(classes.get("water", 0), 2.5)
    sky = nd.gaussian_filter(classes.get("sky", 0), 2.5)
    rate = surface * (dust * (0.6 + 0.4 * near) + ledgeGain) * (1 - 0.6 * shelter) * clump
    rate *= 1 - np.clip(sky * 2.0, 0, 1)
    rate *= 1 - np.clip(water * 2.5, 0, 1)
    if layers.get("abstract"):
        rate = np.zeros_like(rate)
    return {"rate": np.clip(rate, 0, 1), "shade": np.clip(shelter, 0, 1), "grain": noise(0.6), "noise": noise(1.6)}
