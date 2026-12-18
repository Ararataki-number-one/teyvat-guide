"""R2 synthetic training domain. Never reads R1 or R2 challenge images/seeds.

The four cold/rose palettes are simulated, not sampled from game footage.
An old reward is visually a valid reward; only temporal tests can label it stale.
"""
from __future__ import annotations
import random
import numpy as np
from PIL import Image, ImageDraw
if __package__:
    from .pickup_synthetic import crop_image
else:
    from pickup_synthetic import crop_image

VALID = {
    "interaction": ("chest", "investigate", "wingdrop", "button", "blueprint", "mora", "spincrystal"),
    "loot": ("chest", "investigate", "oculus", "wingdrop", "button", "blueprint", "mora", "spincrystal"),
}
INVALID = ("flower", "npc", "ore", "bright_noise", "snow_text")
PALETTE = {
    "ice": (97, 202, 241), "teal": (35, 210, 183), "blue": (83, 160, 241),
    "violet": (182, 101, 238), "rose": (237, 124, 169), "warm": (234, 175, 51),
}
HUES = {"wingdrop": ("teal", "violet"), "button": ("warm", "rose"), "blueprint": ("ice", "blue"),
        "mora": ("warm",), "spincrystal": ("warm", "violet"), "oculus": ("ice", "blue")}


def winter_crop(head, kind, seed, held_out=False):
    if head not in VALID or kind not in VALID[head] + INVALID:
        raise ValueError(f"Unsupported R2 label: {head}/{kind}")
    rng = random.Random(seed)
    noise = np.random.default_rng(seed)
    # Use only R1's ordinary training renderer. The R1 challenge silhouettes,
    # held-out image construction and temporal fixtures are not training inputs.
    base = "chest" if kind in HUES else "bright_noise" if kind == "snow_text" else kind
    rgb = crop_image(head, base, rng.getrandbits(63)).copy()
    h, w = rgb.shape[:2]
    left = rgb[:, :min(w, 85)]
    if kind in HUES:
        tone = PALETTE[rng.choice(HUES[kind])]
        if head == "interaction" and kind in ("button", "mora", "blueprint") and rng.random() < .42:
            tone = (238, 238, 238)
        mask = (left[..., 0] > 164) & (left[..., 1] > 115) & (left[..., 2] < 141)
        left[mask] = (np.array(tone) + noise.integers(-12, 13, len(tone))).clip(0, 255)
        if kind == "wingdrop" and np.any(mask):
            ys, xs = np.nonzero(mask)
            # Notch on one side, bright central ridge.
            mid = int((int(xs.min()) + int(xs.max())) // 2)
            left[:h//3, mid:mid+2] = (34, 44, 66)
            left[h//3:2*h//3, mid:mid+1] = (229, 236, 239)
        if kind == "mora" and h >= 14 and np.any(mask):
            # A row of separate coins.
            left[h//2:h//2+1, :] = (54, 52, 45)
    if kind == "snow_text":
        rgb[:] = (88, 99, 112)
        im = Image.fromarray(rgb)
        draw = ImageDraw.Draw(im)
        for x in range(2, w-3, max(4, h//3)):
            top = rng.randint(1, max(2, h//3))
            draw.line((x, top, x, h-3, x+3, h-3), fill=(237, 237, 237), width=max(1, h//8))
        rgb = np.array(im)
    # Frosty glare through varying panel opacity, independent of class.
    if rng.random() < .52:
        r = rgb.astype(np.float32)
        surface = noise.normal(0, 4, (h, w, 1)) + np.array([210, 225, 236])
        tint = rng.uniform(.09, .54)
        if rng.random() < .09:
            tint = rng.uniform(.55, .80)
        weight = np.clip((173 - r.max(axis=2, keepdims=True)) / 80, 0, 1) * tint
        rgb = np.rint(r * (1-weight) + surface * weight).clip(0, 255).astype(np.uint8)
    im = Image.fromarray(rgb)
    if rng.random() < .55:
        icon_width = min(85, w)
        patch = im.crop((0, 0, icon_width, h))
        # Hold out oblique transforms and sampling kernels, not a subset of training images.
        angle = rng.uniform(13, 27) * rng.choice((-1, 1)) if held_out else rng.uniform(-12, 12)
        patch = patch.rotate(angle, Image.Resampling.BILINEAR, fillcolor=im.getpixel((0, 0)))
        im.paste(patch)
    if rng.random() < .52:
        scale = rng.uniform(.65, .94)
        op = Image.Resampling.BOX if held_out else Image.Resampling.BILINEAR
        im = im.resize((max(5, round(scale*w)), max(5, round(scale*h))), op)
    if head == "interaction":
        h = w = rng.choice((18, 23, 27, 31) if held_out else (16, 20, 20, 20, 24, 28, 32))
    else:
        h = max(8, h + rng.randint(-3, 2))
    im = im.resize((w, h), Image.Resampling.BICUBIC if held_out else Image.Resampling.BILINEAR)
    rgb = np.asarray(im, dtype=np.float32) * rng.uniform(.88, 1.12) + rng.uniform(-7, 8)
    rgb = np.rint(rgb + noise.normal(0, rng.uniform(.6, 6), rgb.shape)).clip(0, 255).astype(np.uint8)
    # Palette folding models an optional post-palette-check input domain. The
    # binary TGINT8 feature extractor and all parity probes still take raw RGB.
    if not held_out and rng.random() < .38:
        hi, lo = rgb.max(axis=2), rgb.min(axis=2)
        rgb[(hi > 150) & (hi-lo > 77)] = (228, 168, 52)
        rgb[(lo > 160) & (hi-lo < 49)] = (235, 235, 235)
    return rgb
