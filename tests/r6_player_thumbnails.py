#!/usr/bin/env python3
"""Verify byte-for-byte loopback WebPs and route time/ID binding on P02–P29.

This test makes explicit authenticated requests for all points, unlike the UI,
which fetches only visible rows. No game, account or user progress is required.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import sys
import tempfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner import player
from learner.tests.test_r4_player import serving, request


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe",type=Path,required=True)
    parser.add_argument("--data",type=Path,default=ROOT/"data"/"snezhnaya_7_0")
    args=parser.parse_args()
    class Catalog(player.Player):
        def executable(self):
            return args.probe.resolve()
    with tempfile.TemporaryDirectory(prefix="r6-thumb-") as temp:
        os.environ.pop("LOCALAPPDATA",None)
        db=Path(temp)/"progress"
        os.environ["TG_R4_PROBE_LOCAL"]=str(db)
        app=Catalog(args.data/"series.json")
        view=app.action({"op":"state"})
        assert view["anchor_verified"] and not view["candidate"] and not view["manual_only"] and view["auto"]=="off"
        assert len(view["parts"])==28 and all(p["available"] for p in view["parts"])
        count, distinct, stale = 0,set(),None
        with serving(app) as srv:
            for n in range(2,30):
                base=dict(part=n,revision=view["revision"])
                listing=app.action(dict(op="list",**base))
                if stale is not None:
                    assert request(srv,stale,url="/api/thumb")[0]==400
                with ZipFile(args.data / f"P{n:02}.groute") as z:
                    route=json.loads(z.read("route.json"))
                    for item,p in zip(listing["items"], route["points"], strict=True):
                        assert (item["time"],item["id"],item["kind"])==(p["t"],p["id"],p["kind"])
                        assert item["has_thumbnail"] and "thumbnail" not in item
                        stale=dict(**base,ticket=listing["ticket"],id=item["id"])
                        code,headers,b=request(srv,stale,url="/api/thumb")
                        assert code==200 and headers["Content-Type"]=="image/webp"
                        assert headers["Cache-Control"]=="no-store" and b==z.read(p["thumbnail"])
                        count+=1
                        distinct.add(sha256(b).digest())
        assert not db.exists() and count==436 and len(distinct)==407
        print(json.dumps(dict(loopback="authenticated POST /api/thumb",parts=28,
            point_id_and_time_equal_to_archive=count,byte_exact_webps=count,unique_payloads=len(distinct),
            previous_chapter_ticket_denials=27,progress_writes=0,field_accuracy_verified=False)))


if __name__ == "__main__":
    main()
