#!/usr/bin/env python3
"""Fit two tiny, integer-only pickup gates to synthetic HUD *images*.

Run from the source tree with Python 3.11+, NumPy and Pillow. No downloads
or game assets. Classification here is binary acceptance, not recognition
of seven game classes. The separate C++ temporal detector is authoritative.
"""
from __future__ import annotations

import argparse
import base64
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import random
import zlib

import numpy as np

if __package__:
    from .pickup_domain import augmented
    from .pickup_challenge import MIXED_SEEDS, MIXED_COUNT, challenge_image
    from .pickup_synthetic import (HEADS, NEGATIVES, POSITIVES, bgra, crop_image, replay_cases)
else:
    from pickup_domain import augmented
    from pickup_challenge import MIXED_SEEDS, MIXED_COUNT, challenge_image
    from pickup_synthetic import (HEADS, NEGATIVES, POSITIVES, bgra, crop_image, replay_cases)


FEATURES = ("white", "gold", "dark", "edge_x", "edge_y", "chroma", "bright", "mean_y",
            "left_ink", "mid_ink", "right_ink", "top_ink", "mid_y_ink", "bottom_ink",
            "ink_rows", "ink_cols")
V1_SEED, V1_COUNTS = 617013, (256, 96, 128)
V2_SEED, V2_COUNTS = 829161, (704, 224, MIXED_COUNT)
V3_SEED, V3_COUNTS = 1459061, (384, 160, 128)
V4_SEED, V4_COUNTS = 261217, (512, 216, 160)


