"""Stage 2: the same physics for every wallpaper -> the snow map.

rate    how fast a pixel collects snow (0 = never)
shade   what lies under something nearer, for lighting and shelter
"""
import numpy as np
from scipy import ndimage as nd

from analyze import H, W

# material -> (dusting on any face, gain on ledges and level ground)
CATCH = {
    "sky": (0.0, 0.0), "water": (0.0, 0.0), "ground": (0.55, 0.45), "vegetation": (0.34, 0.75),
    "rock": (0.24, 0.70), "structure": (0.05, 0.85), "living": (0.10, 0.30), "light": (0.30, 0.55),
}
UNKNOWN = (0.20, 0.70)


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
    gain = np.zeros((H, W), np.float32)
    known = np.zeros((H, W), np.float32)
    for name, mask in classes.items():
        d, g = CATCH[name]
        dust += mask * d
        gain += mask * g
        known += mask
    rest = np.clip(1 - known, 0, 1)
    dust += rest * UNKNOWN[0]
    gain += rest * UNKNOWN[1]

    rng = np.random.default_rng(seed)

    def noise(s):
        n = nd.gaussian_filter(rng.random((H, W)).astype(np.float32), s)
        return (n - n.mean()) / n.std()

    clump = np.clip(1 + 0.2 * noise(10) + 0.16 * noise(4), 0.4, 1.6)
    rate = surface * (dust * (0.6 + 0.4 * near) + gain * np.maximum(ledge, 0.8 * level)) * (1 - 0.6 * shelter) * clump
    rate *= 1 - classes.get("sky", 0)
    return {"rate": np.clip(rate, 0, 1), "shade": np.clip(shelter, 0, 1), "grain": noise(0.6), "noise": noise(1.6)}
