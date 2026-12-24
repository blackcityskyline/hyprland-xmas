"""What the plugin will draw from the map at a given amount of fallen snow."""
import numpy as np
from PIL import Image
from scipy import ndimage as nd

from rules import ramp, up

SNOW = np.array([236, 242, 252], np.float32) / 255
SHADE = np.array([96, 122, 166], np.float32) / 255


def render(layers, snow, amount):
    photo, lum, near = layers["photo"], layers["lum"], layers["near"]
    depth = amount * snow["rate"]
    # fine structure of the picture: snow catches on what sticks out first
    fine = np.clip((lum - nd.gaussian_filter(lum, 2.0)) * 8, -1, 1)
    top = ramp(lum - up(nd.gaussian_filter(lum, 0.6), 2), 0.0, 0.08)

    dust = ramp(depth * 2.4 + top * 0.9 + snow["grain"] * 0.22 - 0.85, 0, 0.6) * ramp(depth, 0, 0.08)
    mass = nd.gaussian_filter(np.maximum(depth - 0.20, 0), 2.0)
    pack = ramp(mass * 6 + fine * 0.2 + snow["noise"] * 0.025 - 0.1, 0, 0.7) * ramp(mass, 0, 0.04)
    alpha = np.clip(np.maximum(dust * (0.5 + 0.3 * ramp(depth, 0, 0.5)), pack * 0.97), 0, 0.97)

    inside = pack > 0.5
    puff = np.sqrt(np.clip(nd.distance_transform_edt(inside) / 12, 0, 1))
    h = nd.gaussian_filter(puff * 9 + mass * 8 + snow["noise"] * pack * 0.3, 1.5)
    gy, gx = np.gradient(h)
    n = np.stack([-gx * 1.15, -gy * 1.15, np.ones_like(h)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    lit = np.clip(n @ np.array([-0.32, -0.76, 0.56]), 0, 1)
    thin = 1 - nd.gaussian_filter(pack, 2)
    tone = np.clip(0.2 + lit * 0.8 - 0.35 * nd.gaussian_filter(snow["shade"], 3) + fine * (0.08 + 0.2 * thin), 0, 1)
    rgb = SHADE + (SNOW - SHADE) * tone[..., None]
    # the light of the scene, and dusk for what is far
    amb = nd.gaussian_filter(photo, (24, 24, 0))
    al = (amb @ np.array([0.299, 0.587, 0.114], np.float32))[..., None]
    rgb *= np.clip(amb / np.maximum(al, 0.12), 0.8, 1.22) ** 0.5
    rgb *= (0.62 + 0.45 * ramp(nd.gaussian_filter(lum, 12), 0.0, 0.5))[..., None]
    rgb *= (0.78 + 0.22 * nd.gaussian_filter(near, 4))[..., None]

    cast = np.clip(nd.gaussian_filter(up(pack, 6), 3) - pack, 0, 1)
    under = photo * (1 - 0.45 * cast)[..., None]
    out = under * (1 - alpha[..., None]) + np.clip(rgb, 0, 1) * alpha[..., None]
    return Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8))
