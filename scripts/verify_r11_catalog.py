#!/usr/bin/env python3
"""Validate actual native CLI ⇄ R11 launcher category/reset contracts, offline."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from learner import player

EXPECTED = {"chest": 407, "oculus": 145, "wingdrop": 42, "mora": 113, "spincrystal": 18}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--probe", type=Path, required=True)
    p.add_argument("--series", type=Path, required=True)
    p.add_argument("--pins", type=Path, required=True)
    args = p.parse_args()
    probe, series, pins = (x.resolve(strict=True) for x in (args.probe, args.series, args.pins))
    doc = json.loads(pins.read_bytes())
    sha = doc["map_sha256"]
    assert Counter(pin["kind"] for pin in doc["pins"]) == EXPECTED
    with tempfile.TemporaryDirectory(prefix="teyvat-r11-") as temp:
        d = Path(temp)
        catalog = d / "catalog"
        catalog.mkdir()
        for src in series.parent.iterdir():
            if src == series or src.suffix in (".groute", ".gmap"):
                shutil.copy2(src, catalog / src.name)
        manifest = catalog / series.name
        official = catalog / "official_collectibles.json"
        shutil.copy2(pins, official)
        db = d / "progress.sqlite"
        env = {**os.environ, "TG_R4_PROBE_LOCAL": str(d)}

        def invoke(*opts, ok=True):
            r = subprocess.run([str(probe), "--series", str(manifest), *opts], env=env,
                               encoding="utf-8", capture_output=True, timeout=45)
            assert (r.returncode == 0) == ok, r.stderr
            return json.loads(r.stdout) if ok else None

        def expect_counts(obj, count):
            assert obj["official_total"] == 725 and obj["official_completed"] == sum(count.values()), obj
            assert re.fullmatch(r"[0-9a-f]{64}", obj["official_revision"])
            assert obj["official_categories"] == {k: {"total": v, "completed": count.get(k, 0),
                  "remaining": v-count.get(k, 0)} for k,v in EXPECTED.items()}

        def tables():
            with sqlite3.connect(db) as conn:
                return tuple(conn.execute("SELECT * FROM " + t + " ORDER BY 1,2,3").fetchall()
                             for t in ("progress_v1", "series_focus_v2", "route_versions_v3", "official_progress_v1"))

        original = invoke("--r4-status")
        assert not db.exists()
        expect_counts(original, {})
        available = [x for x in original["parts"] if x["available"]]
        assert len(available) == 28
        first = available[0]
        point = invoke("--r4-list-part", str(first["number"]))["items"][0]
        edit = invoke("--r5-set-item", str(first["number"]), "1", "1", "--expect-route", first["route_key"])
        expect_counts(edit, {})
        used = {}
        selected = []
        for pin in doc["pins"]:
            k = pin["kind"]
            if len(used.get(k, [])) < 2:
                used.setdefault(k, []).append(pin["id"])
                selected.append(pin["id"])
        bvid = original["bvid"]
        other = "e"*64
        with sqlite3.connect(db) as conn:
            conn.execute("INSERT OR REPLACE INTO series_focus_v2 VALUES(?,?,?,?)",
                         (bvid, first["number"], first["route_key"], point["id"]))
            conn.executemany("INSERT INTO official_progress_v1 VALUES(?,?,?,?)",
                             [(sha, pin, 1, i+10) for i,pin in enumerate(selected)] +
                             [(sha, 1, 1, 1), (sha, 2, 0, 2), (other, selected[0], 1, 3)])
        populated = invoke("--r4-status")
        expect_counts(populated, dict.fromkeys(EXPECTED, 2))
        # Verify the production launcher's parsing of actual native status.
        source = player.Source(manifest)
        source.status, source.current = player.read_status(populated, source)
        snapshot = source.snapshot()
        assert snapshot["official_progress"]["completed"] == 10
        begin = tables()
        verb = "--r11-reset-official"
        invoke(verb, "--expect-map", other, ok=False)
        invoke(verb, "--expect-bvid", "BV1xx0000000", ok=False)
        with sqlite3.connect(db) as conn:
            conn.execute("UPDATE official_progress_v1 SET updated_at=updated_at+25 WHERE map_sha256=? AND pin_id=?", (sha, selected[0]))
        invoke(verb, "--expect-official-revision", populated["official_revision"], ok=False)
        fresh = invoke("--r4-status")
        assert fresh["official_revision"] != populated["official_revision"]
        expect_counts(fresh, dict.fromkeys(EXPECTED, 2))
        status = invoke(verb, "--expect-map", sha, "--expect-bvid", bvid,
                        "--expect-official-revision", fresh["official_revision"])
        assert status["version"] == 1 and status["bvid"] == bvid and status["demo"] is False
        assert status["reset_official"] is True and status["cleared"] == 10
        final = invoke("--r4-status")
        expect_counts(final, {})
        assert fresh["parts"] == final["parts"]
        end = tables()
        assert end[:3] == begin[:3] and end[3] == [(other, selected[0], 1, 3)]
        # Absent sidecar is never a wide or unconstrained reset.
        official.unlink()
        invoke(verb, "--expect-map", sha, ok=False)
        assert tables() == end
        print(json.dumps({"verified_parts": 28, "categories": EXPECTED, "verified_pins": 725,
                          "cleared": status["cleared"], "stale_reset_refused": True,
                          "route_cursor_and_foreign_atlas_unchanged": True,
                          "native_launcher_interop": True}))


if __name__ == "__main__":
    main()
