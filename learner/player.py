"""Local, capability-protected desktop shell. No network data, page embedding or shell commands."""
from __future__ import annotations

from contextlib import ExitStack
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
import threading
import time
from types import MappingProxyType
import webbrowser

from . import launcher_core as core
from . import live_diag
from .groute_learner.groute_io import _unique, _nonfinite, THUMB
from .native_elevation import ElevatedGuide, launch_elevated
from .player_guard import StopSignal, read_thumbnail, route_stamp
from .groute_learner.series_catalog import BVID, parse_title, read_doc, validate_manifest

ROOT = core.ROOT
ASSET_DIR = Path(__file__).with_name("player_ui")
PIN_TYPES = ("chest", "oculus", "investigate", "wingdrop", "button", "blueprint", "mora", "spincrystal", "teleport")
PIN_ASSETS = tuple(f"pin_{kind}.png" for kind in PIN_TYPES)
PNG_ASSETS = PIN_ASSETS + ("itto_hero.png", "ushi_happy.png", "ushi_celebrate.png", "ushi_sleepy.png", "onikabuto.png")
ASSETS = MappingProxyType({"/": ("index.html", "text/html; charset=utf-8"),
          "/player.js": ("player.js", "text/javascript; charset=utf-8"),
          "/player.css": ("player.css", "text/css; charset=utf-8"),
          "/mascot.svg": ("mascot.svg", "image/svg+xml"),
          "/crest.svg": ("crest.svg", "image/svg+xml"),
          **{"/" + name: (name, "image/png") for name in PNG_ASSETS}})
DEMO_BVID = "BV1xx0000000"
DEMO_SHA = "af640220000cfe6312d4681758da377024df36c03ab6ad03614fb15199054ac3"
SCOPES = {"real", "demo"}
SNEZH_SHA = "98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"
# SHA-256 of the 28 lowercase route.json SHA-256 strings, ASCII, P02..P29.
# This is independent of zip metadata and of user-provided manifest assertions.
V3_ROUTE_KEYS = "a092fca18784f7b5e9a00c3563baf2626995063c5fa93574234d4aba366b169c"
V4_ROUTE_KEYS = "7f43b12b7163f5ac5411827543eb1c5235adc8626a62ec37845f206cc2a1b66e"
R5_P02_KEY = "c1f2acad300a83517b6693ba64042685ab15449d4be6d73d899b41b324abec32"
HIDE_CONSOLE = getattr(subprocess, "CREATE_NO_WINDOW", 0)


def check_assets():
    for name, _ in ASSETS.values():
        p = ASSET_DIR / name
        if p.is_symlink() or not p.is_file() or not 0 < p.stat().st_size <= 512 << 10:
            raise ValueError("缺少启动页资源，请完整解压。")
        if name in PIN_ASSETS:
            with p.open("rb") as stream:
                header = stream.read(26)
            # Fixed supplied 64×64, eight-bit RGBA cutouts. Never serve filenames from a catalog.
            if header != b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0@\0\0\0@\x08\x06":
                raise ValueError("点位图标损坏，请完整解压。")


def part_video_url(bvid, part, *, demo=False):
    """Construct (never follow) the only outbound link permitted by the player launcher."""
    if (demo or bvid == DEMO_BVID or not isinstance(bvid, str)
            or not re.fullmatch(r"BV[A-Za-z0-9]{10}", bvid)
            or type(part) is not int or not 1 <= part <= 256):
        return None
    return f"https://www.bilibili.com/video/{bvid}?p={part}"


def json_read(raw):
    return json.loads(raw.decode("utf-8"), object_pairs_hook=_unique, parse_constant=_nonfinite)


def child(argv, timeout=180):
    return subprocess.run(list(map(str, argv)), cwd=ROOT, env=core.paths_for_child(),
                          shell=False, stdin=subprocess.DEVNULL, capture_output=True,
                          creationflags=HIDE_CONSOLE, timeout=timeout)


def pick_series():
    from tkinter import Tk, filedialog as fd
    window = Tk()
    try:
        window.withdraw()
        chosen = fd.askopenfilename(title="选择本地系列清单 series.json", parent=window,
                                    filetypes=(("系列清单", "*.json"),))
        result = None
        if chosen:
            series = core.local(chosen, "系列清单", (".json",))
            doc = validate_manifest(read_doc(series))
            check_series(doc, False)
            candidate = series.parent / doc["map"]
            if not candidate.is_file():
                alt = fd.askopenfilename(title="选择学习时的 " + doc["map"], parent=window,
                                         filetypes=(("配套地图", "*.gmap"),))
                if not alt:
                    print("null")
                    return
                candidate = Path(alt)
            result = [str(series), str(core.local(candidate, "配套地图", (".gmap",)))]
        print(json.dumps(result))
    except (ValueError, OSError, TypeError, RecursionError):
        print(json.dumps({"error": "系列或地图无效。正式导入需要含路线、地图名和摘要的 series.json，示例请切换演示。"}))
    finally:
        window.destroy()


def check_series(doc, demo):
    if not doc.get("map") or not doc.get("map_sha256") or not any(p["route"] for p in doc["parts"]):
        raise ValueError("这是标题目录或缺少地图摘要，需要含实际路线的 series.json。")
    if demo:
        if doc["bvid"] != DEMO_BVID or doc["map_sha256"] != DEMO_SHA:
            raise ValueError("示例文件与内置合成系列不一致。")
    elif doc["bvid"] == DEMO_BVID or doc["map_sha256"] == DEMO_SHA:
        raise ValueError("合成系列不能用于正式进度。请在高级设置里切换到演示。")


def check_result(obj, source):
    if not (isinstance(obj, dict) and type(obj.get("version")) is int and obj["version"] == 1
            and obj.get("demo") is source.demo and obj.get("bvid") == source.doc["bvid"]):
        raise ValueError("原生端返回的系列或版本不匹配。")


def official_counts(obj, source):
    """An absent optional R10 block (older native) is not zero progress."""
    keys = ("official_total", "official_completed", "official_completed_ids")
    if source.demo or not any(k in obj for k in keys):
        return None
    total, count, ids = (obj.get(k) for k in keys)
    digest = obj.get("map_sha256")
    if (not isinstance(digest, str) or not re.fullmatch(r"[a-f0-9]{64}", digest)
            or digest != source.doc.get("map_sha256") or obj.get("official_invalid") is True
            or type(total) is not int or type(count) is not int or not 0 <= count <= total <= 16384
            or not isinstance(ids, list) or len(ids) != count
            or any(type(i) is not int or not 0 < i <= 2**53-1 for i in ids)
            or len(set(ids)) != count):
        return None
    progress = {"completed": count, "total": total}
    if "official_categories" in obj:
        groups = obj["official_categories"]
        if not isinstance(groups, dict) or len(groups) > 64:
            return None
        checked = {}
        for kind, row in groups.items():
            if (not isinstance(kind, str) or not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", kind)
                    or not isinstance(row, dict) or set(row) != {"total", "completed", "remaining"}
                    or any(type(v) is not int or not 0 <= v <= total for v in row.values())
                    or row["total"] != row["completed"] + row["remaining"]):
                return None
            checked[kind] = row.copy()
        if sum(r["total"] for r in checked.values()) != total or sum(r["completed"] for r in checked.values()) != count:
            return None
        progress["categories"] = checked
    return progress


