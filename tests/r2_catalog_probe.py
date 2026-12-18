#!/usr/bin/env python3
"""Independent accounting for the supplied BV1BMgj6MEz4 titles. Never pose data."""
import argparse
import json
from pathlib import Path

# Cumulative last chest ID in each title P2..P28. Achievement count is a
# separate cumulative counter; it lags by one in the supplied catalog.
CHEST = (19,26,46,66,79,88,97,114,127,142,158,169,182,199,
         216,235,245,254,270,279,280,288,301,313,326,342,346)
REALMS = {3:1,5:2,7:3,18:4,24:5}
QUESTS = {2:("雪原上的猎手","影域的遗留"),3:("时常于水波之下",),
          9:("为寻一块冰镜的碎片","如汐歌幽诉之地","潮自回声"),
          16:("沉船驶过,没有敲钟","在回环的宁静中"),
          22:("如迷宫囚禁她的奴仆","为她所颂轻柔之歌"),
          24:("一场特殊的选拔","像一个雪球一样")}


def need(ok,name):
    if not ok: raise AssertionError(name)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("attachment",type=Path)
    p.add_argument("manifest",type=Path)
    args=p.parse_args()
    raw=json.loads(args.attachment.read_text(encoding="utf-8-sig"))
    m=json.loads(args.manifest.read_text(encoding="utf-8-sig"))
    parts=m["parts"]
    need(raw["bvid"]==m["bvid"]=="BV1BMgj6MEz4","BVID")
    need([x["part"] for x in parts]==list(range(1,32)),"31 exact P numbers")
    need(sum(x["duration"] for x in raw["pages"])==23005,"duration")
    found={}
    for original,row in zip(raw["pages"],parts):
        i=row["part"]; expected=row["expected"]
        need(row["title"]==original["part"],f"P{i} mutated title")
        need(int(row["cid"])==original["cid"],f"P{i} mismatched CID")
        need(row["role"]==("summary" if i in (1,30) else "correction" if i==31 else "main"),f"P{i} role")
        need(row["route"] is None,f"P{i} catalog pretends to have compiled route")
        for kind,ids in expected.get("ids",{}).items():
            found.setdefault(kind,[]).extend(ids)
        if 2<=i<=28:
            end=CHEST[i-2]; start=1 if i==2 else CHEST[i-3]+1
            need(expected["ids"]["chest"]==list(range(start,end+1)),f"P{i} chest interval")
        elif i==31:
            need(not expected.get("ids",{}).get("chest"),"P31 correction repeats must not get canonical chest IDs")
        for q in QUESTS.get(i,()):
            need(q in expected.get("quests",[]),f"P{i} quest {q}")
    wanted=dict(chest=346,oculus=140,wingdrop=58,button=140,blueprint=9,mora=1)
    for kind,n in wanted.items():
        need(sorted(found[kind])==list(range(1,n+1)),f"{kind} has gap, relabel or duplicate")
    print(json.dumps(dict(parts=31,canonical_title_ids=wanted,title_achievement_counter=345,
          numbered_realms_in_titles=REALMS,catalog_duration_seconds=23005,
          routes_without_media=0,p31_reference_chests=36),indent=2,ensure_ascii=False))


if __name__=="__main__":
    main()
