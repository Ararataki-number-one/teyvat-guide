"""R3 calibration art. No videos, replay generator, benchmark seeds or screenshot crops.

A frozen, already visible reward is not a negative *image*. The row still
looks like a genuine reward. Its age is only meaningful in a sequence; see
old_row_pairs below. Never teach a one-frame classifier to guess age.
"""
from __future__ import annotations

import math
import random

import numpy as np
from PIL import Image, ImageDraw

if __package__:
    from .pickup_winter import VALID, INVALID, winter_crop
else:
    from pickup_winter import VALID, INVALID, winter_crop

NEGATIVE = INVALID + ("pale_glare", "nameplate")
COLOURS = {
    "chest": ((232, 163, 42),),
    "oculus": ((84, 166, 225), (95, 206, 236)),
    "wingdrop": ((178, 91, 239), (42, 197, 203)),
    "button": ((236, 142, 186), (233, 163, 52)),
    "mora": ((222, 164, 54),),
    "spincrystal": ((221, 166, 48), (168, 103, 230)),
    "blueprint": ((74, 153, 236), (97, 195, 237)),
    "investigate": ((233, 169, 42),),
}


def _tone(rng, colour):
    shift = rng.randint(-18, 12)
    return tuple(max(0, min(255, c + shift + rng.randint(-6, 6))) for c in colour)


def _sky(rng, w, h):
    """A slanting blue-white reflection under a translucent grey panel."""
    shade = rng.randint(26, 150)
    y, x = np.ogrid[:h, :w]
    v = shade + 13*np.sin(5*x/w + y/h) + 24*(x/w-.5) + rng.uniform(-20, 20)*(y/h-.5)
    return np.clip(np.rint(v[:, :, None] + [0, 10, 20]), 0, 255).astype(np.uint8)


