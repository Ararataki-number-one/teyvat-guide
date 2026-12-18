#!/usr/bin/env python3
"""Exercise native --r4-status and route commands against isolated R10 progress."""
import argparse
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from learner import player


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--series", type=Path, required=True)
    parser.add_argument("--pins", type=Path, required=True)
    args = parser.parse_args()
    probe, series, pins = (x.resolve(strict=True) for x in (args.probe, args.series, args.pins))
    official = json.loads(pins.read_bytes())
    ids = [item["id"] for item in official["pins"]]
    assert len(ids) == len(set(ids)) == 725
    with tempfile.TemporaryDirectory(prefix="teyvat-r10-") as temp:
        work = Path(temp)
        catalog = work / "catalog"
        catalog.mkdir()
        for path in series.parent.iterdir():
            if path == series or path.suffix in (".groute", ".gmap"):
                # These inputs are read-only throughout. Only the copied data below is rewritten.
                shutil.copy2(path, catalog / path.name)
        companion = catalog / "official_collectibles.json"
        shutil.copy2(pins, companion)
        db = work / "progress.sqlite"
        env = {**os.environ, "TG_R4_PROBE_LOCAL": str(work)}
        def invoke(*opts):
            r = subprocess.run([str(probe), "--series", str(catalog / series.name), *opts],
                               env=env, text=True, encoding="utf-8",
                               capture_output=True, check=True, timeout=30)
            return json.loads(r.stdout)

        initial = invoke("--r4-status")
        assert (initial["official_completed"], initial["official_total"]) == (0, 725)
        assert not db.exists(), "read-only status must not create the database"
        with sqlite3.connect(db) as conn:
            conn.execute("CREATE TABLE progress_v1(route TEXT NOT NULL,id TEXT NOT NULL,"
                         "status INTEGER NOT NULL,PRIMARY KEY(route,id))")
        old = invoke("--r4-status")
        assert old == initial
        with sqlite3.connect(db) as conn:
            assert conn.execute("SELECT name FROM sqlite_master WHERE name='official_progress_v1'").fetchone() is None
        active = next(part for part in old["parts"] if part["markable"] and part["total"])
        x = active["number"]
        first = invoke("--r4-list-part", str(x))
        assert not any(row["status"] for row in first["items"])
        invoke("--r5-set-item", str(x), "1", "1", "--expect-route", first["route_key"])
        with sqlite3.connect(db) as conn:
            conn.executemany("INSERT INTO official_progress_v1 VALUES(?,?,?,?)",
                [(official["map_sha256"], ids[0], 1, 1),
                 (official["map_sha256"], ids[1], 0, 2),
                 (official["map_sha256"], 1, 1, 3),
                 ("f"*64, ids[2], 1, 4)])
        mixed = invoke("--r4-status")
        source = player.Source(catalog / series.name)
        source.status, source.current = player.read_status(mixed, source)
        assert source.snapshot()["official_progress"] == {"completed": 1, "total": 725}
        assert (mixed["official_completed"], mixed["official_total"]) == (1, 725)
        assert mixed["map_sha256"] == official["map_sha256"]
        assert next(part for part in mixed["parts"] if part["number"] == x)["completed"] == 1
        edited = invoke("--r4-mark-part", str(x))
        marked = invoke("--r4-status")
        assert edited == marked, "route commands must return the same catalog shape as status"
        assert marked["official_completed"] == 1
        assert next(part for part in marked["parts"] if part["number"] == x)["completed"] == active["total"]
        invoke("--r5-reset-part", str(x), "--expect-route", first["route_key"])
        reset = invoke("--r4-status")
        assert reset["official_completed"] == 1
        assert next(part for part in reset["parts"] if part["number"] == x)["completed"] == 0
        bad = dict(official, map_sha256="f"*64)
        companion.write_text(json.dumps(bad), encoding="utf-8")
        invalid = invoke("--r4-status")
        assert (invalid["official_completed"], invalid["official_total"]) == (0, 0)
        companion.unlink()
        missing = invoke("--r4-status")
        assert (missing["official_completed"], missing["official_total"]) == (0, 0)
        print(json.dumps({"official_pins": len(ids), "verified_route_parts": sum(x["available"] for x in initial["parts"]),
                          "legacy_read_only": True, "missing_and_wrong_atlas_refused": True,
                          "route_reset_isolated": True, "unscoped_unknown_rows_ignored": True, "python_launcher_status": True}))


if __name__ == "__main__":
    main()
