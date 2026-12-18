"""Calibratable HUD probes. Signals are candidates, not a game-state oracle."""

from __future__ import annotations

from dataclasses import dataclass
from io import BytesIO
import re
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageOps

Box = tuple[int, int, int, int]


def boxes(width: int, height: int, overrides: dict[str, str | None]) -> dict[str, Box | None]:
    """Match native defaults: a tall client vertically centers a 16:9 HUD."""
    k = min(width / 1920, height / 1080)
    tall = height * 16 > width * 9
    yoff = (height - width * 9 / 16) / 2 if tall else 0
    side = (210 if tall else 240) * k
    defaults = {
        # Starting estimates only. Check every input with the calibrate command.
        "minimap": (168 * k, (125 if tall else 150) * k + yoff, side, side),
        "counter": (width - 124 * k, 162 * k + yoff, 144 * k, 56 * k),
        "prompt": (width / 2 + 310 * k, height / 2 + 24 * k, 300 * k, 120 * k),
        "loot": (206 * k, height / 2, 300 * k, 200 * k),
    }
    result = {}
    for key, (cx, cy, w0, h0) in defaults.items():
        spec = overrides.get(key)
        if spec and spec.lower() == "off" and key != "minimap":
            result[key] = None
            continue
        if spec:
            try:
                x, y, w, h = map(int, spec.split(","))
            except ValueError as exc:
                raise ValueError(f"--{key}: expected x,y,width,height in video pixels") from exc
        else:
            w, h = min(width, round(w0)), min(height, round(h0))
            x = max(0, min(width - w, round(cx) - w // 2))
            y = max(0, min(height - h, round(cy) - h // 2))
        if min(x, y) < 0 or min(w, h) < 4 or x + w > width or y + h > height:
            raise ValueError(f"{key} ROI is outside {width}×{height} or too small")
        if key == "minimap" and (w != h or w < 32):
            raise ValueError("Use a square minimap crop of at least 32 pixels")
        result[key] = (x, y, w, h)
    return result


def crop(frame: np.ndarray, box: Box):
    x, y, w, h = box
    return frame[y:y + h, x:x + w]


def calibration_image(frame: np.ndarray, regions: dict[str, Box | None]) -> Image.Image:
    image = Image.fromarray(frame).copy()
    draw = ImageDraw.Draw(image)
    size = max(12, image.height // 54)
    font = ImageFont.load_default(size=size)
    for (name, box), color in zip(regions.items(), ("#39f5c4", "#ffc653", "#f58ad1", "#82c4ff")):
        if not box:
            continue
        x, y, w, h = box
        draw.rectangle((x, y, x + w - 1, y + h - 1), outline=color, width=max(2, size // 8))
        text = f"{name}: {x},{y},{w},{h}"
        tw = draw.textlength(text, font)
        draw.text((max(0, min(x, image.width - tw - 4)), max(0, y - size - 6)), text,
                  fill=color, font=font, stroke_width=2, stroke_fill="#101c24")
    return image


def transition(frame: np.ndarray) -> str | None:
    sample = frame[::max(1, frame.shape[0] // 72), ::max(1, frame.shape[1] // 128)]
    if (sample.max(axis=2) < 24).mean() > .93:
        return "black"
    if (sample.min(axis=2) > 234).mean() > .93:
        return "white"
    return None


def _runs(active):
    edges = np.flatnonzero(np.diff(np.r_[False, np.asarray(active, bool), False]))
    return list(zip(edges[::2], edges[1::2]))


def _trim(mask):
    iy, ix = np.nonzero(mask)
    if len(iy) == 0:
        return None
    return mask[iy.min():iy.max() + 1, ix.min():ix.max() + 1]


def _scaled(mask):
    # Compare shape and ink, not absolute text size.
    arr = Image.fromarray(mask.astype(np.uint8) * 255).resize((20, 30), Image.Resampling.BILINEAR)
    return np.asarray(arr).astype(np.float32) / 255


def _highlight(rgb):
    # A common CC/watermark palette: white or warm yellow digits.
    r, g, b = rgb.transpose(2, 0, 1)
    return ((r >= 178) & (g >= 178) & (b >= 178)) | ((r >= 214) & (g >= 161) & (b < 155))


class Glyphs:
    """Projection segmentation and normalized binary template matching; optional custom font."""

    def __init__(self, font_path: Path | None = None):
        fonts = [ImageFont.load_default(size=34)]
        for name in ("DejaVuSans-Bold.ttf", "DejaVuSans.ttf", "arialbd.ttf", "segoeuib.ttf"):
            try:
                fonts.append(ImageFont.truetype(name, size=34))
            except OSError:
                pass
        if font_path:
            fonts.append(ImageFont.truetype(str(font_path), size=34))
        templates = {}
        for token in "0123456789F":
            examples = []
            for font in fonts:
                img = Image.new("L", (72, 72))
                ImageDraw.Draw(img).text((3, 3), token, fill=255, font=font)
                sample = _trim(np.asarray(img) > 130)
                if sample is not None:
                    examples.append(_scaled(sample))
            templates[token] = np.stack(examples)
        self.templates = templates
        self.digits = np.stack([templates[k] for k in "0123456789"])

    def number(self, rgb):
        ink = _highlight(rgb)
        candidates = []
        for x0, x1 in _runs(ink.any(axis=0)):
            blob = _trim(ink[:, x0:x1])
            if blob is None:
                continue
            h, w = blob.shape
            if h < max(7, ink.shape[0] * .2) or not .15 <= w / h <= 1.2:
                continue
            distances = np.abs(self.digits - _scaled(blob)).mean(axis=(2, 3)).min(axis=1)
            first, second = np.argsort(distances)[:2]
            if distances[first] > .222 or distances[second] - distances[first] < .012:
                continue
            candidates.append((x0, x1, h, str(first)))
        if not candidates or len(candidates) > 5:
            return None
        # Isolated neighboring HUD text should not concatenate with the number.
        hmax = max(v[2] for v in candidates)
        if any(v[2] < hmax * .68 for v in candidates):
            return None
        if any(cur[0] - prev[1] > hmax * .70 for prev, cur in zip(candidates, candidates[1:])):
            return None
        return int("".join(v[3] for v in candidates))

    def keycap(self, rgb):
        """Find a light, near-square keycap containing a recognizable dark F."""
        white = rgb.min(axis=2) > 172
        # Separate the stacked slots of an interaction list.
        for y0, y1 in _runs(white.any(axis=1)):
            if y1 - y0 < 9:
                continue
            row = white[y0:y1]
            for x0, x1 in _runs(row.any(axis=0)):
                if x0 > white.shape[1] * .6:
                    break
                cap = _trim(row[:, x0:x1])
                if cap is None:
                    continue
                h, w = cap.shape
                if h < 9 or not .68 <= w / h <= 1.36 or not .52 <= cap.mean() <= .97:
                    continue
                margin = max(1, round(min(w, h) * .12))
                glyph = _trim(~cap[margin:-margin, margin:-margin])
                if glyph is None or glyph.shape[0] < h * .32:
                    continue
                error = np.abs(self.templates["F"] - _scaled(glyph)).mean(axis=(1, 2)).min()
                if error < .245:
                    return True
        return False


def reward_row(rgb):
    """Look for a warm/blue reward icon immediately followed by several white glyphs."""
    r, g, b = rgb.transpose(2, 0, 1)
    color = (((r > 210) & (g > 145) & (b < 140)) | ((r < 145) & (g > 144) & (b > 208))
             | ((r < 110) & (g > 175) & (b > 145))
             | ((r > 135) & (r < 213) & (g < 144) & (b > 197))
             | ((r > 211) & (g < 155) & (b > 143)))
    white = rgb.min(axis=2) > 182
    for y0, y1 in _runs(color.sum(axis=1) > 1):
        h = y1 - y0
        if h < 6 or h > rgb.shape[0] * .9:
            continue
        for x0, x1 in _runs(color[y0:y1].any(axis=0)):
            if x0 > rgb.shape[1] * .5 or not .45 <= (x1 - x0) / h <= 1.9:
                continue
            if color[y0:y1, x0:x1].mean() < .22:
                continue
            text = white[y0:y1, x1:min(rgb.shape[1], x1 + 14 * h)]
            if text.size and .025 < text.mean() < .65 and len(_runs(text.any(axis=0))) >= 2:
                return True
    return False


def _read_reference(path: Path | None, box: Box | None):
    if not path:
        return None
    if not box:
        raise ValueError("Cannot use a reference for a disabled ROI")
    with Image.open(path) as image:
        if image.width * image.height > 4_000_000:
            raise ValueError("HUD template too large")
        return np.asarray(image.convert("L").resize(box[2:]), dtype=np.float32)


def _matches(rgb, reference):
    gray = np.asarray(Image.fromarray(rgb).convert("L"), dtype=np.float32)
    a = gray - gray.mean()
    b = reference - reference.mean()
    denom = np.sqrt((a * a).sum() * (b * b).sum())
    return bool(denom > 0 and (a * b).sum() / denom >= .82)


def _tesseract(rgb: np.ndarray, lang: str, digits: bool):
    gray = ImageOps.autocontrast(Image.fromarray(rgb).convert("L"))
    gray = ImageOps.expand(gray.resize((gray.width * 3, gray.height * 3)), border=10, fill=0)
    buf = BytesIO()
    ImageOps.invert(gray).save(buf, "PNG")
    cmd = ["tesseract", "stdin", "stdout", "-l", lang, "--psm", "7" if digits else "6"]
    if digits:
        cmd += ["-c", "tessedit_char_whitelist=0123456789"]
    r = subprocess.run(cmd, input=buf.getvalue(), capture_output=True, timeout=8)
    if r.returncode:
        raise RuntimeError("Tesseract: " + r.stderr.decode(errors="replace")[-500:])
    return "".join(r.stdout.decode(errors="replace").split())


@dataclass(frozen=True)
class Signals:
    number: int | None
    prompt: bool
    loot: bool
    reward_text: bool = False


class HUD:
    def __init__(
        self, regions, *, digit_font=None, prompt_template=None, loot_template=None,
        ocr="builtin", loot_language=None
    ):
        self.regions = regions
        self.glyphs = Glyphs(digit_font)
        self.prompt_template = _read_reference(prompt_template, regions["prompt"])
        self.loot_template = _read_reference(loot_template, regions["loot"])
        self.ocr = ocr
        self.loot_language = loot_language

    def read(self, frame):
        number, prompt, loot, reward = None, False, False, False
        if (box := self.regions["counter"]):
            rgb = crop(frame, box)
            if self.ocr == "tesseract":
                text = _tesseract(rgb, "eng", True)
                if re.fullmatch(r"[0-9]{1,5}", text):
                    number = int(text)
            else:
                number = self.glyphs.number(rgb)
        if (box := self.regions["prompt"]):
            rgb = crop(frame, box)
            prompt = (_matches(rgb, self.prompt_template) if self.prompt_template is not None
                      else self.glyphs.keycap(rgb))
        if (box := self.regions["loot"]):
            rgb = crop(frame, box)
            loot = (_matches(rgb, self.loot_template) if self.loot_template is not None
                    else reward_row(rgb))
            if self.loot_language and loot:
                text = _tesseract(rgb, self.loot_language, False)
                reward = bool(re.search(r"原石|摩拉|神瞳|影生翼滴|纽扣|紐扣|蓝图|藍圖|玉帛|"
                                        r"primogem|mora|oculus|wingdrop|button|blueprint|spincrystal", text, re.I))
                loot = reward
        return Signals(number, prompt, loot, reward)
