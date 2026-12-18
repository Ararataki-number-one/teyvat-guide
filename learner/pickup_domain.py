"""Domain randomization for the second, separately evaluated synthetic candidate.

Only calls the *ordinary* generator. Does not use evaluation seeds, its
withheld silhouettes, or a replay frame. All transforms act on RGB pixels.
"""
from __future__ import annotations

import random

import numpy as np
from PIL import Image, ImageDraw

if __package__:
    from .pickup_synthetic import crop_image
else:
    from pickup_synthetic import crop_image


def augmented(head, kind, seed):
    r = random.Random(seed)
    source = crop_image(head, kind, r.getrandbits(63))
    if r.random() < .23:
        return source
    im = Image.fromarray(source)
    w, h = im.size
    bg = tuple(r.randint(13, 69) for _ in range(3))
    # Random geometric transformations operate on the icon, not an entire line of text.
    left = im.crop((0, 0, w if head == "interaction" else 85, h))
    if head == "loot" and kind == "oculus":
        # Extra elemental hues span both sharp and poorly saturated icons.
        a = np.array(left)
        red, green, blue = a.transpose(2, 0, 1)
        mask = (red < 155) & (green >= 146) & (blue >= 163)
        hue = (r.randint(12, 145), r.randint(151, 235), r.randint(172, 250))
        a[mask] = hue
        left = Image.fromarray(a)
    if head == "interaction" and r.random() < .40:
        # Partial view, cut paper edge, small engraving or highlight.
        d = ImageDraw.Draw(left)
        shade = bg if r.random() < .82 else (214, 225, 223)
        for _ in range(r.randint(1, 3)):
            y, x = r.randrange(h//5, 4*h//5), r.randrange(2, w//3)
            d.line((x, y, w-x, y+r.randrange(-2, 3)), shade, width=max(1, h//10))
    if r.random() < .82:
        left = left.rotate(r.uniform(-24, 24), resample=Image.Resampling.BILINEAR, fillcolor=bg)
    if r.random() < .7:
        scale = r.uniform(.8, 1.16)
        dw, dh = round(left.width*scale), round(h*scale)
        shifted = Image.new("RGB", left.size, bg)
        shifted.paste(left.resize((dw, dh), Image.Resampling.BICUBIC),
                      ((left.width-dw)//2+r.randint(-2, 2), (h-dh)//2+r.randint(-2, 2)))
        left = shifted
    im.paste(left, (0, 0))
    if r.random() < .29:
        scale = r.uniform(.62, .96)
        im = im.resize((round(w*scale), round(h*scale)), Image.Resampling.BILINEAR)
        im = im.resize((w, h), Image.Resampling.BILINEAR)
    rgb = np.asarray(im).astype(np.float32)
    gain = r.uniform(.87, 1.15)
    rng = np.random.default_rng(r.getrandbits(63))
    noise = rng.normal(0, r.uniform(1.5, 11), rgb.shape)
    return (rgb*gain + noise + r.uniform(-9, 9)).clip(0, 255).round().astype(np.uint8)
