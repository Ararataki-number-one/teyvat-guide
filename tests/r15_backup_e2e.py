#!/usr/bin/env python3
"""Offline proof: actual portable catalog updates SQLite and rolls a verified vault."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--series", required=True, type=Path)
    args = parser.parse_args()
    probe, series = args.probe.resolve(strict=True), args.series.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="tg-r15-vault-") as work:
        work = Path(work)
        state = work / "progress.sqlite"

        def invoke(*options):
            run = subprocess.run(
                [str(probe), "--series", str(series), "--progress", str(state), *options],
                check=True, capture_output=True, timeout=45,
            )
            return json.loads(run.stdout)

        before = invoke("--r4-status")
        backups = work / "backups"
        assert not backups.exists()
        target = next(x for x in before["parts"] if x["markable"] and x["total"] >= 2)
        p = str(target["number"])
        key = target["route_key"]
        result = invoke("--r5-set-item", p, "1", "1", "--expect-route", key)
        assert next(x for x in result["parts"] if x["number"] == int(p))["completed"] == 1
        snapshot, = backups.glob("backup_*.json")
        raw = snapshot.read_bytes()
        stored = json.loads(raw)
        assert raw.startswith(b'{"payload":')
        payload = raw.removeprefix(b'{"payload":').rsplit(b',"sha256":', 1)[0]
        assert hashlib.sha256(payload).hexdigest() == stored["sha256"]
        assert hashlib.sha256(raw).hexdigest() == snapshot.with_name(snapshot.name + ".tg-auto").read_text().strip()
        page = next(x for x in stored["payload"]["parts"] if x["part"] == int(p))
        assert sum(x["state"] == 1 for x in page["points"]) == 1
        assert len(stored["payload"]["parts"]) == 28
        second = invoke("--r5-set-item", p, "2", "1", "--expect-route", key)
        assert next(x for x in second["parts"] if x["number"] == int(p))["completed"] == 2
        assert list(backups.glob("backup_*.json")) == [snapshot] and snapshot.read_bytes() == raw
        print("PASS portable native catalog: 28-part SHA-256 vault on first progress change; immediate second change persisted without another backup.")


if __name__ == "__main__":
    main()
