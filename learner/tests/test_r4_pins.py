"""R4 pin assignment: only self-authored demo archives, never requests network data."""
from copy import deepcopy
from itertools import product
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

from learner import launcher_core
from learner.groute_learner import pin_snap
from learner.groute_learner.groute_io import read_archive, sha256
from learner.groute_learner.series import validate_series


DEMO = launcher_core.demo_series()
MAP = DEMO.parent / "series-demo.gmap"
R1 = DEMO.parent / "P01.groute"


def pin(pid="a", x=200, y=180, kind="chest", layer=0, **more):
    return dict(id=pid, x=x, y=y, kind=kind, layer=layer, **more)


def table(*pins):
    return dict(format_version=1, map=MAP.name, map_sha256=sha256(MAP),
                coordinate_system="gmap_pixels", pins=list(pins or [pin()]))


class TestPins(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="R4 pins ")
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)
        self.file = self.d / "pins.json"
        self.route, self.thumbs = read_archive(R1)

    def matcher(self, doc=None, **opts):
        self.file.write_text(json.dumps(doc or table()),encoding="utf-8")
        return pin_snap.Matcher(self.file, MAP, **opts)

    def test_preserve_sources_only_coordinates_move(self):
        old = deepcopy(self.route)
        report = pin_snap.attach(self.route, self.matcher(table(pin(),pin("z",444,270,"oculus",1))))
        self.assertEqual(report["matched_points"],2)
        for before, after in zip(old["points"], self.route["points"]):
            metadata = after.pop("pin_match")
            self.assertEqual((before["x"],before["y"]), (metadata["observed_x"], metadata["observed_y"]))
            self.assertEqual({**before,"x":after["x"],"y":after["y"]}, after)
        self.assertEqual(old["waypoints"], self.route["waypoints"])

    def test_no_synthetic_or_manually_reviewed_points(self):
        self.route["points"][0]["reviewed"] = True
        self.route["points"][1]["evidence"] = ["caption"]
        before = deepcopy(self.route["points"])
        summary = pin_snap.attach(self.route, self.matcher(table(pin(),pin("b",444,270,"oculus",1))))
        self.assertEqual(summary["unsnapped_points"],{"protected_or_unobserved":2})
        self.assertEqual(before,self.route["points"])
        with self.assertRaisesRegex(ValueError,"already snapped"):
            pin_snap.attach(self.route,self.matcher())
        self.route.pop("pin_snap")
        self.route["points"] = []
        self.assertEqual(pin_snap.attach(self.route, self.matcher())["matched_points"],0)
        self.assertEqual(self.route["points"],[])

    def test_segments_layers_realms_kind_and_time_restricted(self):
        for bad in (pin(layer=1), pin(kind="oculus"), pin(x=215), pin(realm="shadow_realm", realm_index=2),
                    pin(part=1,t=15), pin(part=2,t=3.25)):
            with self.subTest(pin=bad):
                obj = table(bad)
                obj["bvid"] = self.route["series"]["bvid"]
                self.assertEqual(pin_snap.attach(deepcopy(self.route), self.matcher(obj))["matched_points"],0)
        for k, v in (("segment", 999), ("t", 100)):
            route = deepcopy(self.route)
            route["points"][0][k] = v
            self.assertEqual(pin_snap.attach(route, self.matcher())["matched_points"],0)

    def test_timed_anchor_breaks_geometric_tie(self):
        doc = table(pin("right",201,180,part=1,t=3.25),pin("left",197,180,part=1,t=4.55))
        doc["bvid"] = self.route["series"]["bvid"]
        pin_snap.attach(self.route,self.matcher(doc))
        self.assertEqual(self.route["points"][0]["pin_match"]["id"],"right")

    def test_close_alternatives_deferred(self):
        r = pin_snap.attach(self.route,self.matcher(table(pin("r",201,180),pin("l",197,180))))
        self.assertEqual(r["matched_points"],0)
        self.assertEqual(r["unsnapped_points"]["ambiguous"],1)
        self.assertNotIn("pin_match",self.route["points"][0])

    def test_waypoint_anchor_never_creates_collectible(self):
        before = deepcopy(self.route["points"])
        report = pin_snap.attach(self.route,self.matcher(table(pin("waypoint",160,168,"teleport"))))
        self.assertEqual(report["matched_points"],0)
        self.assertEqual(report["segment_anchor_candidates"],1)
        self.assertEqual("waypoint",self.route["waypoints"][0]["nearby_anchor"]["id"])
        self.assertEqual(before,self.route["points"])

    def test_shrine_requires_positive_context(self):
        obj = table(pin(kind="shrine"))
        self.assertEqual(pin_snap.attach(deepcopy(self.route),self.matcher(obj))["matched_points"],0)
        self.route["points"][0]["hint"] = "开启地灵龛宝箱。"
        self.assertEqual(pin_snap.attach(self.route,self.matcher(obj))["matched_points"],1)
        self.assertEqual(self.route["points"][0]["kind"],"chest")

    def test_event_thumbnail_retains_actual_sample_time(self):
        from learner.groute_learner.motion import Fusion, Sample
        from learner.groute_learner.gtrack_binding import Pose
        from learner.groute_learner.yingyueyue_parser import Signals
        import numpy as np
        pos = Pose(10,20,0,.95,None,1,1.,0.)
        for mode, expected in ((False,.25),(True,2.25)):
            events = Fusion(event_thumbnails=mode)
            for i in range(12):
                frame = np.full((48,64,3),i*20,dtype=np.uint8)
                events.feed(Sample(i*.25,pos,0),Signals(1 if i<9 else 2, False, False),frame)
            points, thumbs, _ = events.finish([],[])
            self.assertEqual(len(thumbs),1)
            self.assertEqual(points[0]["t"],2.25)
            self.assertEqual(points[0]["thumbnail_t"],expected)

    def test_affine_held_out_and_collinear_controls(self):
        doc = table(pin(x=95,y=105))
        doc.update(coordinate_system="affine",
                   controls=[[0,0,10,390],[100,0,210,390],[0,100,10,190],[100,100,210,190]])
        m = self.matcher(doc)
        self.assertEqual((m.pins["a"]["x"],m.pins["a"]["y"]), (200.,180.))
        doc["controls"][3][2] = 214
        with self.assertRaisesRegex(ValueError,"held-out"):
            self.matcher(doc)
        doc["controls"][2][:2] = [200,0]
        with self.assertRaisesRegex(ValueError,"collinear"):
            self.matcher(doc)

    def test_bad_inputs_rejected_not_silently_accepted(self):
        bad = [table(pin(),pin(x=201)),table(pin(),pin("dupe")),table(pin(x=float("nan"))),
               table(pin(layer=True)), table(pin(x=640)), table(pin(y=-1)), table(pin(kind="other")),
               table(pin(realm_index=2)),table(pin(part=2)),table(pin(mispelled_kind="chest")),
               {**table(),"map_sha256":"f"*64},{**table(),"coordinate_system":"unchecked"}]
        for doc in bad:
            with self.subTest(doc=doc), self.assertRaises(ValueError):
                self.matcher(doc)
        with self.assertRaises(ValueError):
            self.matcher(radius_m=float("inf"))
        with self.assertRaises(ValueError):
            pin_snap.attach(self.route,self.matcher(table(pin(t=3.25))))

    def test_global_assignment_beats_greedy_and_checks_uniqueness(self):
        pairs = {(0,"x"):.1,(0,"y"):.2,(1,"x"):.11}
        self.assertEqual(pin_snap.solve(pairs, .025), ({0:"y",1:"x"},{}))
        self.assertFalse(pin_snap.solve({(0,"x"):.1,(1,"x"):.1},.025)[0])
        self.assertFalse(pin_snap.solve({(i,"x"):.1 for i in range(33)},.025)[0])

    def test_assignment_oracle(self):
        rng = random.Random(723)
        rows, cols = list(range(4)), list("abc")
        for _ in range(60):
            costs = {(r,c): rng.random() for r in rows for c in cols if rng.random() > .25}
            possible = []
            for p in product([*cols,None],repeat=len(rows)):
                used = [c for c in p if c is not None]
                if len(set(used)) != len(used):
                    continue
                val = sum(costs.get((i,c),1e6) if c else pin_snap.UNMATCHED for i,c in enumerate(p))
                possible.append(val)
            self.assertAlmostEqual(min(possible),pin_snap._assignment(rows,cols,costs)[0],places=9)

    def test_joint_assignment_across_parts(self):
        a = deepcopy(self.route)
        b = deepcopy(self.route)
        b["series"]["part"] = 2
        b["points"][0]["x"] += 3
        m = self.matcher(table(pin(x=199)))
        m.observe(a); m.observe(b)
        self.assertEqual(m.finish()["matched_points"],1)
        m.apply(a); m.apply(b)
        self.assertIn("pin_match",a["points"][0])
        self.assertNotIn("pin_match",b["points"][0])

    def test_cli_batch_roundtrip_thumbnails_no_overwrite(self):
        self.matcher()
        dest = self.d / "assigned"
        args = [sys.executable,"-B","-m","learner","snap-pins",str(DEMO),
                "--pins",str(self.file),"--map",str(MAP),"-o",str(dest)]
        proc = subprocess.run(args, cwd=launcher_core.ROOT,capture_output=True,timeout=30)
        self.assertEqual(proc.returncode,0,proc.stderr)
        self.assertEqual(json.loads(proc.stdout)["pin_snap"]["matched_points"],1)
        self.assertEqual(validate_series(dest/"series.json",MAP)["verified_routes"],[1,2,3])
        new, thumbs = read_archive(dest/R1.name)
        self.assertEqual(thumbs,self.thumbs)
        self.assertEqual(new["points"][0]["x"],200)
        self.assertEqual(new["points"][0]["t"],self.route["points"][0]["t"])
        self.assertEqual(new["points"][0]["thumbnail_t"],self.route["points"][0]["thumbnail_t"])
        self.assertEqual(subprocess.run(args, cwd=launcher_core.ROOT,capture_output=True,timeout=30).returncode,2)

    def test_cli_single_separate_destination(self):
        self.matcher()
        dest = self.d / "assigned.groute"
        args = [sys.executable,"-B","-m","learner","snap-pins",str(R1),
                "--pins",str(self.file),"--map",str(MAP),"-o",str(dest)]
        proc = subprocess.run(args,cwd=launcher_core.ROOT,capture_output=True,timeout=30)
        self.assertEqual(proc.returncode,0,proc.stderr)
        self.assertEqual(json.loads(proc.stdout)["pin_snap"]["matched_points"],1)
        self.assertEqual(read_archive(dest)[1],self.thumbs)


if __name__ == "__main__":
    unittest.main()

