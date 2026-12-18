"""Fresh event-level R2 winter evaluation, never a source of training crops.

Supply the seed only AFTER the native detector, weights and this file are
frozen. This file uses the R1 Replay data structure and BGRA packing, not
its image generators. There is no CLI default or embedded test seed.
Consecutive episodes share a scene; do not interpret them as i.i.d. trials.
"""
from __future__ import annotations

import random
from typing import Iterator

import numpy as np
from PIL import Image, ImageDraw

from .pickup_synthetic import Replay, bgra

SHARED = ("chest", "investigate", "oculus")
ADDED = ("wingdrop", "button", "blueprint", "mora", "spincrystal")
# Illustrative color *families*, not measured colors or claims about game assets.
COLORS = {
    "warm": (237, 178, 48), "cream": (229, 232, 233), "ice": (93, 196, 231),
    "purple": (174, 111, 222), "blue": (90, 150, 222), "rose": (223, 119, 158),
    "teal": (58, 196, 186),
}
GLYPHS = {
    "chest": ("warm",), "investigate": ("cream",), "wingdrop": ("purple", "teal"),
    "button": ("rose", "warm", "cream"), "blueprint": ("blue", "cream"),
    "mora": ("cream", "warm"), "spincrystal": ("warm", "cream"),
}
REWARDS = {
    "chest": ("warm", "warm", "ice"), "investigate": ("warm",), "oculus": ("ice", "blue"),
    "wingdrop": ("purple", "teal"), "button": ("rose", "warm"), "blueprint": ("ice", "blue"),
    "mora": ("warm",), "spincrystal": ("warm", "purple"),
}


def _tone(rng, name, spread=12):
    shift = rng.randint(-spread, spread)
    return tuple(min(255, max(0, c + shift + rng.randint(-5, 5))) for c in COLORS[name])


def _snow(rng, w, h, tint):
    """A gradient snow field under translucent HUD glass; no external textures."""
    randomizer = np.random.default_rng(rng.getrandbits(63))
    y, x = np.ogrid[:h, :w]
    value = (rng.randint(176, 213) + (x/w-.5)*rng.uniform(-47, 47)
             + 10 * np.cos((x + y) / 24) + randomizer.normal(0, 5, (h, w)))
    rgb = value[:, :, None] + [0, 8, 16]
    rgb = rgb*(1-tint) + np.array([17, 27, 48])*tint
    return Image.fromarray(np.rint(rgb).clip(0, 255).astype(np.uint8))


def _star(image, x, y, color, radius):
    im = image.copy()
    d = ImageDraw.Draw(im)
    d.ellipse((x-radius-2, y-radius-2, x+radius+2, y+radius+2), fill=(70, 104, 147))
    d.line((x-radius, y, x+radius, y), fill=color)
    d.line((x, y-radius, x, y+radius), fill=color)
    d.polygon([(x-2, y), (x, y-2), (x+2, y), (x, y+2)], fill=color)
    return im


