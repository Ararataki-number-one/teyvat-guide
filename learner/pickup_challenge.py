"""Frozen R1 mixed-shift evaluation. Never used to fit or select a model.

A new seed is used for each head. One quarter is conventional unseen imagery,
one half unseen glyphs at held-out scales, one quarter an independently
composited camera resampling pass. The latter variation crosses the earlier
two rather than introducing different labeling rules.
"""
from __future__ import annotations

import random

import numpy as np
from PIL import Image

if __package__:
    from .pickup_synthetic import crop_image
else:
    from pickup_synthetic import crop_image

MIXED_SEEDS = {"interaction": 18073571, "loot": 18073673}
MIXED_COUNT = 192
TEMPORAL_SEED = 739412


def challenge_image(head, kind, seed):
    rng = random.Random(seed)
    quantile = rng.random()
    original = crop_image(head, kind, rng.getrandbits(63),
                          held_out=.25 <= quantile < .75 or (quantile >= .75 and rng.random() < .5))
    if quantile < .75:
        return original
    # This branch simulates a capture raster with a previously unseen rescaling chain.
    im = Image.fromarray(original)
    w, h = im.size
    scale = rng.uniform(.56, .88)
    subsampled = im.resize((round(w*scale), round(h*scale)), Image.Resampling.BOX)
    target = (w, h) if head == "interaction" else (245, rng.choice((15, 19, 27, 31, 35)))
    up = np.asarray(subsampled.resize(target, Image.Resampling.BICUBIC), dtype=np.float32)
    rgb = up*rng.uniform(.90, 1.10) + rng.uniform(-5, 5)
    return rgb.round().clip(0, 255).astype(np.uint8)