def _q(c: int, d: int, k: int = 1) -> int:
    return min(127, (127 * k * int(c) + d // 2) // d) if d else 0


def features(rgb: np.ndarray) -> tuple[int, ...]:
    """Byte-exact mirror of the native TGINT8 v1 extractor on RGB (not BGR)."""
    if rgb.dtype != np.uint8 or rgb.ndim != 3 or rgb.shape[2] != 3 or not rgb.size:
        raise ValueError("Expected a nonempty RGB uint8 image")
    h, w, _ = rgb.shape
    n = w * h
    r, g, b = rgb.astype(np.int32).transpose(2, 0, 1)
    y = (77*r + 150*g + 29*b) >> 8
    floor = np.minimum(np.minimum(r, g), b)
    chroma = np.maximum(np.maximum(r, g), b) - floor
    white = (floor >= 190) & (chroma <= 52)
    gold = (r >= 176) & (g >= 120) & (r+20 >= g) & (g >= b+34)
    ink = white | gold
    count = np.count_nonzero
    f = [_q(count(white), n, 4), _q(count(gold), n, 8), _q(count(y < 90), n),
         _q(count(np.abs(np.diff(y, axis=1)) >= 40), n, 4),
         _q(count(np.abs(np.diff(y, axis=0)) >= 40), n, 4),
         _q(count(chroma >= 80), n), _q(count(y >= 170), n), _q(y.sum(), 255*n)]
    # Band i contains precisely coordinates u for which floor(3*u/extent) == i.
    for a in (ink.T, ink):
        extent = a.shape[0]
        for i in range(3):
            band = a[(i*extent+2)//3:((i+1)*extent+2)//3]
            f.append(_q(count(band), band.size, 4))
    f.extend((_q(count(ink.sum(axis=1) >= 2), h), _q(count(ink.sum(axis=0) >= 2), w)))
    return tuple(f)


@dataclass(frozen=True)
class Sample:
    kind: str
    seed: int
    held_out: bool
    f: tuple[int, ...]
    digest: str
    family: str = "base"

    def image(self, head: str):
        return image_for(self.family, head, self.kind, self.seed, self.held_out)


def image_for(family, head, kind, seed, held_out):
    if family == "frost":
        if __package__:
            from .pickup_frost import frost_crop
        else:
            from pickup_frost import frost_crop
        return frost_crop(head, kind, seed, held_out)
    if family == "winter":
        if __package__:
            from .pickup_winter import winter_crop
        else:
            from pickup_winter import winter_crop
        return winter_crop(head, kind, seed, held_out)
    if family == "mixed":
        return challenge_image(head, kind, seed)
    if family == "augmented":
        return augmented(head, kind, seed)
    if family == "base":
        return crop_image(head, kind, seed, held_out=held_out)
    raise ValueError(f"Unknown family {family!r}")


def corpus(head: str, seed: int, n: int, *, held_out: bool = False, family="base") -> list[Sample]:
    rng = random.Random(seed)
    rows = []
    for kind in POSITIVES[head] + NEGATIVES:
        for _ in range(n):
            sample_seed = rng.getrandbits(63)
            image = image_for(family, head, kind, sample_seed, held_out)
            rows.append(Sample(kind, sample_seed, held_out, features(image), hashlib.sha256(image).hexdigest(), family))
    return rows


@dataclass(frozen=True)
class Gate:
    bias: int
    threshold: int
    weights: tuple[int, ...]

    def score(self, f) -> int:
        return self.bias + sum(w*int(v) for w, v in zip(self.weights, f, strict=True))

    def line(self, head) -> str:
        if (len(self.weights) != 16 or max(map(abs, self.weights)) > 127 or
                max(abs(self.bias), abs(self.threshold)) > 1_000_000):
            raise ValueError("Model exceeds TGINT8 v1 range")
        return " ".join(map(str, (head, self.bias, self.threshold, *self.weights)))


def _xy(head, data, valid=None):
    valid = valid or POSITIVES[head]
    x = np.asarray([s.f for s in data], np.float64)
    y = np.asarray([s.kind in valid for s in data], np.float64)
    return x, y


def _fit(head, data, penalty_scale=2.0, importance=1.0, valid=None, negative_cost=1.):
    """L2 logistic regression via damped Newton; intercept is unpenalized."""
    x, y = _xy(head, data, valid)
    mean = x.mean(axis=0)
    sigma = x.std(axis=0).clip(min=1)
    design = np.column_stack(((x - mean) / sigma, np.ones(len(x))))
    beta = np.zeros(design.shape[1])
    penalty = np.diag([penalty_scale] * 16 + [0.0])
    costs = np.array([importance if s.kind in ("investigate", "oculus") else
                      negative_cost if s.kind in ("npc", "ore", "flower") else 1. for s in data])

    def loss(b):
        logits = design @ b
        return np.sum(costs * (np.logaddexp(0, logits) - y * logits)) + .5 * b @ penalty @ b

    for _ in range(40):
        p = 1 / (1 + np.exp(np.clip(-(design @ beta), -60, 60)))
        grad = design.T @ (costs * (p - y)) + penalty @ beta
        if np.linalg.norm(grad, np.inf) < 1e-7:
            break
        hessian = (design.T * (costs * p * (1-p))) @ design + penalty
        step = np.linalg.solve(hessian, grad)
        alpha = 1.
        while alpha > 1e-6 and loss(beta-alpha*step) > loss(beta):
            alpha *= .5
        beta -= alpha * step
    w = beta[:-1] / sigma
    return w, float(beta[-1] - mean @ w)


def _threshold(scores, y):
    """Maximize validation F0.8, preferring lower FP then higher threshold."""
    # Search the distinct score boundaries, without accessing the holdout.
    order = np.argsort(-scores, kind="stable")
    ordered = scores[order]
    tp = np.cumsum(y[order])
    fp = np.arange(1, len(y)+1) - tp
    value = 1.64 * tp / (.64 * y.sum() + tp + fp)
    return int(max((value[i], -fp[i], int(ordered[i])) for i in range(len(y))
                   if i+1 == len(y) or ordered[i] != ordered[i+1])[2])


def train(head, data, calibration):
    w, intercept = _fit(head, data)
    scale = 127 / np.max(np.abs(w))
    iw = tuple(int(v) for v in np.rint(scale*w))
    ib = int(round(scale*intercept))
    x, y = _xy(head, calibration)
    threshold = _threshold(x.astype(np.int32) @ np.asarray(iw, np.int32) + ib, y)
    gate = Gate(ib, threshold, iw)
    gate.line(head)
    return gate, (w, intercept, scale)


def choose_candidate(head, data, calibration, clean):
    """Pick using validation alone. Per-head FPR <=10%; require conformance
    on solid-icon/line positives and blank rejection. Maximize mean positive
    class recall; tie-break by fewer FP, then greater threshold.
    """
    x, y = _xy(head, calibration)
    labels = np.array([s.kind for s in calibration])
    best = None
    for fit_rows, source in ((data, "augmented"), (data+clean, "mixed")):
        for l2 in (2., 12., 60.):
            for importance in (1., 2., 4.):
                w, bias = _fit(head, fit_rows, l2, importance)
                scale = 127 / np.max(np.abs(w))
                iw = tuple(int(v) for v in np.rint(scale*w))
                raw = Gate(int(round(bias*scale)), 0, iw)
                negative_max = max(raw.score(features(im)) for name, im in contract_images(head)
                                   if name in ("empty", "checker"))
                contract_min = min(raw.score(features(im)) for name, im in contract_images(head)
                                   if name not in ("boundary", "empty", "checker"))
                scores = x.astype(np.int32) @ np.array(iw, dtype=np.int32) + raw.bias
                negatives = np.sort(scores[y == 0])
                # Require the one-sided 95% Wilson upper bound on validation
                # FPR to be <= 0.10, by inverting the binomial score test.
                # This margin is a selection rule, not a real-game guarantee.
                n = len(negatives)
                fp_cap = max(0, math.floor(.10*n - 1.645*math.sqrt(.09*n)))
                minimum = max(negative_max+1, int(negatives[-(fp_cap+1)]) + 1)
                if minimum > contract_min:
                    continue
                # Raise the threshold through empty score intervals without losing TP.
                accepted = scores[(y == 1) & (scores >= minimum)]
                if not len(accepted):
                    continue
                threshold = min(contract_min, int(accepted.min()))
                decisions = scores >= threshold
                fp = int(np.sum(decisions & (y == 0)))
                recall = sum(float(decisions[labels == k].mean()) for k in POSITIVES[head]) / len(POSITIVES[head])
                key = (recall, -fp, threshold)
                if best is None or key > best[0]:
                    gate = Gate(raw.bias, threshold, raw.weights)
                    best = (key, gate, (w, bias, scale), {"l2": l2, "sparse_positive_cost": importance, "source": source})
    if best is None:
        raise ValueError(f"No {head} model met validation FPR and operational contracts")
    return best[1:]


def evaluate(head, data, gate, params, valid=None, invalid=NEGATIVES):
    valid = valid or POSITIVES[head]
    x, y = _xy(head, data, valid)
    fp64 = None
    if params is not None:
        w, intercept, scale = params
        fp64 = ((x @ w + intercept) * scale >= gate.threshold)
    quantized = np.array([gate.score(s.f) >= gate.threshold for s in data])
    counts = {k: {"accept": 0, "reject": 0, "expected_accept": k in valid}
              for k in valid + invalid}
    for s, decision in zip(data, quantized):
        counts[s.kind]["accept" if decision else "reject"] += 1
    tp, fp = int(sum(quantized & (y == 1))), int(sum(quantized & (y == 0)))
    fn, tn = int(y.sum()) - tp, int(len(y)-y.sum()) - fp
    return {
        "samples": len(data), "by_class": counts,
        "confusion": {"TP": tp, "FP": fp, "TN": tn, "FN": fn},
        "precision": round(tp / max(1, tp+fp), 6), "recall": round(tp / max(1, tp+fn), 6),
        "float_to_integer_decision_flips": None if fp64 is None else int(sum(fp64 != quantized)),
    }


def contract_images(head):
    """Small conformance probes, deliberately separate from measured holdouts."""
    if head == "interaction":
        for name, color in (("chest_block", (220, 177, 30)), ("inspect_block", (240, 240, 240)),
                            ("white_block", (255, 255, 255))):
            yield name, np.full((20, 20, 3), color, np.uint8)
        checker = np.full((20, 20, 3), (15, 18, 33), np.uint8)
        checker[::2, ::2] = (232, 176, 42)
        checker[1::2, 1::2] = 236
        yield "checker", checker
    else:
        for h in (26, 30):
            for name, color in (("gold", (220, 170, 30)), ("elemental", (92, 192, 232))):
                row = np.zeros((h, 245, 3), np.uint8)
                row[:26, 10:45] = color
                row[:26, 91:120] = 240
                yield f"{name}_line_{h}", row
    # Off-by-one color boundaries, uneven thirds and edge transitions.
    levels = [(190, 242, 190), (189, 189, 189), (190, 243, 190), (176, 196, 162),
              (176, 197, 162), (175, 120, 0), (176, 120, 87), (176, 120, 86),
              (170, 170, 170), (130, 130, 130), (91, 91, 91), (89, 89, 89)]
    yield "boundary", np.array(levels*6, np.uint8).reshape(8, 9, 3)
    yield "empty", np.zeros((16, 16, 3), np.uint8)


def golden(head, gate, data, labels=None):
    images = list(contract_images(head))
    images.extend((kind, next(s for s in data if s.kind == kind).image(head))
                  for kind in labels or POSITIVES[head] + NEGATIVES)
    for name, image in images:
        f = features(image)
        raw = bgra(image)
        score = gate.score(f)
        yield {"head": head, "name": name, "width": image.shape[1], "height": image.shape[0],
               "bgra_zlib_base64": base64.b64encode(zlib.compress(raw, 9)).decode("ascii"),
               "sha256": hashlib.sha256(raw).hexdigest(), "features": list(f), "score": score,
               "threshold": gate.threshold, "accepted": score >= gate.threshold}


def _winter_labels(head):
    from importlib import import_module
    domain = import_module(".pickup_winter", __package__) if __package__ else import_module("pickup_winter")
    return domain.VALID[head], domain.INVALID


def winter_pool(head, seed, n, held_out=False, exclude=None):
    valid, invalid = _winter_labels(head)
    seeds = random.Random(seed)
    seen = set(exclude or ())
    for label in valid + invalid:
        remaining = n
        while remaining:
            key = seeds.getrandbits(63)
            rgb = image_for("winter", head, label, key, held_out)
            # Solid icon blocks may coincide after palette normalization.
            digest = hashlib.sha256(rgb).hexdigest()
            if digest not in seen:
                seen.add(digest)
                remaining -= 1
                yield Sample(label, key, held_out, features(rgb), digest, "winter")


def _winter_gate(head, fit, cal):
    """Optimize a *screen*, not a final action. A temporal/shape gate must follow.

    Maximize the worst positive-class recall up to the validation target;
    within that target prefer the fewest false acceptances. Fail closed on
    blank/checker input. Neither the R1 challenge nor any held-out set enters.
    """
    valid, _ = _winter_labels(head)
    xs, ys = _xy(head, cal, valid)
    labels = np.asarray([s.kind for s in cal])
    target = .945 if head == "interaction" else .97
    checks = [(name, features(pixels)) for name, pixels in contract_images(head) if name != "boundary"]
    best = None
    for l2 in (1., 20., 120.):
        for cost in (1., 3., 8.):
            w, bias = _fit(head, fit, l2, cost, valid)
            scale = 127 / np.max(np.abs(w))
            raw = Gate(int(round(scale * bias)), 0, tuple(map(int, np.rint(scale*w))))
            scores = xs.astype(np.int32) @ np.asarray(raw.weights, np.int32) + raw.bias
            low = max(raw.score(f) for name, f in checks if name in ("empty", "checker")) + 1
            high = min(raw.score(f) for name, f in checks if name not in ("empty", "checker"))
            if high < low:
                continue
            by_class = [np.sort(scores[labels == category]) for category in valid]
            cutoff = min(int(a[math.floor((1-target)*len(a))]) for a in by_class)
            threshold = min(high, max(low, cutoff))
            recall = [float(np.mean(a >= threshold)) for a in by_class]
            fpr = float(np.mean(scores[ys == 0] >= threshold))
            rank = (min(min(recall), target), -fpr, sum(recall))
            if best is None or rank > best[0]:
                best = (rank, Gate(raw.bias, threshold, raw.weights), (w, bias, scale),
                        {"l2": l2, "sparse_positive_cost": cost, "target_min_recall": target,
                         "calibration_min_recall": min(recall), "calibration_fpr": fpr})
    if not best:
        raise ValueError("No winter candidate passed the basic operational probes")
    return best[1:]


def fit_winter(seed=None, counts=None):
    seed = V3_SEED if seed is None else seed
    counts = counts or V3_COUNTS
    report = {"data": "Procedurally drawn crops. No game assets, synthetic only, NOT event rates.",
              "task": "Binary prefilter; event decisions require separate native shape, subtype and temporal gates.",
              "feature_order": FEATURES, "base_seed": seed, "heads": {},
              "fit": "R2 winter L2 logistic; per-class calibration targets then minimum false-acceptance"}
    candidates, lines, vectors = {}, ["TGINT8 1 16 2"], []
    for index, head in enumerate(HEADS):
        seeds = [seed + 100 * index + i for i in range(3)]
        train_set = list(winter_pool(head, seeds[0], counts[0]))
        calibration = list(winter_pool(head, seeds[1], counts[1], exclude={r.digest for r in train_set}))
        gate, params, settings = _winter_gate(head, train_set, calibration)
        candidates[head] = (gate, params, settings, seeds, train_set, calibration)
        lines.append(gate.line(head))
    # Freeze model bytes before constructing any holdout images.
    raw = ("\n".join(lines) + "\n").encode("ascii")
    report["model_sha256"] = hashlib.sha256(raw).hexdigest()
    for head, (gate, params, settings, seeds, train_set, calibration) in candidates.items():
        test = list(winter_pool(head, seeds[2], counts[2], held_out=True,
                                exclude={r.digest for r in train_set + calibration}))
        seen = set()
        groups = (train_set, calibration, test)
        for group in groups:
            if seen.intersection(s.digest for s in group):
                raise ValueError("Duplicate winter crop across splits")
            seen.update(s.digest for s in group)
        valid, invalid = _winter_labels(head)
        vectors.extend(golden(head, gate, test, valid+invalid))
        report["heads"][head] = {
            "partitions": {name: {"seed": key, "n_per_class": n, "samples": len(rows)}
                           for name, key, n, rows in zip(("train", "calibration", "holdout"),
                                                        seeds, counts, groups)},
            "selected": settings, "weights": gate.weights, "bias": gate.bias,
            "threshold": gate.threshold, "int8_scale": round(float(params[2]), 8),
            "calibration": evaluate(head, calibration, gate, params, valid, invalid),
            "holdout": evaluate(head, test, gate, params, valid, invalid),
        }
    return raw, report, vectors


def _frost_labels(head):
    from importlib import import_module
    domain = import_module(".pickup_frost", __package__) if __package__ else import_module("pickup_frost")
    return domain.VALID[head], domain.NEGATIVE


def frost_pool(head, seed, n, held_out=False, exclude=None):
    valid, invalid = _frost_labels(head)
    seeds = random.Random(seed)
    seen = set(exclude or ())
    for label in valid + invalid:
        remaining = n
        while remaining:
            key = seeds.getrandbits(63)
            rgb = image_for("frost", head, label, key, held_out)
            # Solid icon blocks may coincide after palette normalization.
            digest = hashlib.sha256(rgb).hexdigest()
            if digest not in seen:
                seen.add(digest)
                remaining -= 1
                yield Sample(label, key, held_out, features(rgb), digest, "frost")


def _frost_gate(head, fit, cal):
    """Optimize a *screen*, not a final action. A temporal/shape gate must follow.

    Maximize the worst positive-class recall up to the validation target;
    within that target prefer the fewest false acceptances. Fail closed on
    blank/checker input. No event tests or held-out crops enter selection.
    """
    valid, _ = _frost_labels(head)
    xs, ys = _xy(head, cal, valid)
    labels = np.asarray([s.kind for s in cal])
    target = .958 if head == "interaction" else .975
    checks = [(name, features(pixels)) for name, pixels in contract_images(head) if name != "boundary"]
    best = None
    for l2 in (1., 20., 120.):
        for cost, neg in ((1.,1.), (2.,2.), (4.,2.), (4.,4.), (8.,1.), (8.,4.), (12.,8.)):
            w, bias = _fit(head, fit, l2, cost, valid, neg)
            scale = 127 / np.max(np.abs(w))
            raw = Gate(int(round(scale * bias)), 0, tuple(map(int, np.rint(scale*w))))
            scores = xs.astype(np.int32) @ np.asarray(raw.weights, np.int32) + raw.bias
            low = max(raw.score(f) for name, f in checks if name in ("empty", "checker")) + 1
            high = min(raw.score(f) for name, f in checks if name not in ("empty", "checker"))
            if high < low:
                continue
            by_class = [np.sort(scores[labels == category]) for category in valid]
            cutoff = min(int(a[math.floor((1-target)*len(a))]) for a in by_class)
            threshold = min(high, max(low, cutoff))
            recall = [float(np.mean(a >= threshold)) for a in by_class]
            fpr = float(np.mean(scores[ys == 0] >= threshold))
            distractor = float(np.mean(scores[np.isin(labels, ("npc","flower","ore"))] >= threshold))
            rank = (min(min(recall), target), -(.6*distractor + .4*fpr), sum(recall))
            if best is None or rank > best[0]:
                best = (rank, Gate(raw.bias, threshold, raw.weights), (w, bias, scale),
                        {"l2": l2, "sparse_positive_cost": cost, "distractor_cost": neg, "target_min_recall": target,
                         "calibration_min_recall": min(recall), "calibration_fpr": fpr, "distractor_fpr": distractor})
    if not best:
        raise ValueError("No frost candidate passed the basic operational probes")
    return best[1:]


def fit_frost(seed=None, counts=None, *, retain_loot=False):
    seed = V4_SEED if seed is None else seed
    counts = counts or V4_COUNTS
    report = {"data": "Procedurally drawn crops. No game assets, synthetic only, NOT event rates.",
              "task": "Binary prefilter; event decisions require separate native shape, subtype and temporal gates.",
              "feature_order": FEATURES, "base_seed": seed,
              "old_rows": "Temporal negatives only. A previous valid reward has no single-frame negative label.", "heads": {},
              "fit": "R3 frost L2 logistic; per-class calibration targets then minimum weighted false-acceptance"}
    candidates, lines, vectors = {}, ["TGINT8 1 16 2"], []
    for index, head in enumerate(HEADS):
        seeds = [seed + 100 * index + i for i in range(3)]
        train_set = list(frost_pool(head, seeds[0], counts[0]))
        calibration = list(frost_pool(head, seeds[1], counts[1], exclude={r.digest for r in train_set}))
        if head == "loot" and retain_loot:
            # R3 candidate 4 regressed on the historical R1 temporal benchmark.
            # Keep R2's whole loot gate, never tune a threshold to that episode.
            # The R3 frost splits remain identical across both A/B evaluations.
            path = Path(__file__).parent/"models"/"r2"/"detector.tgint8"
            raw = path.read_bytes()
            digest = hashlib.sha256(raw).hexdigest()
            if digest != "f1ee551d4f178b27ddeff5dd4dbf3853589317025c00b36da1c3d262f6c45d73":
                raise ValueError("Expected the original R2 model")
            bias, threshold, *weights = map(int, raw.decode("ascii").splitlines()[2].split()[1:])
            gate = Gate(bias, threshold, tuple(weights))
            params = None
            settings = {"source": "R2 frozen loot head", "sha256": digest,
                        "frost_splits_used_for_fit": False,
                        "note": "No unquantized parameters for this head. Flip count unavailable."}
            report["fit"] += "; retain R2 loot by historical regression A/B; not a new blind event holdout"
        else:
            gate, params, settings = _frost_gate(head, train_set, calibration)
        candidates[head] = (gate, params, settings, seeds, train_set, calibration)
        lines.append(gate.line(head))
    # Freeze model bytes before constructing any holdout images.
    raw = ("\n".join(lines) + "\n").encode("ascii")
    report["model_sha256"] = hashlib.sha256(raw).hexdigest()
    for head, (gate, params, settings, seeds, train_set, calibration) in candidates.items():
        test = list(frost_pool(head, seeds[2], counts[2], held_out=True,
                                exclude={r.digest for r in train_set + calibration}))
        seen = set()
        groups = (train_set, calibration, test)
        for group in groups:
            if seen.intersection(s.digest for s in group):
                raise ValueError("Duplicate frost crop across splits")
            seen.update(s.digest for s in group)
        valid, invalid = _frost_labels(head)
        vectors.extend(golden(head, gate, test, valid+invalid))
        report["heads"][head] = {
            "partitions": {name: {"seed": key, "n_per_class": n, "samples": len(rows)}
                           for name, key, n, rows in zip(("train", "calibration", "holdout"),
                                                        seeds, counts, groups)},
            "selected": settings, "weights": gate.weights, "bias": gate.bias,
            "threshold": gate.threshold, "int8_scale": None if params is None else round(float(params[2]), 8),
            "calibration": evaluate(head, calibration, gate, params, valid, invalid),
            "holdout": evaluate(head, test, gate, params, valid, invalid),
        }
    return raw, report, vectors


def fit_all(seed=None, counts=None, *, version=1):
    if version == 5:
        return fit_frost(seed, counts, retain_loot=True)
    if version == 4:
        return fit_frost(seed, counts)
    if version == 3:
        return fit_winter(seed, counts)
    if version not in (1, 2):
        raise ValueError("Unknown training version")
    if seed is None:
        seed = V1_SEED if version == 1 else V2_SEED
    counts = counts or (V1_COUNTS if version == 1 else V2_COUNTS)
    model = ["TGINT8 1 16 2"]
    vectors = []
    report = {
        "data": "Synthetic procedural HUD crops only. No real gameplay, no temporal or live-game claims.",
        "task": "Binary acceptance by head; oculus uses the minimap star, not interaction.",
        "fit": "L2 logistic (2.0), symmetric int8 weights, int32 bias and dot product, validation F0.8",
        "accept": "bias + sum(weight[i] * feature[i]) >= threshold",
        "feature_order": FEATURES, "base_seed": seed, "heads": {},
    }
    family = "base" if version == 1 else "augmented"
    if version == 2:
        report["fit"] = ("Augmented L2 logistic; maximize calibration macro-recall subject to "
                         "operational contracts and one-sided 95% Wilson FPR upper bound <= 10%")
        report["challenge_sha256"] = hashlib.sha256(
            Path(__file__).with_name("pickup_challenge.py").read_text(encoding="utf-8").encode()
        ).hexdigest()
    candidates = {}
    for index, head in enumerate(HEADS):
        seeds = [seed + 100 * index + i for i in range(3)]
        train_set = corpus(head, seeds[0], counts[0], family=family)
        calibration = corpus(head, seeds[1], counts[1], family=family)
        extra, clean = {}, []
        if version == 1:
            gate, params = train(head, train_set, calibration)
        else:
            seeds[2] = MIXED_SEEDS[head]
            clean = corpus(head, seeds[0]+9, counts[0])
            gate, params, config = choose_candidate(head, train_set, calibration, clean)
            extra = {"selected": config, "extra_clean_pool": {"seed": seeds[0]+9, "samples": len(clean)},
                     "selected_fit_samples": len(train_set) + (len(clean) if config["source"] == "mixed" else 0)}
        candidates[head] = (gate, params, seeds, train_set, calibration, clean, extra)
    # Freeze both heads before constructing *either* disjoint evaluation split.
    for head, (gate, params, seeds, train_set, calibration, clean, extra) in candidates.items():
        test = corpus(head, seeds[2], counts[2], held_out=True, family="base" if version == 1 else "mixed")
        splits = (train_set, calibration, test)
        seen = set()
        for rows in (*splits, clean):
            if seen.intersection(s.digest for s in rows):
                raise RuntimeError("Duplicate RGB crop across data splits")
            seen.update(s.digest for s in rows)
        model.append(gate.line(head))
        vectors.extend(golden(head, gate, test))
        report["heads"][head] = {
            "partitions": {name: {"seed": s, "n_per_class": n, "samples": len(rows)}
                           for name, s, n, rows in zip(("train", "calibration", "holdout"),
                                                       seeds, counts, splits)},
            "holdout_changes": ("unseen sizes + icon silhouettes + stroke style + exposure and sensor noise"
                                if version == 1 else "frozen 25% regular, 50% shifted, 25% resampled mix"),
            **extra,
            "int8_scale": round(float(params[2]), 8), "weights": gate.weights,
            "bias": gate.bias, "threshold": gate.threshold,
            "calibration": evaluate(head, calibration, gate, params),
            "holdout": evaluate(head, test, gate, params),
        }
    raw = ("\n".join(model) + "\n").encode("ascii")
    report["model_sha256"] = hashlib.sha256(raw).hexdigest()
    return raw, report, vectors


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("-o", "--output", type=Path, required=True, help="New or empty output directory")
    p.add_argument("--candidate", type=int, choices=(1, 2, 3, 4, 5), default=5,
                   help="1: R1; 2: diagnostic only; 3: R2 winter; 4: R3 retrained diagnostic; 5: R3 hybrid (default)")
    p.add_argument("--seed", type=int, help="Override training and calibration seed")
    p.add_argument("--counts", type=int, nargs=3,
                   metavar=("TRAIN", "CALIBRATION", "HOLDOUT"), help="Samples per category and head")
    args = p.parse_args()
    args.counts = args.counts or {1: V1_COUNTS, 2: V2_COUNTS, 3: V3_COUNTS, 4: V4_COUNTS, 5: V4_COUNTS}[args.candidate]
    if min(args.counts) < 8 or max(args.counts) > 10_000:
        p.error("Each split requires 8..10000 samples per category")
    if args.output.exists() and (not args.output.is_dir() or any(args.output.iterdir())):
        p.error("Output must be new or empty; refusing to replace a model")
    try:
        raw, report, vectors = fit_all(args.seed, args.counts, version=args.candidate)
    except ValueError as exc:
        p.error(str(exc))
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "detector.tgint8").write_bytes(raw)
    for name, data in (("metrics.json", report), ("golden.json", vectors)):
        (args.output / name).write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(raw.decode("ascii"), end="")
    for head, record in report["heads"].items():
        print(head, "synthetic holdout", json.dumps(record["holdout"], sort_keys=True))
    print("SHA256", report["model_sha256"])


if __name__ == "__main__":
    main()