def _prompt(rng, image, kind, slot):
    """Bright F key followed by a glyph, or a nuisance with the same key."""
    x, y, s = slot
    im = image.copy()
    d = ImageDraw.Draw(im)
    dark = (37, 46, 59)
    d.rectangle((x, y, x+s-1, y+s-1), fill=_tone(rng, "cream"))
    d.line((x+3*s//10, y+7*s//10, x+3*s//10, y+3*s//10,
            x+7*s//10, y+3*s//10), fill=dark, width=2)
    d.line((x+3*s//10, y+s//2, x+6*s//10, y+s//2), fill=dark, width=2)
    x += s + 5
    cx, cy = x+s//2, y+s//2
    m = rng.randint(1, max(2, s//6))
    box = (x+m, y+m, x+s-1-m, y+s-1-m)
    if kind == "flower":
        d.line((cx, cy, cx, y+s-1), fill=(66, 170, 69), width=3)
        d.polygon([(cx, cy+4), (x+1, cy+2), (x+3, y+s-3), (cx, y+s-1)], fill=(86, 178, 54))
        for u, v in ((-3, 0), (3, 0), (0, -4)):
            d.ellipse((cx+u-3, cy+v-3, cx+u+3, cy+v+3), fill=(223, 96, 154))
        d.ellipse((cx-2, cy-2, cx+2, cy+2), fill=_tone(rng, "warm"))
    elif kind == "npc":
        d.ellipse((cx-4, y+m, cx+4, cy), fill=_tone(rng, "cream"))
        d.pieslice((box[0], cy+1, box[2], y+s+4), 180, 360, fill=_tone(rng, "cream"))
    elif kind == "ore":
        d.polygon([(box[0], cy), (cx, box[1]), (box[2], cy), (box[2]-3, box[3]),
                   (box[0]+4, box[3])], fill=(108, 120, 151))
        d.line((cx, box[1], box[2], cy), fill=_tone(rng, "cream"), width=2)
    else:
        fill = _tone(rng, rng.choice(GLYPHS[kind]))
        if kind == "chest":
            d.rounded_rectangle(box, radius=3, fill=fill)
            d.line((box[0], cy, box[2], cy), fill=dark, width=2)
            d.rectangle((cx-1, cy-2, cx+1, cy+2), fill=(249, 230, 178))
        elif kind in ("mora", "button", "spincrystal"):
            d.ellipse(box, fill=fill)
            d.ellipse((cx-2, cy-2, cx+2, cy+2), fill=dark)
        elif kind == "wingdrop":
            d.polygon([(cx, box[1]), (box[2], cy+2), (cx+3, box[3]),
                       (cx-3, box[3]), (box[0], cy+2)], fill=fill)
        else:
            d.rounded_rectangle(box, radius=2, fill=fill)
            if rng.random() < .65:
                d.line((box[0]+3, cy, box[2]-3, cy), fill=dark, width=2)
    return im


def _reward(rng, kind, text_only=False):
    h = rng.choice((18, 21, 25, 28))
    strip = Image.new("RGBA", (245, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(strip)
    text = _tone(rng, "cream", 16)
    if not text_only:
        x = rng.randint(8, 51)
        fill = _tone(rng, rng.choice(REWARDS[kind]), 14)
        if kind in ("mora", "button", "spincrystal"):
            d.ellipse((x, 0, x+h-1, h-1), fill=fill)
            d.ellipse((x+4, 4, x+h-5, h-5), outline=text, width=1)
        elif kind in ("oculus", "wingdrop"):
            d.polygon([(x+h//2, 0), (x+h-1, h//2), (x+h//2, h-1),
                       (x, h//2)], fill=fill)
            d.line((x+h//2, h//4, x+h//2, h*3//4), fill=text, width=2)
        else:
            d.rounded_rectangle((x, 1, x+h-1, h-2), radius=3, fill=fill)
    x = rng.randint(88, 105)
    # Stylized letter-like strokes, not a font or a label.
    for _ in range(rng.randint(5, 10)):
        top, bottom = rng.randint(2, 5), h-rng.randint(2, 5)
        d.line((x, bottom, x, top, x+6, top), fill=text, width=2)
        d.line((x+1, h//2, x+7, h//2), fill=text, width=2)
        if rng.random() > .45:
            d.line((x+7, top, x+7, bottom), fill=text, width=2)
        x += rng.randint(10, 14)
    return strip


def _panel(bg, *entries):
    out = bg.copy()
    for glyph, y in entries:
        out.paste(glyph, (0, y), glyph)
    return out


def _bytes(*images):
    return b"".join(bgra(np.asarray(image)) for image in images)


def winter_replays(seed: int, variants: int = 24) -> Iterator[Replay]:
    """8 Hz, packed 240² map / 300×120 prompt / 300×200 loot BGRA.

    Each variant contributes one positive, one shifted old-row, one pure-text
    or missing reward, and one semantically wrong prompt/star. The caller
    resets the detector for every sequence. No synthesized controller input.
    """
    if type(seed) is not int or type(variants) is not int or not 1 <= variants <= 1024:
        raise ValueError("Supply an integer seed and 1..1024 variants")
    rng = random.Random(seed)
    for target in SHARED + ADDED:
        for i in range(variants):
            terrain = _snow(rng, 240, 240, rng.uniform(.03, .28))
            prompt = _snow(rng, 300, 120, rng.uniform(.53, .89))
            loot = _snow(rng, 300, 200, rng.uniform(.48, .89))
            mx = rng.choice((62, 74, 154, 173))
            my = rng.randint(69, 171)
            slot = (rng.choice((9, 15, 21)), rng.choice((9, 15, 33, 51)), rng.choice((16, 20, 24, 28)))
            if target == "oculus" or (target == "wingdrop" and i % 2):
                radius = rng.choice((4, 5))
                color = _tone(rng, "cream")
                active = (_star(terrain, mx+rng.randint(-3, 3), my+rng.randint(-3, 3), color, radius), prompt)
                decoy = (_star(terrain, mx+30, my+15, color, radius), prompt)
                wrong = "unrelated_star"
            else:
                active = (terrain, _prompt(rng, prompt, target, slot))
                wrong = ("flower", "npc", "ore")[i % 3]
                decoy = (terrain, _prompt(rng, prompt, wrong, slot))
            old = _reward(rng, target)
            fresh = _reward(rng, target)
            previous = _panel(loot, (old, 23))
            scroll = _panel(loot, (old, 37))
            with_new = _panel(loot, (old, 37), (fresh, rng.randint(92, 155)))
            only_new = _panel(loot, (fresh, rng.randint(51, 137)))
            text = _panel(loot, (_reward(rng, target, text_only=True), 115))
            before, after = (previous, with_new) if i % 2 else (loot, only_new)

            def episode(tag, expected, armed, baseline, new, gap):
                pre = _bytes(*armed, baseline)
                missing = _bytes(terrain, prompt, baseline)
                post = _bytes(terrain, prompt, new)
                return Replay(f"{i:03d}/{target}/{tag}", target, mx, my, expected,
                              (pre,) * 3 + (missing,) * gap + (post,) * 3)

            gap = rng.randrange(4)
            yield episode("fresh_behind_old" if i % 2 else "fresh", True, active, before, after, gap)
            yield episode("old_scroll", False, active, previous, scroll, gap)
            yield episode("text_only" if i % 2 else "no_reward", False, active, loot, text if i % 2 else loot, gap)
            yield episode(wrong, False, decoy, before, after, gap)
