"""Turns the supplied logos into face-ready PNGs (transparent, colours for a
dark dial): si.png, type_r.png, spoon.png next to this script."""
import os

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))


def save(rgba, name):
    img = Image.fromarray(rgba.astype(np.uint8), "RGBA")
    img.crop(img.getbbox()).save(os.path.join(HERE, name))


# Spoon: black print on white -> white print
a = np.asarray(Image.open(os.path.join(HERE, "source_spoon.png")).convert("L"), np.float32)
alpha = np.clip((255 - a) * 1.2, 0, 255)
save(np.dstack([np.full_like(a, 240)] * 3 + [alpha]), "spoon.png")

# Si: red print -> the same red, a touch brighter for a black face
src = np.asarray(Image.open(os.path.join(HERE, "source_si.png")).convert("RGBA"), np.float32)
# the red print is where red stands well above green, whatever the background
alpha = src[..., 3] * np.clip((src[..., 0] - src[..., 1]) / (165 - 42), 0, 1)
save(np.dstack([np.full_like(alpha, 214), np.full_like(alpha, 40), np.full_like(alpha, 50), alpha]), "si.png")

# Type R: black outlines become white, the red stays
rgba = np.asarray(Image.open(os.path.join(HERE, "source_type_r.png")).convert("RGBA"), np.float32)
red = (rgba[..., 0] > 120) & (rgba[..., 1] < 100)
out = rgba.copy()
out[..., :3] = np.where(red[..., None], [232, 24, 30], [240, 240, 236])
save(out, "type_r.png")
print("logos ready")
