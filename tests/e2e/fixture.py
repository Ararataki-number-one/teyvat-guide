"""Generate an original test recording. No game, creator, or proprietary assets."""

from __future__ import annotations

import json
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image, ImageDraw, ImageFont

WIDTH, HEIGHT = 960, 540
SIZE, CENTER = 120, (84, 75)
FPS, N = 4, 64
COUNTER = (862, 67, 72, 28)
PROMPT = (560, 252, 150, 60)
LOOT = (28, 220, 150, 100)
MINIMAP = (24, 15, SIZE, SIZE)
REGIONS = dict(minimap=MINIMAP, counter=COUNTER, prompt=PROMPT, loot=LOOT)


def atlas(seed):
    """Multiscale, nonperiodic terrain and survey lines with mild color contrast."""
    rng = np.random.default_rng(seed)
    w, h = 640, 448
    background = np.zeros((h, w), dtype=np.float64)
    for cell, weight in [(36, .33), (13, .36), (5, .23), (2, .08)]:
        source = rng.integers(0, 256, size=(h // cell, w // cell), dtype=np.uint8)
        background += np.asarray(Image.fromarray(source).resize((w, h), Image.Resampling.BICUBIC)) * weight
    luminance = (background * 1.25 - 25).clip(30, 210).astype(np.uint8)
    out = Image.fromarray(np.stack([luminance, luminance + 9, luminance + 2], axis=2))
    draw = ImageDraw.Draw(out)
    for _ in range(750):
        x, y = int(rng.integers(w)), int(rng.integers(h))
        r = int(rng.integers(3, 16))
        value = int(rng.integers(50, 205))
        draw.arc((x-r, y-r, x+r, y+r), 15, int(rng.integers(80, 320)),
                 (value, value+8, value+4), width=2)
    for _ in range(8):
        pts = [(int(rng.integers(w)), int(rng.integers(h))) for _ in range(4)]
        draw.line(pts, fill="#e3d6b8", width=2)
    return out


def truth(f):
    if f < 20:
        return 160 + 3 * f, 168 + max(0, f - 10) * 4, 0
    if f < 24:
        return "black"
    if f < 44:
        i = f - 24
        return 432 + max(0, i - 10) * 4, 310 - 3 * i, 1
    if f < 46:
        return "white"
    i = f - 46
    return 390 - 2 * i, 116 + 2 * i, 0


def scene(f, maps):
    loc = truth(f)
    if isinstance(loc, str):
        return Image.new("RGB", (WIDTH, HEIGHT), loc)
    x, y, layer = loc
    im = Image.new("RGB", (WIDTH, HEIGHT), "#506873" if layer == 0 else "#423d54")
    d = ImageDraw.Draw(im)
    d.polygon([(0, 260), (270, 115), (645, 281), (870, 72), (960, 240), (960, 540), (0, 540)],
              fill="#2c454d" if layer == 0 else "#38344a")
    d.polygon([(0, 355), (420, 260), (755, 351), (960, 193), (960, 540), (0, 540)],
              fill="#19303b")
    d.rectangle((0, 412, WIDTH, HEIGHT), "#13212e")
    for n in range(5):
        offset = (n * 250 + 2 * x + f) % (WIDTH + 280) - 140
        d.line((offset, 420, offset + 60, 414), fill="#456471", width=2)
    tiny, text, label = [ImageFont.load_default(size=s) for s in (13, 17, 22)]
    d.text((26, 490), "TEYVATGUIDE   /   SYNTHETIC FIELD TEST", fill="#86aab7", font=text)
    d.text((788, 490), f"{f / FPS:05.2f} s", fill="#86aab7", font=text)
    d.text((389, 175), "SURVEY    /    0" + str(layer + 1), fill="#dce4dc", font=label)
    # A visible mock chest; the learner reads the UI, not this geometry.
    d.rounded_rectangle((453, 284, 507, 322), radius=6, fill="#a77840", outline="#ffdc95", width=2)
    d.line((453, 300, 507, 300), fill="#ffdc95", width=2)
    d.rectangle((477, 297, 483, 305), fill="#fdd077")
    px, py = CENTER
    mm = maps[layer].crop((x - 60, y - 60, x + 60, y + 60))
    mask = Image.new("L", mm.size)
    ImageDraw.Draw(mask).ellipse((1, 1, 119, 119), fill=255)
    im.paste(mm, MINIMAP[:2], mask)
    d.ellipse((px-60, py-60, px+60, py+60), outline="#ece2c4", width=2)
    d.polygon([(px, py-8), (px+5, py+6), (px, py+3), (px-5, py+6)], fill="white")
    # A saturated, moving map marker unrelated to the terrain.
    dot = f % 12
    d.ellipse((px+20+dot, py-14, px+24+dot, py-10), fill="#ffd200")
    n = 21 + (f >= 14) + (f >= 38)
    d.rounded_rectangle((862, 67, 933, 94), radius=4, fill="#142832")
    d.text((879, 67), f"{n:03d}", font=label, fill="#ffffff")
    if 9 <= f <= 12 or 33 <= f <= 36 or 53 <= f <= 55:
        d.rounded_rectangle((560, 266, 701, 298), radius=5, fill="#142832")
        d.rounded_rectangle((568, 270, 591, 293), radius=3, fill="#f5f2ea")
        d.text((575, 272), "F", fill="#142832", font=text)
        d.text((599, 273), "Inspect" if f < 50 else "Flower", fill="#f5f2ea", font=text)
    if 13 <= f <= 17 or 38 <= f <= 41:
        d.rounded_rectangle((28, 247, 173, 291), radius=5, fill="#142832")
        d.ellipse((37, 259, 56, 278), fill="#f9c458")
        d.text((62, 260), "Mora  +20", fill="white", font=text)
    d.text((895, 446), "TEST", fill="#799ca9", font=tiny)
    return im


def generate(out: Path, lossy=False):
    out.mkdir(parents=True, exist_ok=True)
    maps = [atlas(6401), atlas(6402)]
    for name, im in zip(("surface.png", "underground.png"), maps):
        im.save(out / name)
    codec = (["-c:v", "libx264", "-crf", "22", "-pix_fmt", "yuv420p"] if lossy
             else ["-c:v", "ffv1", "-level", "3", "-pix_fmt", "bgr0"])
    cmd = [
        "ffmpeg", "-hide_banner", "-v", "error", "-n", "-f", "rawvideo",
        "-pix_fmt", "rgb24", "-s", f"{WIDTH}x{HEIGHT}", "-r", str(FPS), "-i", "pipe:0",
        *codec, str(out / "synthetic.mkv"),
    ]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE) as proc:
        for i in range(N):
            proc.stdin.write(scene(i, maps).tobytes())
        proc.stdin.close()
        if proc.wait():
            raise RuntimeError("Fixture video encoding failed")
    (out / "synthetic.srt").write_text(
        "1\n00:00:01,000 --> 00:00:04,500\n点燃山坡上的火把，打开宝箱。\n\n"
        "2\n00:00:07,000 --> 00:00:10,000\n沿着左侧石壁，拾取神瞳。\n\n"
        "3\n00:00:12,000 --> 00:00:15,000\n路过宝箱，不要开。\n",
        encoding="utf-8"
    )
    chapters = [
        {"start_time": 0, "end_time": 6, "title": "Surface survey"},
        {"start_time": 6, "end_time": 11.5, "title": "Lower passage"},
        {"start_time": 11.5, "end_time": 16, "title": "Return"},
    ]
    (out / "chapters.json").write_text(json.dumps(chapters), encoding="utf-8")
