"""Thin, owned-handle binding to core/api/gtrack_c_api.h v1.

No Python coordinate estimator is used. Missing/invalid native results are gaps,
not zero coordinates. The DLL path is explicit; never search next to a route.
"""

from __future__ import annotations

import ctypes as c
import math
from dataclasses import dataclass
from pathlib import Path

import numpy as np

GT_LOST, GT_LOCAL, GT_GLOBAL, GT_PREDICTED = range(4)
GT_AUTO, GT_LOCAL_ONLY, GT_GLOBAL_ONLY = range(3)
GT_GRAY8, GT_BGR8, GT_BGRA8 = 1, 3, 4
I, D, H, B = c.c_int32, c.c_double, c.c_void_p, c.c_uint8


class _Pose(c.Structure):
    _fields_ = [(name, D) for name in ("x", "y", "heading", "score", "scale", "rotation")] + [
        ("layer", I), ("status", I)
    ]


class MapInfo(c.Structure):
    _fields_ = [(name, c.c_uint32) for name in ("width", "height", "layers", "levels")] + [
        ("pixels_per_meter", D)
    ]


@dataclass(frozen=True)
class Pose:
    x: float
    y: float
    layer: int
    score: float
    heading: float | None
    status: int
    scale: float
    rotation: float
    # Optional ABI v1 extension; independent of the player arrow (heading).
    view_yaw: float | None = None
    view_yaw_confidence: float = 0.0


def _bind(path: Path):
    try:
        lib = c.CDLL(str(path.resolve(strict=True)))
        lib.gt_abi_version.argtypes = []
        lib.gt_abi_version.restype = I
        if lib.gt_abi_version() != 1:
            raise RuntimeError("Incompatible gtrack ABI; version 1 required")
        for name, result, args in (
            ("gt_last_error", c.c_char_p, []),
            ("gt_open", H, [c.c_char_p]),
            ("gt_close", None, [H]),
            ("gt_info", I, [H, c.POINTER(MapInfo)]),
            ("gt_configure", I, [H, D, D, I]),
            ("gt_reset", I, [H]),
            ("gt_seed", I, [H, D, D, I, D]),
            ("gt_predict", I, [H, D, c.POINTER(_Pose)]),
            ("gt_track", I, [H, c.POINTER(B), I, I, I, I, D, I, c.POINTER(_Pose)]),
        ):
            func = getattr(lib, name)
            func.argtypes = args
            func.restype = result
        # Later ABI v1 builds add these without invalidating older binaries.
        for name, result, args in (
            ("gt_seed_pose", I, [H, c.POINTER(_Pose), D]),
            ("gt_cancel", None, [H]),
            ("gt_view_yaw", I, [H, c.POINTER(D), c.POINTER(D)]),
        ):
            func = getattr(lib, name, None)
            if func is not None:
                func.argtypes = args
                func.restype = result
        return lib
    except (AttributeError, OSError) as exc:
        raise RuntimeError(f"Cannot load gtrack_core v1 from {path}: {exc}") from exc


class Tracker:
    """One processing owner. Only cancel() may overlap track().

    After cancellation, join the owner before close(); reopen to resume.
    The offline pipeline uses a single owner and never writes predictions.
    """
    def __init__(
        self, core: Path, gmap: Path, *, scale: float = 1.0, rotation: float = 0.0, layer: int = -1
    ):
        self.lib = _bind(core)
        self.handle = self.lib.gt_open(str(gmap.resolve(strict=True)).encode("utf-8"))
        if not self.handle:
            self._fail("gt_open")
        try:
            self.info = MapInfo()
            self._call("gt_info", c.byref(self.info))
            self._call("gt_configure", scale, rotation, layer)
        except BaseException:
            self.close()
            raise

    def _fail(self, operation):
        message = (self.lib.gt_last_error() or b"unknown native error").decode("utf-8", errors="replace")
        raise RuntimeError(f"{operation}: {message}")

    def _call(self, operation, *args):
        if not self.handle:
            raise RuntimeError("Tracker is closed")
        if getattr(self.lib, operation)(self.handle, *args) != 0:
            self._fail(operation)

    def reset(self):
        self._call("gt_reset")

    def seed(self, x: float, y: float, layer: int, t: float = 0.0):
        self._call("gt_seed", x, y, layer, t)

    def seed_pose(self, pose: Pose, t: float):
        if not hasattr(self.lib, "gt_seed_pose"):
            raise NotImplementedError("This ABI v1 library does not support gt_seed_pose")
        native = _Pose(
            pose.x, pose.y, pose.heading if pose.heading is not None else math.nan,
            pose.score, pose.scale, pose.rotation, pose.layer, pose.status
        )
        self._call("gt_seed_pose", c.byref(native), t)

    def cancel(self):
        """Terminal cancellation; the owner must finish before close()."""
        if not self.handle:
            raise RuntimeError("Tracker is closed")
        if not hasattr(self.lib, "gt_cancel"):
            raise NotImplementedError("This ABI v1 library does not support gt_cancel")
        self.lib.gt_cancel(self.handle)

    def predict(self, t: float) -> Pose | None:
        result = _Pose()
        self._call("gt_predict", t, c.byref(result))
        return self._pose(result) if result.status != GT_LOST else None

    def track(self, rgb: np.ndarray, t: float, flags: int = GT_AUTO) -> Pose | None:
        if rgb.dtype != np.uint8 or rgb.ndim != 3 or rgb.shape[2] != 3:
            raise ValueError("Expected an RGB uint8 minimap")
        bgr = np.ascontiguousarray(rgb[:, :, ::-1])
        h, w = bgr.shape[:2]
        result = _Pose()
        self._call(
            "gt_track", bgr.ctypes.data_as(c.POINTER(B)), w, h, bgr.strides[0], GT_BGR8,
            t, flags, c.byref(result)
        )
        # Predicted poses should not create evidence, points or route segments.
        if result.status not in (GT_LOCAL, GT_GLOBAL):
            return None
        return self._pose(result, measured=True)

    def view_yaw(self) -> tuple[float | None, float]:
        """Latest measured view in clockwise degrees from world north.

        Ask only on the tracking thread. Old libraries have no camera estimate;
        missing/weak data never borrows the heading or the previous frame.
        """
        if not self.handle:
            raise RuntimeError("Tracker is closed")
        if not hasattr(self.lib, "gt_view_yaw"):
            return None, 0.0
        yaw, confidence = D(math.nan), D(0)
        self._call("gt_view_yaw", c.byref(yaw), c.byref(confidence))
        if not math.isfinite(yaw.value) or not 0 < confidence.value <= 1:
            return None, 0.0
        return yaw.value % 360.0, confidence.value

    def _pose(self, result: _Pose, *, measured: bool = False) -> Pose | None:
        if not (0 <= result.layer < self.info.layers and 0 <= result.x < self.info.width
                and 0 <= result.y < self.info.height and math.isfinite(result.score)):
            return None
        yaw, confidence = self.view_yaw() if measured else (None, 0.0)
        return Pose(
            result.x, result.y, result.layer, result.score,
            result.heading if math.isfinite(result.heading) else None,
            result.status, result.scale, result.rotation, yaw, confidence
        )

    def close(self):
        if self.handle:
            self.lib.gt_close(self.handle)
            self.handle = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
