"""Seeded, original RGB HUD drawings and temporal BGRA fixtures.

These deliberately simple drawings are not screenshots. They exercise a
specific crop contract, not game recognition. The labels never enter pixels
as text or extra channels. The small glyphs are strokes, not a game font.
"""
from __future__ import annotations

from dataclasses import dataclass
import random
from typing import Iterator

import numpy as np
from PIL import Image, ImageDraw

KINDS = ("chest", "oculus", "investigate")
NEGATIVES = ("flower", "ore", "npc", "bright_noise")
HEADS = ("interaction", "loot")
# An oculus is armed by a spatially gated minimap star, never a prompt glyph.
POSITIVES = {"interaction": ("chest", "investigate"), "loot": KINDS}
SIZES = (16, 20, 24, 32)  # 28 is reserved for the held-out family.
FRAME_SIZE = (240 * 240 + 300 * 120 + 300 * 200) * 4


def bgra(rgb: np.ndarray) -> bytes:
    """The native probe accepts packed B, G, R, A (no stride padding)."""
    out = np.empty((*rgb.shape[:2], 4), np.uint8)
    out[:, :, :3] = rgb[:, :, ::-1]
    out[:, :, 3] = 255
    return out.tobytes()


def _colors(r: random.Random):
    base = r.randint(12, 91)
    bg = (base, base + r.randint(-10, 12), base + r.randint(-9, 23))
    w = r.randint(203, 251)
    white = (w, w + r.randint(-4, 4), w + r.randint(-9, 4))
    gold = (r.randint(212, 255), r.randint(134, 205), r.randint(24, 90))
    cyan = (r.randint(46, 135), r.randint(158, 230), r.randint(180, 255))
    return bg, white, gold, cyan