def read_status(obj, source):
    check_result(obj, source)
    status = {}
    valid = {p["part"]: p["route"] for p in source.doc["parts"]}
    if not isinstance(obj.get("parts"), list):
        raise ValueError("未收到分 P 状态。")
    for row in obj["parts"]:
        if not isinstance(row, dict):
            raise ValueError("分 P 状态无效。")
        n = row.get("number")
        if (type(n) is not int or n not in valid or n in status or type(row.get("available")) is not bool
                or (row["available"] and not valid[n])):
            raise ValueError("分 P 编号或可用状态不一致。")
        if not all(type(row.get(k)) is int and 0 <= row[k] <= 4096
                   for k in ("completed", "total", "remaining", "skipped")):
            raise ValueError("原生进度不是有效计数。")
        if (row["remaining"] != row["total"] - row["completed"]
                or row["skipped"] > row["remaining"] or (not row["available"] and row["total"])):
            raise ValueError("原生进度计数不一致。")
        status[n] = {k: row[k] for k in ("available", "completed", "total", "remaining", "skipped")}
        key = row.get("route_key", "")
        if not isinstance(key, str) or (row["available"] and not re.fullmatch(r"[0-9a-f]{64}", key)):
            raise ValueError("路线校验标识无效。")
        status[n]["route_key"] = key
        status[n]["markable"] = row.get("markable") is True and row["available"] and row["total"] > 0
    if (set(status) != set(valid) or type(obj.get("current")) is not int
            or (obj["current"] and obj["current"] not in valid)):
        raise ValueError("系列清单与进度列表不一致。")

    source.official_progress = official_counts(obj, source)
    revision = obj.get("official_revision")
    source.official_revision = (revision if source.official_progress and "categories" in source.official_progress
                                and isinstance(revision, str) and re.fullmatch(r"[0-9a-f]{64}", revision) else None)
    source.apply_policy(obj, status)
    return status, obj["current"]


