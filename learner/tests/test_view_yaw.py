"""Optional view-yaw ABI: old library, no stale values or heading substitution."""
from __future__ import annotations

import ctypes as c
import math
import unittest
from types import SimpleNamespace

import numpy as np

from learner.groute_learner.gtrack_binding import (
    D, GT_GLOBAL, GT_LOCAL, GT_LOST, GT_PREDICTED, MapInfo, Tracker, _Pose,
)


class ViewYaw(unittest.TestCase):
    def setUp(self):
        self.tracker = Tracker.__new__(Tracker)
        self.tracker.handle = 1
        self.tracker.info = MapInfo(512, 512, 1, 2, 1.0)
        self.tracker.lib = SimpleNamespace(gt_track=self.track, gt_predict=self.predict)
        self.status = GT_LOCAL
        self.image = np.zeros((96, 96, 3), np.uint8)
        self.calls = 0
        self.yaw, self.confidence = 229, 0.8125

    def track(self, *args):
        out = c.cast(args[-1], c.POINTER(_Pose))
        out[0] = _Pose(121, 207, 36.5, 0.9, 1.0, 0.0, 0, self.status)
        return 0

    def predict(self, *args):
        self.status = GT_PREDICTED
        return self.track(*args)

    def estimate(self, handle, yaw, confidence):
        self.calls += 1
        c.cast(yaw, c.POINTER(D))[0] = self.yaw
        c.cast(confidence, c.POINTER(D))[0] = self.confidence
        return 0

    def test_old_abi(self):
        self.assertEqual(c.sizeof(_Pose), 56)
        measured = self.tracker.track(self.image, 0)
        self.assertEqual((measured.heading, measured.view_yaw, measured.view_yaw_confidence),
                         (36.5, None, 0.0))
        self.assertEqual(self.tracker.view_yaw(), (None, 0.0))

    def test_measured_and_missing(self):
        self.tracker.lib.gt_view_yaw = self.estimate
        self.status = GT_GLOBAL
        measured = self.tracker.track(self.image, 0)
        self.assertEqual((measured.heading, measured.view_yaw, measured.view_yaw_confidence),
                         (36.5, 229, 0.8125))
        for i, values in enumerate(((math.nan, 0), (math.inf, 1), (10, 0), (12, math.nan)), 1):
            self.yaw, self.confidence = values
            pose = self.tracker.track(self.image, i)
            self.assertEqual((pose.heading, pose.view_yaw, pose.view_yaw_confidence), (36.5, None, 0))
        self.assertEqual(self.calls, 5)

    def test_never_attached_to_predictions_or_lost(self):
        self.tracker.lib.gt_view_yaw = self.estimate
        self.assertIsNone(self.tracker.predict(0).view_yaw)
        for self.status in (GT_PREDICTED, GT_LOST):
            self.assertIsNone(self.tracker.track(self.image, 1))
        self.assertEqual(self.calls, 0)
        self.tracker.handle = None
        with self.assertRaisesRegex(RuntimeError, "closed"):
            self.tracker.view_yaw()


if __name__ == "__main__":
    unittest.main()