def _label(draw, rng, start, h, colour):
    x = start
    for _ in range(rng.randint(3, 11)):
        a, b = rng.randint(2, max(2, h//4)), h - rng.randint(2, max(2, h//4))
        r = x + rng.randint(5, 11)
        if r >= 242:
            break
        pen = max(1, h//10)
        draw.line((x, b, x, a, r, a), colour, width=pen)
        draw.line((x, (a+b)//2, r, (a+b)//2), colour, width=pen)
        if rng.getrandbits(1):
            draw.line((r, a, r, b), colour, width=pen)
        x = r + rng.randint(3, 8)


def _draw(head, kind, rng, held_out):
    """Vary foreground geometry, not merely the random noise seed."""
    s = rng.choice((17, 21, 25, 29) if held_out else (16, 18, 20, 24, 26, 30, 32))
    loot = head == "loot"
    w = 245 if loot else s
    image = Image.fromarray(_sky(rng, w, s))
    draw = ImageDraw.Draw(image)
    x = rng.randint(5, 82-s) if loot else 0
    white = _tone(rng, (232, 234, 236))
    dark = _tone(rng, (41, 51, 65))
    m = rng.randint(1, max(1, s//6))
    a, b, c, d = x+m, m, x+s-1-m, s-1-m
    mid, y = x+s//2, s//2
    pen = max(1, s//10)

    if kind in VALID[head]:
        tone = _tone(rng, rng.choice(COLOURS[kind]))
        if not loot and (kind == "investigate" or
                         (kind in ("button", "mora", "spincrystal", "blueprint") and rng.random() < .5)):
            tone = white
        if kind in ("button", "mora", "spincrystal"):
            draw.ellipse((a, b, c, d), fill=tone)
            pad = rng.randint(2, max(2, s//5))
            if held_out:
                draw.arc((a+pad, b+pad, c-pad, d-pad), 45, 305, fill=dark, width=pen)
            else:
                draw.ellipse((mid-pen, y-pen, mid+pen, y+pen), fill=dark)
        elif kind in ("wingdrop", "oculus"):
            low = d - pen if held_out else d
            draw.polygon(((a, y), (mid, b), (c, y+pen), (mid+2*pen, low), (mid-2*pen, d)), tone)
            draw.line((mid, b+2*pen, mid, d-2*pen), white, width=pen)
        else:
            if held_out:
                draw.polygon(((a,b+pen), (a+pen,b), (c,b), (c,d-pen), (c-pen,d), (a,d)), tone)
            else:
                draw.rounded_rectangle((a,b,c,d), radius=pen, fill=tone)
            if rng.random() < .72:
                draw.line((a+pen, y, c-pen, y), fill=dark, width=pen)
            if kind == "chest":
                draw.rectangle((mid-pen,y-pen,mid+pen,y+pen), fill=white)
    elif kind == "flower":
        leaf = _tone(rng, (71, 169, 85))
        petals = _tone(rng, rng.choice(((222, 115, 163), (175, 100, 236), (232, 173, 47))))
        draw.line((mid, y, mid, d), fill=leaf, width=pen)
        draw.polygon(((mid,d), (a,y+pen), (mid-pen,y+pen)), fill=leaf)
        n = rng.choice((4, 7) if held_out else (3, 5, 6))
        rad = max(2, s//7)
        for i in range(n):
            angle = i*math.tau/n + .3
            u, v = mid + round(rad*math.cos(angle)), y-pen + round(rad*math.sin(angle))
            draw.ellipse((u-rad,v-rad,u+rad,v+rad), fill=petals)
        draw.ellipse((mid-pen,y-2*pen,mid+pen,y), white)
    elif kind == "npc":
        # A head + shoulders, or a conversation marker with two or three holes.
        if rng.random() < .58:
            rad = rng.randint(max(2,s//7), max(2,s//4))
            draw.ellipse((mid-rad,b,mid+rad,y), fill=white)
            draw.pieslice((a,y+1,c,d+s//3), 180, 360, fill=white)
            if held_out:
                draw.line((a,d,c,d), dark, width=pen)
        else:
            draw.ellipse((a,b,c,d-pen), fill=white)
            draw.polygon(((a,d), (a+pen,y), (mid,d-2*pen)), fill=white)
            for xx in ((mid-pen,mid+pen) if held_out else (mid-2*pen,mid,mid+2*pen)):
                draw.rectangle((xx-1,y-1,xx,y+1), fill=dark)
    elif kind == "ore":
        stone = _tone(rng, rng.choice(((123,131,165), (77,138,184), (141,93,176))))
        tip = mid + (pen if held_out else 0)
        draw.polygon(((a+pen,d), (a,y), (tip,b), (c,y-pen), (c-pen,d)), fill=stone)
        draw.line((tip,b,c,y-pen), white, width=pen)
        draw.line((tip,b,mid-pen,d), dark, width=pen)
    elif kind == "nameplate":
        draw.rounded_rectangle((a,y-2*pen,c,y+2*pen), pen, fill=white)
        draw.line((a+pen,y,c-pen,y), dark, width=pen)
    elif kind == "pale_glare":
        # Full snow wash + a broken diagonal streak. Not a legitimate solid icon.
        image = Image.new("RGB", (w, s), _tone(rng, (186, 203, 221)))
        draw = ImageDraw.Draw(image)
        for _ in range(5):
            xx = rng.randint(0, w-1)
            draw.line((xx,0,xx+rng.randint(-s,s),s-1), dark, width=pen)
    else:
        for _ in range(rng.randint(2, 8)):
            xx, yy = rng.randint(a,c), rng.randint(b,d)
            draw.line((xx, yy, xx+pen, yy+2*pen), white, width=pen)
    if loot and kind not in ("bright_noise", "pale_glare"):
        _label(draw, rng, rng.randint(85, 111), s, white)
    return image


def frost_crop(head: str, kind: str, seed: int, held_out=False) -> np.ndarray:
    if head not in VALID or kind not in VALID[head] + NEGATIVE:
        raise ValueError(f"Invalid frost category {head}/{kind}")
    rng = random.Random(seed)
    if kind in VALID[head] + INVALID and rng.random() < .50:
        return winter_crop(head, kind, rng.getrandbits(63), held_out)
    image = _draw(head, kind, rng, held_out)
    if rng.random() < .44:
        kernel = Image.Resampling.BOX if held_out else Image.Resampling.BILINEAR
        w, h = image.size
        ratio = rng.uniform(.68, .95)
        image = image.resize((round(w*ratio), round(h*ratio)), kernel).resize((w,h), Image.Resampling.BICUBIC)
    arr = np.asarray(image).astype(np.float32)
    noise = np.random.default_rng(seed)
    arr *= rng.uniform(.88, 1.1)
    arr += noise.normal(0, rng.uniform(.6, 6.), arr.shape)
    if rng.random() < .2:
        lo, hi = arr.min(axis=2), arr.max(axis=2)
        solid = (hi >= 133) & (hi-lo > 65)
        pale = (lo >= 154) & (hi-lo <= 48)
        arr[:] = 31
        arr[solid], arr[pale] = (228,168,52), (235,235,235)
    return np.rint(arr).clip(0,255).astype(np.uint8)


def old_row_pairs(seed: int, count=8):
    """Temporal negatives: old loot moved/faded (not one-frame training negatives)."""
    rng = random.Random(seed)
    for i in range(count):
        kind = VALID["loot"][i % len(VALID["loot"])]
        strip = np.asarray(_draw("loot", kind, rng, False))
        scene = _sky(rng, 300, 200)
        old, drift = scene.copy(), scene.copy()
        y, step = rng.randint(7, 85), rng.randint(12, 59)
        h = len(strip)
        old[y:y+h, :245] = strip
        drift[y+step:y+step+h, :245] = np.rint(strip*rng.uniform(.91, 1.)).astype(np.uint8)
        yield kind, old, drift