def read_list(obj, source, n):
    check_result(obj, source)
    if not (obj.get("route_key") == source.status[n]["route_key"]
            and type(obj.get("number")) is int and obj["number"] == n
            and isinstance(obj.get("items"), list) and len(obj["items"]) <= 4096):
        raise ValueError("原生点位清单不匹配。")
    items, ids = [], set()
    for i, item in enumerate(obj["items"], 1):
        if not isinstance(item, dict):
            raise ValueError("无效点位。")
        pid, state = item.get("id"), item.get("state")
        if (not isinstance(pid, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", pid) or pid in ids
                or state not in ("pending", "completed", "skipped")
                or type(item.get("ordinal")) is not int or item["ordinal"] != i
                or not isinstance(item.get("kind"), str) or type(item.get("sequence")) is not int
                or not 0 <= item["sequence"] <= 99999):
            raise ValueError("点位状态、类别或编号无效。")
        second = item.get("time")
        thumb = item.get("thumbnail", "")
        if (type(second) not in (int, float) or not 0 <= second <= 1e9
                or not isinstance(thumb, str) or (thumb and not THUMB.fullmatch(thumb))
                or item.get("has_thumbnail") is not bool(thumb)):
            raise ValueError("点位时间或截图不正确。")
        segment, tp = item.get("segment", 0), item.get("teleport")
        if type(segment) is not int or not 0 <= segment <= 2**31 - 1:
            raise ValueError("点位分段无效。")
        if tp is not None:
            if ("segment" not in item or not isinstance(tp, dict) or set(tp) != {"kind", "label", "thumbnail"}
                    or tp["kind"] not in ("waypoint", "statue") or not isinstance(tp["label"], str)
                    or not 0 < len(tp["label"]) <= 1024 or not isinstance(tp["thumbnail"], str)
                    or not THUMB.fullmatch(tp["thumbnail"])):
                raise ValueError("传送参考图信息无效。")
        ids.add(pid)
        items.append({"id": pid, "ordinal": i, "state": state, "kind": item["kind"][:24],
                      "hint": str(item.get("hint", ""))[:2048], "sequence": item["sequence"],
                      "label": str(item.get("label") or "")[:64], "time": second,
                      "segment": segment, "teleport": tp,
                      "has_thumbnail": bool(thumb), "thumbnail": thumb})
    if len(items) != source.status[n]["total"]:
        raise ValueError("清单数量已变化，请刷新。")
    return items


def card(row, status):
    exp = parse_title(row["title"], row["role"])
    label = exp.get("label") or row["title"]
    region = re.sub(r"\s*[(（]\s*\d+\s*[)）]\s*$", "", label)
    data = dict(number=row["part"], label=label, region=region, title=row["title"],
                duration=core.duration(row.get("duration", 0)) if row.get("duration") else "",
                counts={**exp["counts"], **exp.get("extra_counts", {})}, realms=exp["realms"],
                available=False, markable=False, completed=0, total=0, remaining=0, skipped=0)
    if status:
        data.update({k:v for k,v in status.items() if k != "route_key"})
    counts = row.get("actual", {}).get("counts") if isinstance(row.get("actual"), dict) else None
    if (data["available"] and isinstance(counts, dict)
            and all(k in core.KINDS and type(v) is int and 0 <= v <= 4096 for k,v in counts.items())
            and sum(counts.values()) == data["total"]):
        data["candidates"] = {k: counts[k] for k in core.KINDS if counts.get(k)}
    if not data["available"]:
        data["reason"] = "缺少或无法校验路线" if row["route"] else "仅标题"
    return data


class Source:
    """One vetted selection. All commands pin its absolute paths; never take argv from the page."""
    def __init__(self, series=None, atlas=None, *, demo=False):
        self.demo = demo
        self.series = self.atlas = self.digest = None
        self.status = {}
        self.official_progress = self.official_revision = None
        self.current = 0
        self.warning = ""
        self.revision = secrets.token_hex(12)
        if demo:
            series = core.demo_series()
        if not series:
            self.doc = core.load_catalog()
        else:
            self.series = core.local(series, "分 P 清单", (".json",))
            self.doc = validate_manifest(read_doc(self.series))
            self.digest = core.sha256(self.series)
            check_series(self.doc, demo)
            self.atlas = core.local(atlas or self.series.parent / self.doc["map"], "配套地图", (".gmap",))
            core.map_info(self.atlas)
            if self.atlas.name != self.doc["map"]:
                raise ValueError("配套地图名称不符，请选择原始地图。")
            # Native verifies the full hash before activation. Do not hash a large atlas twice.
        self.manual_only = True  # no consent or data quality inferred from unverified JSON
        self.auto_scope, self.saved_auto = "", "off"
        self.candidate = self.r5_p02 = self.anchor_verified = False
        self.rows = {p["part"]: p for p in self.doc["parts"]
                     if self.doc["bvid"] != BVID or 2 <= p["part"] <= 29}

    def apply_policy(self, native, status):
        doc = self.doc
        official = doc["bvid"] == BVID
        atlas = doc.get("map_sha256") == SNEZH_SHA
        self.r5_p02 = official and atlas and status.get(2, {}).get("route_key") == R5_P02_KEY
        self.auto_scope, self.saved_auto = "", "off"
        self.anchor_verified = False
        parts = {p["part"]: p.get("route") for p in doc["parts"]}
        exact = (not self.demo and official and atlas and native.get("map_sha256") == SNEZH_SHA
                 and doc.get("map") == "snezhnaya_7_0.gmap"
                 and doc.get("review_status") == "anchor_verified_v3"
                 and doc.get("evidence") == "v3_supplied_video_routes_anchor_checked"
                 and doc.get("auto_mark_allowed") is True and doc.get("auto_mark_requires_opt_in") is True
                 and native.get("auto_mark_allowed") is True and native.get("auto_mark_requires_opt_in") is True
                 and set(parts) == set(status) == set(range(1, 32))
                 and all(not parts[n] and not status[n].get("available") for n in (1, 30, 31))
                 and set(self.rows) == set(range(2, 30)))
        if exact and all(parts[n] and status[n].get("markable") is True and status[n].get("available") is True
                         and re.fullmatch(r"[a-f0-9]{64}", status[n].get("route_key", "")) for n in self.rows):
            keys = "".join(status[n]["route_key"] for n in range(2, 30))
            digest = hashlib.sha256(keys.encode("ascii")).hexdigest()
            if (digest == native.get("auto_scope") and
                    (digest, doc.get("default_scale")) in ((V3_ROUTE_KEYS, 1.43), (V4_ROUTE_KEYS, 1.46))):
                self.auto_scope = digest
                self.anchor_verified = True
                value = native.get("saved_auto_mode")
                self.saved_auto = value if value in ("core","all") else "off"
        self.candidate = official and atlas and not self.anchor_verified
        self.manual_only = not self.anchor_verified

    def args(self):
        if not self.series or self.series.is_symlink() or core.sha256(self.series) != self.digest:
            raise ValueError("清单已变化或未导入，请重新选择。")
        if self.atlas.is_symlink():
            raise ValueError("检测到地图链接，请重新选择。")
        return ["--demo"] if self.demo else ["--series", str(self.series), "--map", str(self.atlas)]

    def snapshot(self):
        return {"scope": "demo" if self.demo else "real", "revision": self.revision,
                "official_progress": self.official_progress,
                "bvid": self.doc["bvid"], "current": self.current, "warning": self.warning,
                "candidate": self.candidate, "manual_only": self.manual_only,
                "r5_p02": self.r5_p02, "anchor_verified": self.anchor_verified,
                "parts": [{**card(self.rows[k], self.status.get(k)),
                           "video_url": part_video_url(self.doc["bvid"], k, demo=self.demo)} for k in sorted(self.rows)]}


def discover():
    cfg = core.default_config()
    for series, atlas in ((ROOT / "data" / "snezhnaya_7_0" / "series.json", None),
                          (ROOT / "routes" / "series.json", None), (ROOT / "series.json", None),
                          (cfg.get("route"), cfg.get("map"))):
        if not series or Path(series).suffix.lower() != ".json" or not Path(series).is_file():
            continue
        try:
            return Source(series, atlas)
        except (ValueError, TypeError, RecursionError, OSError):
            fallback = Source()
            fallback.warning = "本机系列或地图未通过校验，请重新导入原件。"
            return fallback
    return Source()


def edge_window(proc, restore=False):
    """Only minimize/restore an isolated Edge application started by this launcher, never another tab."""
    if os.name != "nt" or not proc or proc.poll() is not None:
        return False
    import ctypes as ct
    from ctypes import wintypes as w
    user = ct.windll.user32
    callback = ct.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    user.GetWindowThreadProcessId.argtypes = (w.HWND, ct.POINTER(w.DWORD))
    user.GetClassNameW.argtypes = (w.HWND, w.LPWSTR, ct.c_int)
    user.ShowWindowAsync.argtypes = (w.HWND, ct.c_int)
    user.IsWindowVisible.argtypes = (w.HWND,)
    user.EnumWindows.argtypes = (callback, w.LPARAM)
    changed = False

    @callback
    def visit(hwnd, _):
        nonlocal changed
        pid, kind = w.DWORD(), ct.create_unicode_buffer(64)
        user.GetWindowThreadProcessId(hwnd, ct.byref(pid))
        if (pid.value == proc.pid and user.IsWindowVisible(hwnd) and proc.poll() is None
                and user.GetClassNameW(hwnd, kind, len(kind)) and kind.value == "Chrome_WidgetWin_1"):
            changed = bool(user.ShowWindowAsync(hwnd, 9 if restore else 6))
            return not changed
        return True
    user.EnumWindows(visit, 0)
    return changed


class Player:
    def __init__(self, series=None, atlas=None, *, demo=False):
        self.real = Source(series, atlas) if series else discover()
        self.source = Source(demo=True) if demo else self.real
        self.native = self.edge = self.tools = None
        self.minimized = False
        self.lock = threading.Lock()
        self.exited = False
        self.last_event = ""
        cfg = core.default_config()
        self.display = {k: cfg.get(k, v) for k, v in core.DISPLAY_DEFAULTS.items()}
        self.visibility = {k: cfg.get(k, v) for k, v in core.GUIDE_VISIBILITY_DEFAULTS.items()}
        self.sync_display()
        self.theme = cfg.get("theme", "itto")
        self.show_other_parts_markers = cfg.get("show_other_parts_markers", True)
        self.show_official_pins = cfg.get("show_official_pins", True)
        self.navigation_mode = core.canonical_nav(cfg.get("nav_mode"))
        self.marker_filter = cfg.get("marker_filter", "all")
        self.hide_completed = cfg.get("hide_completed", False)
        self.auto = "off"  # never import unscoped legacy consent
        self.sound_cue = cfg.get("sound_cue", True)
        self.official_approval = None
        self.preview = False
        self.approval = self.checklist = None
        self.signal = None
        self.active_part = self.run_id = None
        self.stopping = False

    def sync_display(self):
        # Native chooses between the EXE directory and LocalAppData. In particular,
        # a read-only stale portable config must not mask settings in the latter.
        try:
            exe = core.locate(ROOT, "native")
            if not exe:
                return
            row = child([exe, "--r4-display-status"], timeout=3)
            if row.returncode or not 0 < len(row.stdout) <= 512:
                return
            values = json_read(row.stdout)
            if (isinstance(values, dict) and set(values) in (set(core.DISPLAY_DEFAULTS),
                    core.DISPLAY_DEFAULTS.keys() | core.GUIDE_VISIBILITY_DEFAULTS.keys())
                    and all(core.display_choice(k, v) for k, v in values.items())):
                self.display = {k: values[k] for k in core.DISPLAY_DEFAULTS}
                self.visibility.update({k: values[k] for k in self.visibility if k in values})
        except (OSError, ValueError, TypeError, RecursionError, subprocess.SubprocessError):
            pass  # An older or absent native guide still gets bounded fallback values.

    def executable(self):
        return core.need(ROOT, "native")

    def query(self, op, n=None, *, expected=None, item=None):
        extra = [op] if n is None else [op, str(n)]
        if item is not None:
            extra.extend(map(str, item))
        if expected:
            extra.extend(["--expect-route", expected])
        done = child([self.executable(), *self.source.args(), *extra])
        if done.returncode:
            raise ValueError("原生端未完成操作。请核对系列和地图，先在托盘退出当前引导，再刷新进度。")
        if not 0 < len(done.stdout) <= 32 << 20:
            raise ValueError("原生端没有返回有效数据。")
        return json_read(done.stdout)

    def refresh(self):
        s = self.source
        if s.series:
            previous = s.status
            try:
                s.status, s.current = read_status(self.query("--r4-status"), s)
                s.warning = ""
            except (OSError, ValueError, TypeError, RecursionError, subprocess.SubprocessError):
                s.status = {}
                s.official_progress = s.official_revision = None
                s.apply_policy({}, {})
                s.current = 0
                s.warning = "进度暂不可用。请核对路线、原版地图和程序，或先退出其他引导。"
            self.auto = "off" if s.manual_only else s.saved_auto
            if self.checklist and previous.get(self.checklist[1]) != s.status.get(self.checklist[1]):
                self.checklist = None

    def clear_launch(self):
        if self.signal:
            self.signal.close()
        if isinstance(self.native, ElevatedGuide):
            self.native.close()
        self.signal = self.native = self.run_id = self.active_part = None
        self.stopping = False

    def running(self):
        if self.native is not None and self.native.poll() is not None:
            normal = "引导已停止。" if self.active_part else "采集框预览已结束。"
            self.last_event = normal if not self.native.returncode else "引导未正常退出，请检查系统提示。"
            self.exited = True
            if self.active_part and not self.source.demo:
                # Adopt changes made via the native tray; never import old auto consent.
                cfg = core.default_config()
                self.show_other_parts_markers = cfg.get("show_other_parts_markers", self.show_other_parts_markers)
                self.show_official_pins = cfg.get("show_official_pins", self.show_official_pins)
                self.navigation_mode = core.canonical_nav(cfg.get("nav_mode", self.navigation_mode))
                self.marker_filter = cfg.get("marker_filter", self.marker_filter)
                self.hide_completed = cfg.get("hide_completed", self.hide_completed)
                self.display.update({k: cfg.get(k, v) for k, v in self.display.items()})
                self.visibility.update({k: cfg.get(k, v) for k, v in self.visibility.items()})
                self.sync_display()
                self.sound_cue = cfg.get("sound_cue", self.sound_cue)
            self.clear_launch()
            if self.minimized:
                edge_window(self.edge, restore=True)
                self.minimized = False
        return self.native is not None

    def idle(self):
        if self.running():
            raise ValueError("请先停止当前引导。")

    def writable(self, n):
        self.idle()
        if self.tools and self.tools.poll() is None:
            raise ValueError("请先关闭高级工具和已打开的引导，再修改进度。")
        if not self.source.status[n]["markable"]:
            raise ValueError("当前路线不可修改进度。")

    def snapshot(self):
        active = self.running()
        s = self.source
        can_elevate = os.name == "nt" and not s.demo and s.series is not None
        primary_elevated = (can_elevate and s.doc.get("bvid") == BVID
                            and s.doc.get("map_sha256") == SNEZH_SHA
                            and any(p.get("available") for p in s.status.values()))
        return {**self.source.snapshot(), "running": active, "theme": self.theme, **self.display, **self.visibility,
                "active_part": self.active_part, "run_id": self.run_id, "stopping": self.stopping,
                "can_stop": bool(active and self.signal and not self.stopping),
                "auto": "off" if self.source.manual_only else self.auto,
                "show_other_parts_markers": self.show_other_parts_markers,
                "show_official_pins": self.show_official_pins,
                "marker_filter": self.marker_filter, "hide_completed": self.hide_completed,
                "sound_cue": self.sound_cue, "navigation_mode": self.navigation_mode,
                "can_reset_official": bool(not active and self.source.official_revision
                                           and self.source.official_progress["completed"]
                                           and not (self.tools and self.tools.poll() is None)),
                "can_request_elevation": can_elevate, "primary_elevated": primary_elevated,
                "diagnostic_warning": live_diag.last_warning() if primary_elevated else "",
                "preview": self.preview, "notice": self.last_event}

    def open_list(self, n):
        self.approval = self.checklist = None
        items = read_list(self.query("--r4-list-part", n), self.source, n)
        stamp = None
        if any(i["has_thumbnail"] or i["teleport"] for i in items):
            stamp = route_stamp(self.source.series.parent / self.source.rows[n]["route"])
        # Bind all later operations to this verified view. The page sees neither
        # native keys, local filenames nor archive member names.
        ticket = secrets.token_urlsafe(24)
        self.checklist = (ticket, n, self.source.revision, self.source.status[n]["route_key"],
                          {item["id"]: item for item in items}, stamp)
        public = []
        for item in items:
            view = {k: v for k, v in item.items() if k not in ("thumbnail", "teleport")}
            if item["teleport"]:
                view["teleport"] = {k: item["teleport"][k] for k in ("kind", "label")}
            public.append(view)
        return {"number": n, "ticket": ticket, "items": public}

    def selected_item(self, data):
        n = self.require_part(data)
        view = self.checklist
        if (not view or not isinstance(data["id"], str) or not isinstance(data["ticket"], str)
                or view[:4] != (data["ticket"], n, self.source.revision, self.source.status[n]["route_key"])
                or data["id"] not in view[4]):
            raise ValueError("点位清单已变化，请重新打开。")
        return n, view[4][data["id"]], view

    def thumb(self, data, *, teleport=False):
        if set(data) != {"part", "id", "ticket", "revision"} or data["revision"] != self.source.revision:
            raise ValueError("截图请求不正确。")
        n, item, view = self.selected_item(data)
        if teleport:
            if not item["teleport"]:
                raise ValueError("此段没有传送参考图。")
            return read_thumbnail(self.source, n, item, view[5], teleport=True)
        if not item["has_thumbnail"]:
            raise ValueError("此点没有截图。")
        return read_thumbnail(self.source, n, item, view[5])

    def change_item(self, data):
        n, item, view = self.selected_item(data)
        self.writable(n)
        done = data["done"]
        if type(done) is not bool or done == (item["state"] == "completed"):
            raise ValueError("请核对这条点位的状态。")
        self.checklist = self.approval = None
        # ID maps to the server-owned immutable ordinal. The native write
        # independently rechecks the route key under its progress lock.
        s = self.source
        result = self.query("--r5-set-item", n, expected=view[3], item=(item["ordinal"], int(done)))
        s.status, s.current = read_status(result, s)
        if not s.status[n]["available"] or s.status[n]["route_key"] != view[3]:
            raise ValueError("进度结果与原清单不符，请刷新。")
        fresh = self.open_list(n)
        updated = fresh["items"][item["ordinal"] - 1]
        if updated["id"] != item["id"] or updated["state"] != ("completed" if done else "pending"):
            raise ValueError("未能确认点位的最新状态，请刷新。")
        return {"state": self.snapshot(), "list": fresh}

    def batch(self, op, n, data):
        self.writable(n)
        s = self.source
        reset = op in ("prepare-reset", "reset")
        current = s.status[n]
        count = current["completed"] + current["skipped"] if reset else current["remaining"]
        if op in ("prepare", "prepare-reset"):
            self.approval = self.checklist = None
            if not count:
                raise ValueError("本 P 暂无需要修改的点位。")
            code = secrets.token_urlsafe(20)
            self.approval = (code, n, s.revision, reset, time.monotonic() + 90, current.copy())
            return {"confirm": code, "remaining": current["remaining"], "count": count}
        pending, self.approval = self.approval, None
        if (not pending or pending[:4] != (data["confirm"], n, s.revision, reset)
                or time.monotonic() > pending[4]):
            raise ValueError("确认已失效，请重新检查分 P 后再操作。")
        self.refresh()
        self.require_part(data)
        if s.status[n] != pending[5]:
            raise ValueError("进度已变化，请重新确认。")
        key = pending[5]["route_key"]
        self.checklist = None
        result = self.query("--r5-reset-part" if reset else "--r4-mark-part", n, expected=key)
        s.status, s.current = read_status(result, s)
        now = s.status[n]
        if (not now["available"] or now["route_key"] != key
                or (now["completed"] + now["skipped"] if reset else now["remaining"])):
            raise ValueError("未确认整 P 提交，请刷新后检查进度。")
        return self.snapshot()

    def official_reset(self, op, data):
        """One-use local confirmation. No page-provided atlas, category, ID or native argument."""
        pending, self.official_approval = self.official_approval, None
        self.idle()
        s = self.source
        if s.demo or not s.series or (self.tools and self.tools.poll() is None):
            raise ValueError("请先关闭其他引导或高级工具，再修改正式地图的官方进度。")
        prepare = op == "prepare-official-reset"
        if not prepare and (not pending or not isinstance(data["confirm"], str)
                or not data["confirm"].isascii() or not hmac.compare_digest(data["confirm"], pending[0])
                or time.monotonic() > pending[1] or pending[2] != s.revision):
            raise ValueError("确认已失效。请重新核对官方进度。")
        self.refresh()
        if not s.official_revision or not s.official_progress["completed"]:
            raise ValueError("当前没有可重置的、已校验的官方记录。")
        key = (s.doc["map_sha256"], s.doc["bvid"], s.official_revision)
        count = s.official_progress["completed"]
        if prepare:
            token = secrets.token_urlsafe(24)
            self.official_approval = (token, time.monotonic() + 90, s.revision, key, count)
            return {"confirm": token, "count": count}
        if (key, count) != pending[3:]:
            raise ValueError("官方记录或地图已变化，请重新确认。")
        # Repeat the compare under native's writer mutex/transaction to close the final race.
        raw = self.query("--r11-reset-official", item=("--expect-map", key[0], "--expect-bvid", key[1],
                                                        "--expect-official-revision", key[2]))
        s.status, s.current = read_status(raw, s)
        if (raw.get("reset_official") is not True or type(raw.get("cleared")) is not int
                or raw["cleared"] != count or not s.official_revision or s.official_progress["completed"] != 0):
            raise ValueError("未能核对重置结果，请刷新官方进度。")
        return self.snapshot()

    def require_part(self, data, ready=True):
        n = data.get("part")
        if type(n) is not int or n not in self.source.rows:
            raise ValueError("请选择列表中的一个分 P。")
        if ready and not self.source.status.get(n, {}).get("available"):
            raise ValueError("没有通过校验的路线。请先导入系列和配套地图。")
        return n

    def make_stop(self):
        # The actual guide only runs on Windows. Portable tests may inject an
        # isolated cooperative child here, never a global signal or PID scan.
        return StopSignal() if os.name == "nt" else None

    def start(self, n=None, *, elevated=False):
        self.idle()
        if self.tools and self.tools.poll() is None:
            raise ValueError("请先关闭高级工具和从中启动的伴侣。")
        if elevated and (n is None or self.source.demo or os.name != "nt"):
            raise ValueError("同权限启动只用于正式 Windows 引导。")
        if n is not None and (self.source.auto_scope or self.auto != "off"):
            # Check the live routes and native gate again before forwarding consent.
            chosen_scope = self.source.auto_scope
            self.refresh()
            if self.source.auto_scope != chosen_scope or self.source.manual_only or not self.source.status.get(n, {}).get("markable"):
                raise ValueError("路线状态已变化。请刷新页面，再确认自动标记设置。")
        self.official_approval = None
        options = ["--part", str(n), "--theme", self.theme,
                   "--show-other-parts-markers", "on" if self.show_other_parts_markers else "off",
                   "--show-official-pins", "on" if self.show_official_pins else "off",
                   "--sound-cue", "on" if self.sound_cue else "off", "--nav-mode", self.navigation_mode,
                   "--marker-filter", self.marker_filter, "--hide-completed", "on" if self.hide_completed else "off"]
        if self.visibility["allow_capture"]:
            options.append("--allow-capture")
        if not self.source.demo:
            options += ["--auto-mark-mode", "off" if self.source.manual_only else self.auto]
            if self.source.auto_scope:
                options += ["--expect-auto-set", self.source.auto_scope]
        if self.preview:
            options += ["--calibrate"]
        command = ([str(self.executable()), "--preview-roi"] if n is None else
                   [str(self.executable()), *self.source.args(), *options])
        self.checklist = self.approval = None
        self.signal = self.make_stop() if n is not None else None
        if self.signal:
            command += ["--stop-token", self.signal.token]
        try:
            if elevated:
                self.native = launch_elevated(command, executable=command[0], cwd=ROOT)
            else:
                self.native = subprocess.Popen(command, shell=False, cwd=ROOT, stdin=subprocess.DEVNULL,
                                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except (OSError, ValueError, subprocess.SubprocessError):
            self.clear_launch()
            raise
        self.active_part = n
        self.run_id = secrets.token_urlsafe(18)  # not the OS stop token
        self.exited = self.stopping = False
        try:
            self.native.wait(timeout=.35)
        except subprocess.TimeoutExpired:
            self.last_event = "已请求启动合成演示，演示进度独立保存。" if self.source.demo else "已请求启动引导，请切回原神。"
            if n is None:
                self.last_event = "请将原神切到前台。只预览采集框 5 秒，不写进度。"
            self.minimized = edge_window(self.edge)
            return
        self.clear_launch()
        raise ValueError("引导已退出。请检查系统提示，先退出其他引导，再继续。")

    def stop(self, run_id):
        if not self.running() or not self.signal or run_id != self.run_id or self.stopping:
            raise ValueError("当前没有可停止的本次引导，请刷新。")
        self.signal.send()
        self.stopping = True
        self.last_event = "正在停止本次引导，请稍候。"
        # Never force termination. Hold the event until the child has actually
        # exited. A slow save remains visible in the dock and blocks new writes.
        try:
            self.native.wait(timeout=1.5)
        except subprocess.TimeoutExpired:
            pass
        if not self.running():
            self.refresh()
            self.exited = False
        return self.snapshot()

    def advanced(self, tool, n):
        self.idle()
        if self.tools and self.tools.poll() is None:
            raise ValueError("高级工具已打开，请从任务栏切回。")
        page = {"launch": 0, "study": 1, "review": 2, "backup": 3}[tool]
        args = [sys.executable, "-B", "-X", "utf8", str(ROOT / "launcher_tk.py"),
                "--page", str(page), "--part", str(n)]
        if self.real.series:
            args.extend(["--series", str(self.real.series), "--map", str(self.real.atlas)])
        self.tools = subprocess.Popen(args, shell=False, cwd=ROOT, stdin=subprocess.DEVNULL,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                      creationflags=HIDE_CONSOLE)
        try:
            self.tools.wait(timeout=.15)
        except subprocess.TimeoutExpired:
            return
        raise ValueError("高级工具未能打开。请完整解压含 Tk 的 Win64 包。")

    def action(self, data):
        op = data.get("op") if isinstance(data, dict) else None
        fields = {"catalog": set(), "state": set(), "refresh": set(), "ping": set(), "bye": set(), "preview": set(),
                  "switch": {"scope"}, "import": set(), "list": {"part"},
                  "start": {"part"}, "start-elevated": {"part"}, "stop": {"run_id"},
                  "prepare": {"part"}, "mark": {"part", "confirm"},
                  "prepare-official-reset": set(), "reset_official": {"confirm"},
                  "display-prefs": set(core.DISPLAY_DEFAULTS),
                  "sound-cue": {"sound_cue"},
                  "prepare-reset": {"part"}, "reset": {"part", "confirm"},
                  "item": {"part", "id", "ticket", "done"},
                  "navigation-mode": {"navigation_mode"}, "marker-filter": {"marker_filter"}, "hide-completed": {"hide_completed"},
                  "markers": {"show_other_parts_markers"}, "official-pins": {"show_official_pins"},
                  "tool": {"tool", "part"}, "settings": {"theme", "auto", "preview"}}
        if not isinstance(op, str) or op not in fields:
            raise ValueError("不支持的操作。")
        args = fields[op] | {"op"}
        if op not in ("catalog", "state", "ping", "bye"):
            args.add("revision")
        if op == "display-prefs":
            # New flags are optional; an old frontend must preserve the saved values.
            args |= set(data) & core.GUIDE_VISIBILITY_DEFAULTS.keys()
        if set(data) != args:
            raise ValueError("请求字段不正确。")
        if "revision" in args and data["revision"] != self.source.revision:
            raise ValueError("分 P 已切换，请刷新页面。")
        if op in ("ping", "bye"):
            return {"running": self.running(), "changed": self.exited, "notice": self.last_event}
        if op == "catalog":
            return {**self.snapshot(), "checking": self.source.series is not None and not self.running()}
        if op in ("state", "refresh"):
            if not self.running():
                self.refresh()
            result = self.snapshot()
            self.last_event = ""
            self.exited = False
            return result
        if op in ("prepare-official-reset", "reset_official"):
            return self.official_reset(op, data)
        if op == "stop":
            return self.stop(data["run_id"])
        if op == "item":
            return self.change_item(data)
        if op == "preview":
            if self.source.demo:
                raise ValueError("预览仅在正式模式下可用。")
            self.start()
        elif op == "start-elevated":
            self.start(self.require_part(data), elevated=True)
        elif op == "markers":
            self.idle()
            show = data["show_other_parts_markers"]
            if type(show) is not bool or (self.tools and self.tools.poll() is None):
                raise ValueError("请先关闭高级工具，再选择是否显示其他分 P 点位。")
            if show != self.show_other_parts_markers:
                result = child([self.executable(), "--r7-save-markers", "on" if show else "off"], timeout=10)
                if result.returncode:
                    raise ValueError("设置未保存。请退出引导并确认配置文件可写。")
                self.show_other_parts_markers = show
        elif op == "display-prefs":
            self.idle()
            if self.tools and self.tools.poll() is None:
                raise ValueError("请先关闭高级工具，再更改悬浮层显示。")
            values = {k: data[k] for k in core.DISPLAY_DEFAULTS}
            requested = {k: data[k] for k in core.GUIDE_VISIBILITY_DEFAULTS if k in data}
            if not all(core.display_choice(k, v) for k, v in (values | requested).items()):
                raise ValueError("不透明度须为 60–100 的整数，缩放须为 85–115 的整数，显示选项须为开关。")
            if self.display != values or any(self.visibility[k] != v for k, v in requested.items()):
                cmd = [self.executable(), "--r15-save-display",
                       "--overlay-opacity", str(values["overlay_opacity"]),
                       "--hud-scale", str(values["hud_scale"]),
                       "--auto-hide-menus", "on" if values["auto_hide_menus"] else "off"]
                for k, flag in (("show_part_chain", "--show-part-chain"), ("allow_capture", "--capture-visible")):
                    if k in requested:
                        cmd.extend([flag, "on" if requested[k] else "off"])
                if child(cmd, timeout=10).returncode:
                    raise ValueError("显示设置未保存。请退出引导，确认配置可写并已更新原生助手。")
                self.display = values
                self.visibility.update(requested)
        elif op == "navigation-mode":
            self.idle()
            value = data["navigation_mode"]
            if not isinstance(value, str) or value not in core.NAVIGATION_MODES or (self.tools and self.tools.poll() is None):
                raise ValueError("请先关闭高级工具，再选择有效导航模式。")
            if value != self.navigation_mode:
                result = child([self.executable(), "--r12-save-navigation", value], timeout=10)
                if result.returncode:
                    raise ValueError("导航设置未保存。请退出引导并确认配置文件可写。")
                self.navigation_mode = value
        elif op == "marker-filter":
            self.idle()
            value = data["marker_filter"]
            if not isinstance(value, str) or value not in core.MARKER_FILTERS or (self.tools and self.tools.poll() is None):
                raise ValueError("请先关闭高级工具，再选择有效筛选。")
            if value != self.marker_filter:
                result = child([self.executable(), "--r9-save-filter", value], timeout=10)
                if result.returncode:
                    raise ValueError("筛选未保存。请退出引导并确认配置文件可写。")
                self.marker_filter = value
        elif op == "hide-completed":
            self.idle()
            hide = data["hide_completed"]
            if type(hide) is not bool or (self.tools and self.tools.poll() is None):
                raise ValueError("请先关闭高级工具，再选择是否隐藏已收集点位。")
            if hide != self.hide_completed:
                result = child([self.executable(), "--r8-save-prefs", "--hide-completed",
                                "on" if hide else "off"], timeout=10)
                if result.returncode:
                    raise ValueError("设置未保存。请退出引导并确认配置文件可写。")
                self.hide_completed = hide
        elif op == "sound-cue":
            self.idle()
            hide = data["sound_cue"]
            if type(hide) is not bool or (self.tools and self.tools.poll() is None):
                raise ValueError("请先关闭高级工具，再选择是否播放拾取提示音。")
            if hide != self.sound_cue:
                result = child([self.executable(), "--r8-save-prefs", "--sound-cue",
                                "on" if hide else "off"], timeout=10)
                if result.returncode:
                    raise ValueError("设置未保存。请退出引导并确认配置文件可写。")
                self.sound_cue = hide
        elif op == "official-pins":
            self.idle()
            show = data["show_official_pins"]
            if type(show) is not bool or (self.tools and self.tools.poll() is None):
                raise ValueError("请先关闭高级工具，再选择是否显示官方参考点。")
            if show != self.show_official_pins:
                result = child([self.executable(), "--r8-save-prefs", "--show-official-pins",
                                "on" if show else "off"], timeout=10)
                if result.returncode:
                    raise ValueError("设置未保存。请退出引导并确认配置文件可写。")
                self.show_official_pins = show
        elif op == "settings":
            if (data["theme"] not in tuple(core.THEMES) or data["auto"] not in tuple(core.AUTO)
                    or type(data["preview"]) is not bool):
                raise ValueError("外观或识别档位无效。")
            if self.running() and data["auto"] != ("off" if self.source.manual_only else self.auto):
                raise ValueError("请先停止引导，再更改自动标记设置。")
            self.theme, self.preview = data["theme"], data["preview"]
            if not self.source.manual_only and self.auto != data["auto"]:
                scope = self.source.auto_scope
                result = self.query("--r4-r16-save-auto", item=("--expect-auto-set", scope,
                                    "--auto-mark-mode", data["auto"]))
                if result != {"auto_scope": scope, "saved_auto_mode": data["auto"]}:
                    raise ValueError("自动标记档位未保存，请刷新后重试。")
                self.source.saved_auto = self.auto = data["auto"]
        elif op == "switch":
            self.idle()
            if data["scope"] not in tuple(SCOPES):
                raise ValueError("无效的系列。")
            self.auto = "off"
            self.source = Source(demo=True) if data["scope"] == "demo" else self.real
            self.source.revision = secrets.token_hex(12)
            self.approval = self.checklist = None
            self.last_event = ""
            self.refresh()
        elif op == "import":
            self.idle()
            res = child([core.python_worker(), "-B", "-X", "utf8", ROOT / "launcher.py", "--pick-series"],
                        timeout=600)
            if res.returncode:
                raise ValueError("未打开选择窗口。请完整解压带 Tk 的便携包。")
            choice = json_read(res.stdout)
            if isinstance(choice, dict):
                raise ValueError(choice["error"])
            if choice:
                source = Source(*choice)
                old = self.source
                self.source = source
                self.refresh()
                if not any(x["available"] for x in source.status.values()):
                    self.source = old
                    raise ValueError("没有可用分 P，请检查清单、同目录路线、地图与程序。")
                self.auto = "off" if source.manual_only else source.saved_auto
                self.real = source
                self.last_event = ""
                self.approval = self.checklist = None
        elif op in ("start", "list", "mark", "prepare", "reset", "prepare-reset"):
            n = self.require_part(data)
            if op == "list":
                return self.open_list(n)
            if op == "start":
                self.start(n)
            else:
                return self.batch(op, n, data)
        elif op == "tool":
            if data["tool"] not in ("launch", "study", "review", "backup"):
                raise ValueError("没有此高级工具。")
            self.approval = self.checklist = None
            self.official_approval = None
            self.advanced(data["tool"], self.require_part(data, ready=False))
        return self.snapshot()


class Handler(BaseHTTPRequestHandler):
    server_version = "LocalPlayer"
    sys_version = ""

    def log_message(self, *args):
        # Never log paths, credentials, local filenames or untrusted request data.
        pass

    def setup(self):
        super().setup()
        self.connection.settimeout(5)

    def send_error(self, code, message=None, explain=None):
        self.reply(code, {"error": "请求被拒绝。"})

    def reply(self, status, data, mime="application/json; charset=utf-8"):
        if not isinstance(data, bytes):
            data = json.dumps(data, ensure_ascii=True, allow_nan=False).encode("ascii")
        self.close_connection = True
        self.send_response(status)
        for k, v in {
            "Content-Type": mime, "Content-Length": str(len(data)), "Connection": "close",
            "Cache-Control": "no-store", "X-Frame-Options": "DENY",
            "X-Content-Type-Options": "nosniff", "Referrer-Policy": "no-referrer", "X-DNS-Prefetch-Control": "off",
            "Permissions-Policy": "microphone=(),camera=(),geolocation=(),display-capture=()",
            "Cross-Origin-Resource-Policy": "same-origin", "Cross-Origin-Opener-Policy": "same-origin",
            "Content-Security-Policy": "default-src 'none'; script-src 'self'; style-src 'self'; "
                "img-src 'self' blob:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; "
                "form-action 'none'; object-src 'none'; worker-src 'none'",
        }.items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def allowed(self, post=False):
        h = self.headers
        origin = h.get_all("Origin", [])
        if (self.client_address[0] != "127.0.0.1" or h.get_all("Host") != [self.server.host]
                or h.get_all("Sec-Fetch-Site", []) not in ([], ["same-origin"], ["none"])
                or (origin and origin != [self.server.origin]) or "Transfer-Encoding" in h
                or "Expect" in h):
            return False
        if not post:
            return True
        auth = h.get_all("X-TG-Session", [])
        return (origin == [self.server.origin] and len(auth) == 1 and auth[0].isascii()
                and hmac.compare_digest(auth[0], self.server.token))

    def do_GET(self):
        if not self.allowed():
            return self.send_error(403)
        if self.path not in ASSETS:
            return self.send_error(404)
        file, mime = ASSETS[self.path]
        self.reply(200, self.server.assets[file], mime)

    def do_POST(self):
        if not self.allowed(post=True):
            return self.send_error(403)
        if self.path not in ("/api", "/api/thumb", "/api/teleport"):
            return self.send_error(404)
        lengths = self.headers.get_all("Content-Length", [])
        if (self.headers.get_all("Content-Type") != ["application/json"] or len(lengths) != 1
                or not re.fullmatch(r"[0-9]{1,4}", lengths[0]) or not 1 <= int(lengths[0]) <= 2048):
            return self.send_error(400)
        try:
            body = self.rfile.read(int(lengths[0]))
            if len(body) != int(lengths[0]):
                raise ValueError()
            data = json_read(body)
            if not isinstance(data, dict):
                raise ValueError()
        except (ValueError, RecursionError):
            return self.send_error(400)
        app = self.server.app
        image = self.path in ("/api/thumb", "/api/teleport")
        if not app.lock.acquire(timeout=.5 if image else .15):
            return self.reply(409, {"error": "正在处理上一次请求，请稍后再试。"})
        try:
            status, result = 200, (app.thumb(data, teleport=True) if self.path == "/api/teleport"
                                   else app.thumb(data) if image else app.action(data))
            if not image:
                self.server.last_seen = time.monotonic()
                self.server.leaving = data["op"] == "bye"
        except (OSError, TypeError, KeyError, RecursionError, subprocess.SubprocessError):
            status, result = 400, {"error": "无法完成操作。请检查本机文件和系统提示，刷新进度后再试。"}
        except ValueError as exc:
            safe = str(exc) if not isinstance(exc, (json.JSONDecodeError, UnicodeError)) else ""
            status, result = 400, {"error": safe[:260] or "没有收到有效的本机结果。"}
        finally:
            app.lock.release()
        # A client can send a second request as soon as the last response byte arrives.
        # Release the state mutex first, so sequential requests cannot spuriously conflict.
        if image and status == 200:
            return self.reply(status, result, "image/webp")
        self.reply(status, result)


class LocalServer(ThreadingHTTPServer):
    allow_reuse_address = False
    daemon_threads = True

    def __init__(self, app):
        check_assets()
        self.assets = {file: (ASSET_DIR / file).read_bytes() for file, _ in ASSETS.values()}
        super().__init__(("127.0.0.1", 0), Handler)
        self.app = app
        self.token = secrets.token_urlsafe(32)
        self.host = "127.0.0.1:" + str(self.server_port)
        self.origin = "http://" + self.host
        # A URL fragment is never submitted with the page request.
        self.url = self.origin + "/#" + self.token
        self.last_seen = None
        self.leaving = False
        self.timeout = .5

    def server_bind(self):
        # No DNS lookup for the machine name; the only address is numeric loopback.
        import socket
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        self.socket.bind(self.server_address)
        self.server_address = self.socket.getsockname()
        self.server_name, self.server_port = self.server_address

    def handle_error(self, *args):
        pass  # A disappearing tab is ordinary, including under pythonw.


def open_edge(url, profile):
    if os.name != "nt":
        return None
    for key in ("ProgramFiles(x86)", "ProgramFiles"):
        folder = os.environ.get(key)
        if not folder:
            continue
        exe = Path(folder) / "Microsoft" / "Edge" / "Application" / "msedge.exe"
        if not exe.is_file() or exe.is_symlink():
            continue
        try:
            return subprocess.Popen([str(exe), "--app=" + url, "--user-data-dir=" + profile,
                "--no-first-run", "--no-default-browser-check", "--disable-extensions",
                "--disable-background-networking", "--disable-sync", "--disable-background-mode",
                "--window-size=1240,880"], shell=False, cwd=ROOT, stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except OSError:
            continue
    return None


def serve(series=None, atlas=None, *, demo=False, open_window=True):
    app = Player(series, atlas, demo=demo)
    with ExitStack() as owned:
        server = owned.enter_context(LocalServer(app))
        if not open_window:
            print(server.url, flush=True)
        elif os.name == "nt":
            profile = owned.enter_context(tempfile.TemporaryDirectory(
                prefix="TG-Player-", ignore_cleanup_errors=True))
            app.edge = open_edge(server.url, profile)
        fallback = open_window
        created = time.monotonic()
        while True:
            if fallback and not server.last_seen and (app.edge is None or app.edge.poll() is not None):
                fallback = False
                if not webbrowser.open(server.url, new=1):
                    raise RuntimeError("没有可用的默认浏览器。")
            server.handle_request()
            if not app.lock.acquire(blocking=False):
                continue
            try:
                active = app.running()
                idle = time.monotonic() - (server.last_seen or created)
                if active and server.leaving and idle > 5 and app.signal and not app.stopping:
                    # Allow a page reload to reconnect before treating pagehide
                    # as exit. An unrelated browser or process is never closed.
                    app.stop(app.run_id)
                if not active and idle > (5 if server.leaving else 300):
                    break
            finally:
                app.lock.release()
    return 0