def _glyph(r, s, kind, colors, out_of_family, reward=False):
    """Render one icon; holdout changes silhouette, not just random seeds."""
    bg, white, gold, cyan = colors
    im = Image.new("RGB", (s, s), bg)
    d = ImageDraw.Draw(im)
    m = r.randint(0, max(1, s // 7))
    a, b, c = m, s - m - 1, s // 2
    stroke = max(1, s // 9)
    if kind == "chest":
        if reward and r.random() < .58:
            d.ellipse((a, a, b, b), gold)
            if out_of_family or r.random() < .4:
                d.ellipse((a+stroke, a+stroke, b-stroke, b-stroke), outline=white, width=stroke)
        elif out_of_family:
            d.polygon([(a, b), (a, c-stroke), (a+2*stroke, a),
                       (b-2*stroke, a), (b, c-stroke), (b, b)], gold)
            d.line((a, c, b, c), bg, width=stroke)
            d.rectangle((c-stroke, c-stroke, c+stroke, c+stroke), white)
        elif r.random() < .3:
            d.rectangle((a, a, b, b), gold)
        else:
            d.rounded_rectangle((a, a+stroke, b, b), radius=stroke, fill=gold)
            d.line((a, c, b, c), bg, width=stroke)
            d.rectangle((c-stroke, c-stroke, c+stroke, c+2*stroke), white)
    elif kind == "investigate":
        ink = gold if reward else white
        if out_of_family:
            # A rotated paper tag with two dark engraved strokes.
            d.polygon([(a, a+stroke), (b-2*stroke, a), (b, b-stroke), (a+2*stroke, b)], ink)
            d.line((a+2*stroke, c, b-2*stroke, c-stroke), bg, width=stroke)
            d.line((a+2*stroke, c+2*stroke, b-2*stroke, c+stroke), bg, width=stroke)
        elif r.random() < .48:
            d.rounded_rectangle((a, a, b, b), stroke, fill=ink)
            if r.random() < .65:
                d.line((a+stroke, c, b-stroke, c), bg, width=stroke)
        else:
            d.ellipse((a, a, b-stroke, b-stroke), ink)
            d.ellipse((a+2*stroke, a+2*stroke, b-3*stroke, b-3*stroke), bg)
            d.line((c+stroke, c+stroke, b, b), ink, width=stroke+1)
    elif kind == "oculus" and reward:
        if out_of_family:
            d.polygon([(a, c), (a+stroke, a+stroke), (c, a), (b, a+2*stroke),
                       (b-stroke, b-stroke), (c, b)], cyan)
        elif r.random() < .5:
            d.ellipse((a, a, b, b), cyan)
        else:
            d.polygon([(c, a), (b, c), (c, b), (a, c)], cyan)
        d.line((c, a+2*stroke, c, b-2*stroke), white, width=stroke)
        d.line((a+2*stroke, c, b-2*stroke, c), white, width=stroke)
    elif kind == "flower":
        petal = r.choice(((239, 130, 193), (173, 115, 240), (230, 95, 78), gold))
        leaf = (59, 192, 84)
        d.line((c, c, c, b), leaf, width=stroke)
        d.polygon([(c, b), (a, b-stroke), (a, c+stroke)], leaf)
        rad = max(2, s//6)
        petals = [(c, a+rad), (c-2*stroke, c), (c+2*stroke, c)]
        if out_of_family:
            petals += [(c+2*stroke, a+rad), (c-2*stroke, a+rad)]
        for x, y in petals:
            d.ellipse((x-rad, y-rad, x+rad, y+rad), petal)
        d.ellipse((c-stroke, c-stroke, c+stroke, c+stroke), gold)
    elif kind == "ore":
        shade = r.choice((cyan, (82, 138, 198), (128, 126, 162), (174, 147, 172)))
        d.polygon([(a, b), (a+stroke, c), (c, a), (b, c), (b-stroke, b)], shade)
        d.polygon([(a, b), (c-stroke, c), (c, a), (c+stroke, b)], (126, 128, 139))
        d.line((c, a, b, c), white, width=stroke)
        if out_of_family:
            d.polygon([(c, b), (b-stroke, a), (b, c)], (99, 92, 180))
    elif kind == "npc":
        if out_of_family or r.random() < .45:
            d.ellipse((c-2*stroke, a, c+2*stroke, c), white)
            d.pieslice((a, c, b, b+3*stroke), 180, 360, white)
        else:
            d.rounded_rectangle((a, a+stroke, b, b-2*stroke), 2*stroke, fill=white)
            d.polygon([(c, b-3*stroke), (a+stroke, b), (a+stroke, b-3*stroke)], white)
            for x in (c-2*stroke, c, c+2*stroke):
                d.rectangle((x-stroke//2, c-stroke, x+stroke//2, c), bg)
    elif kind == "bright_noise":
        # Include both glare and misleading compact highlights (not just empty backgrounds).
        mode = r.randrange(8)
        if mode == 1:
            d.rectangle((a, a, b, c), r.choice((white, gold)))
        elif mode == 2:
            d.rectangle((a, a, c, b), r.choice((white, gold)))
            d.rectangle((c, a, b, c), (254, 85, 122))
        elif mode >= 6:
            # Dense alternating white/gold highlights can saturate every ink band.
            step = r.choice((2, 2, 3))
            for y in range(0, s, step):
                for x in range(0, s, step):
                    d.point((x, y), gold)
                    d.point((x+1, y+1), white)
        elif mode >= 3:
            for _ in range(r.randint(s, 3*s)):
                x, y = r.randrange(s), r.randrange(s)
                d.line((x, y, x+stroke, y+stroke), fill=r.choice((white, gold, cyan, bg)))
        if out_of_family:
            d.line((0, b, b, 0), white, width=stroke)
    else:
        raise ValueError(f"invalid {kind} glyph")
    return im


def _word(d, r, x, top, w, h, color, out_of_family):
    """Short clusters of bright strokes with randomized line length and spacing."""
    end = min(245, x + w)
    stroke = max(1, h // 6)
    while x + 2*stroke < end:
        right = min(end-1, x + r.randint(2*stroke, 4*stroke))
        d.line((x, top, x, top+h-1), color, width=stroke)
        y = top + r.choice((0, h//3, h//2, h-1))
        d.line((x, y, right, y), color, width=stroke)
        if out_of_family:
            d.line((x, top+h-1, right, top), color, width=stroke)
        elif r.random() < .7:
            d.line((right, top, right, top+h-1), color, width=stroke)
        x = right + r.randint(1, 3) + stroke


def crop_image(head: str, kind: str, seed: int, *, held_out: bool = False) -> np.ndarray:
    """One RGB square prompt icon or 245 × H reward row; no hand-entered features."""
    if head not in HEADS or kind not in POSITIVES[head] + NEGATIVES:
        raise ValueError(f"invalid {head} / {kind}")
    r = random.Random(seed)
    colors = _colors(r)
    bg, white, gold, cyan = colors
    if head == "interaction":
        s = 28 if held_out else r.choice(SIZES)
        im = _glyph(r, s, kind, colors, held_out)
    else:
        h = r.choice((17, 25, 29)) if held_out else r.choice((12, 16, 20, 22, 24, 26, 30, 34))
        im = Image.new("RGB", (245, h), bg)
        d = ImageDraw.Draw(im)
        s = h if r.random() < .7 else max(12, h-4)
        x = r.randint(7, 80-s)
        im.paste(_glyph(r, s, kind, colors, held_out, reward=True), (x, (h-s)//2))
        if kind == "bright_noise":
            # Text-less highlights, subtitles, and overexposed blocks.
            mode = r.randrange(4)
            if mode == 0:
                d.rectangle((r.randint(5, 60), 0, 81, h-1), gold)
            elif mode == 1:
                d.rectangle((90, 0, r.randint(190, 241), h-1), white)
            elif mode == 2:
                for _ in range(25):
                    x0, y0 = r.randrange(242), r.randrange(h-2)
                    d.rectangle((x0, y0, x0+3, y0+2), r.choice((white, gold, cyan)))
            else:
                _word(d, r, 90, 1, 135, h-2, white, held_out)
        elif kind == "npc":
            _word(d, r, 87, 1, 154, h-2, white, held_out)
        elif kind == "flower" or kind == "ore":
            # Real distractors can have loot text, not only dark blank rows.
            _word(d, r, r.randint(87, 105), 2, r.randint(35, 107), h-4, white, held_out)
        elif not held_out and r.random() < .24:
            # Rectangular calibration blocks also occur in the original smoke test.
            d.rectangle((x, 0, min(84, x+h+5), h-1), cyan if kind == "oculus" else gold)
            left = r.randint(86, 103)
            d.rectangle((left, 0, left+r.randint(23, 44), h-1), white)
        else:
            margin = r.randint(1, max(1, h//5))
            _word(d, r, r.randint(86, 109), margin, r.randint(60, 128), h-2*margin, white, held_out)
    array = np.asarray(im, dtype=np.int16)
    gen = np.random.default_rng(seed)
    amplitude = r.randint(7, 18) if held_out else r.randint(1, 13)
    array += gen.integers(-amplitude, amplitude+1, array.shape, dtype=np.int16)
    # Larger held-out gradients model a change of exposure across the ROI.
    slope = r.randint(-23, 23) if held_out else r.randint(-10, 10)
    array += np.linspace(0, slope, array.shape[1], dtype=np.int16)[None, :, None]
    return array.clip(0, 255).astype(np.uint8)


@dataclass(frozen=True)
class Replay:
    name: str
    kind: str
    mx: int
    my: int
    expected: bool
    frames: tuple[bytes, ...]


def replay_cases(seed: int = 72433, variants: int = 4) -> Iterator[Replay]:
    """Operational fixtures at 8 Hz, independent from training and threshold selection.

    Fresh detector per case. For oculi, (mx,my) is the projected target
    position on a 240x240 minimap, not the screen or a world pixel coordinate.
    """
    r = random.Random(seed)
    for i in range(variants):
        bg = (r.randint(8, 30), r.randint(12, 36), r.randint(25, 54))
        white = (r.randint(228, 250), 239, 235)
        gold = (r.randint(222, 244), r.randint(155, 185), r.randint(24, 58))
        cyan = (92, 192, 232)
        mx, my = r.choice((156, 164, 172)), r.choice((84, 96, 108))
        maps = np.full((240, 240, 3), bg, np.uint8)
        prompts = np.full((120, 300, 3), bg, np.uint8)
        blank = np.full((200, 300, 3), bg, np.uint8)
        map0, prompt0 = bgra(maps), bgra(prompts)

        def star(x, y):
            frame = maps.copy()
            frame[y-4:y+5, x] = white
            frame[y, x-4:x+5] = white
            return bgra(frame)

        def prompt(kind):
            image = prompts.copy()
            image[9:29, 9:29] = white
            for u, v in ((6, 6), (6, 10), (6, 14), (10, 6), (10, 10)):
                image[9+v, 9+u] = bg
            icon = image[9:29, 34:54]
            if kind in ("chest", "investigate"):
                icon[:] = gold if kind == "chest" else white
            elif kind == "flower":
                icon[:] = (82, 175, 98)
                icon[4:14, 4:14] = (244, 111, 176)
            elif kind == "ore":
                icon[:] = (89, 130, 176)
                icon[:8, :8] = gold
            elif kind == "npc":
                icon[4:11, 2:17] = white
                icon[7:9, 5:15:3] = bg
            elif kind == "bright_noise":
                icon[::2, ::2] = gold
                icon[1::2, 1::2] = white
            return bgra(image)

        def row(y, elemental=False, prior=None, unrelated=False):
            image = blank.copy() if prior is None else prior.copy()
            if unrelated:
                # Chat text with a compact white badge, not a reward icon.
                image[y:y+17, 13:31] = white
                image[y:y+18, 99:215:4] = white
            else:
                image[y:y+26, 10:45] = cyan if elemental else gold
                image[y:y+26, 91:120] = white
            return image

        y = r.randrange(26, 56)
        old = row(y)
        empty = bgra(blank)
        old_bytes = bgra(old)
        for kind in KINDS:
            is_eye = kind == "oculus"
            on = (star(mx, my), prompt0) if is_eye else (map0, prompt(kind))
            off = (map0, prompt0)
            fresh = bgra(row(y+72, elemental=is_eye))

            def case(label, expected, before=empty, after=fresh, active=on, *, late=False):
                armed = b"".join((*active, before))
                changed = b"".join((*off, after))
                frames = (armed, armed, armed)
                if late:
                    frames += (b"".join((*off, before)),)
                frames += (changed, changed, changed)
                return Replay(f"{i:02d}/{kind}/{label}", kind, mx, my, expected, frames)

            yield case("new", True, late=bool(i % 2))
            # Preserve a legacy row but add a distinct new one below it.
            yield case("new_behind_old", True, old_bytes,
                       bgra(row(y+72, elemental=is_eye, prior=old)))
            yield case("no_reward", False, after=empty)
            yield case("persistent", False, old_bytes, old_bytes)
            yield case("shifted", False, old_bytes, bgra(row(y+12)))
            yield case("unrelated_line", False, after=bgra(row(y+54, unrelated=True)))
            if is_eye:
                yield case("wrong_star", False, active=(star(68, 122), prompt0))
            else:
                opposite = "investigate" if kind == "chest" else "chest"
                yield case("wrong_kind", False, active=(map0, prompt(opposite)))
                for decoy in NEGATIVES:
                    yield case(decoy, False, active=(map0, prompt(decoy)))


def challenge_replays(seed: int, n: int = 24) -> Iterator[Replay]:
    """Separate procedurally drawn temporal challenge, not the block regression.

    Distractor prompts sometimes coincide with an unrelated *valid* reward
    line. A fresh detector is created for each sequence by the caller.
    """
    if __package__:
        from .pickup_challenge import challenge_image
    else:
        from pickup_challenge import challenge_image
    rng = random.Random(seed)
    bg = (29, 37, 47)
    for kind in KINDS + NEGATIVES:
        for serial in range(n):
            expected = kind in KINDS
            target = kind if expected else ("chest" if serial % 2 else "investigate")
            mx, my = rng.choice((60, 78, 158, 170)), rng.choice((78, 90, 144))
            mm = np.full((240, 240, 3), bg, np.uint8)
            prompt = np.full((120, 300, 3), bg, np.uint8)
            loot = np.full((200, 300, 3), bg, np.uint8)
            blank = bgra(mm) + bgra(prompt)
            if target == "oculus":
                mm[my-4:my+5, mx] = 242
                mm[my, mx-4:mx+5] = 242
            else:
                prompt[9:29, 9:29] = 240
                for dx, dy in ((6, 6), (6, 10), (6, 14), (10, 6), (10, 10)):
                    prompt[9+dy, 9+dx] = bg
                icon = challenge_image("interaction", kind, rng.getrandbits(63))
                prompt[9:29, 34:54] = Image.fromarray(icon).resize((20, 20), Image.Resampling.BILINEAR)
            armed = bgra(mm) + bgra(prompt) + bgra(loot)
            gap = blank + bgra(loot)
            reward_kind = kind if expected or serial % 3 == 0 else target
            stripe = challenge_image("loot", reward_kind, rng.getrandbits(63))
            start = rng.randint(9, 150)
            loot[start:start+len(stripe), :245] = stripe
            reward = blank + bgra(loot)
            frames = (armed,) * 3 + (gap,) * rng.randint(0, 3) + (reward,) * 3
            yield Replay(f"{serial:02d}/{kind}/challenge", target, mx, my, expected, frames)
