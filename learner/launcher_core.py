"""TeyvatGuide · 至冬 7.0 advanced tools backend. Python 3.11 stdlib only, including the catalog.

All paths refer to local files. Software is resolved from the trusted package
or PATH, never from a video/route directory. No shell, network or native DLL
is used to load a title list, make a backup command or open a review page.
"""
from __future__ import annotations

from base64 import b64encode
from dataclasses import dataclass
import importlib.util
import json
import math
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
from typing import Callable

from .groute_learner.groute_io import MAX_PACKAGE, atomic_output, read_archive, sha256
from .groute_learner.series import match_videos
from .groute_learner.series_catalog import (BVID, load_catalog, read_doc, reconcile,
                                           validate_manifest)

ROOT = Path(__file__).resolve().parents[1]
TEMPLATE = ROOT / "learner" / "groute_learner" / "reviewer.html"
THEMES = {"itto": "荒泷一斗", "minimal": "极简"}
AUTO = {"off": "关闭 · 手动 F9（推荐）", "core": "核心自动识别（宝箱 / 冰神瞳 / 调查）", "all": "全部自动识别（试验）"}
KINDS = {"chest": "宝箱", "oculus": "神瞳", "wingdrop": "影生翼滴", "button": "纽扣",
         "blueprint": "蓝图", "mora": "摩拉", "spincrystal": "玉帛", "investigate": "调查", "other": "其他"}
ROLES = {"summary": "汇总", "main": "主线", "correction": "查漏"}
STATUS = {"metadata_only": "仅标题", "not_selected": "未选", "missing": "缺视频",
          "ambiguous": "重名", "failed": "失败", "learned": "已学习"}
RECT_NAMES = {"minimap": "小地图", "counter": "计数器", "prompt": "交互提示", "loot": "奖励列表"}
MAX_LINKED = 32 << 20
_WINDOWS = os.name == "nt"


def local(value, label, extensions=(), *, new=False, folder=False):
    """Reject URLs, UNC/remote paths and direct symlink destinations before I/O."""
    raw = str(value or "").strip()
    if not raw:
        raise ValueError("请选择" + label + "。")
    if "://" in raw or raw.startswith(("//", "\\\\")) or any(ord(c)<32 for c in raw):
        raise ValueError(label + "必须是本地文件或文件夹，不支持网址或网络共享。")
    p = Path(raw).expanduser()
    if _WINDOWS and ":" in str(p)[len(p.drive):]:
        raise ValueError(label + "路径无效。")
    if p.is_symlink():
        raise ValueError(label + "不能是符号链接。")
    if extensions and p.suffix.lower() not in extensions:
        raise ValueError(label + "只支持 " + " / ".join(extensions) + "。")
    if new:
        if p.exists():
            raise ValueError(f"{label}已存在。请另选新文件名，避免覆盖：{p.name}")
        if not p.parent.is_dir():
            raise ValueError("请选择已存在的输出文件夹。")
    elif not (p.is_dir() if folder else p.is_file()):
        raise ValueError(f"找不到{label}：{p}")
    full = p.resolve()
    if str(full).startswith(("//", "\\\\")):
        raise ValueError(label + "必须位于本机。")
    return full


def duration(seconds):
    h, rem = divmod(int(seconds), 3600)
    m, s = divmod(rem, 60)
    return f"{h}:{m:02}:{s:02}" if h else f"{m:02}:{s:02}"


def selected_summary(doc, selected):
    rows = [p for p in doc["parts"] if p["part"] in selected]
    ids = {k: set() for k in KINDS}
    for row in rows:
        for k, seq in row["expected"]["ids"].items():
            ids[k].update(seq)
    return (f"已选 {len(rows)} P   ·   视频时长 {duration(sum(p.get('duration',0) for p in rows))}   ·   "
            + ("   ".join(f"{KINDS[k]} {len(v)}" for k, v in ids.items() if v) or "无分配编号"))


def title_info(row):
    expected = row["expected"]
    out = [f"{KINDS[k]} {n}" for k, n in expected["counts"].items()]
    if "achievement_count" in expected:
        out.append("累计成就 " + str(expected["achievement_count"]))
    if "duplicate_counts" in expected:
        out.append(f"重列宝箱 {expected['duplicate_counts']['chest']} · 不加总")
    if expected.get("realms"):
        out.append("影域 " + "、".join(map(str,expected["realms"])))
    if "level_summary" in expected:
        out.extend(f"{KINDS[k]} {v['level']} 级余 {v['surplus']}" for k, v in expected["level_summary"].items())
    out.extend(f"{k} {n}" for k, n in expected.get("extra_counts",{}).items())
    return "  ".join(out) or "标题未列数"


def account_line(row):
    """Summarize fresh learner output. OCR guesses never count as human confirmation."""
    head = f"P{row['part']:02d} · {STATUS.get(row.get('status'),'未知')}"
    if not row.get("route") or not row.get("actual"):
        return head + " · 没有可核对的实际点位"
    obs = row["actual"]
    exp = row["expected"]
    checks = row["reconciliation"]
    cells = []
    for k, name in KINDS.items():
        if k not in exp["counts"] and k not in obs["counts"]:
            continue
        cells.append(f"{name} {exp['counts'].get(k,'—')}/{obs['counts'].get(k,0)}/{len(obs['confirmed_ids'].get(k,[]))}")
    for label, code in (("缺号","missing"), ("标题外","unexpected"), ("重号","duplicates")):
        for k, ids in checks[code].items():
            if ids:
                text = ",".join(map(str,ids[:12])) + ("…" if len(ids) > 12 else "")
                cells.append(f"{label} {KINDS[k]} {text}")
    cells.append(f"待查 {len(checks['unresolved'])}")
    return head + " · " + "；".join(cells)


def result_lines(path, selected):
    doc = validate_manifest(read_doc(path))
    lines = ["核销顺序：标题编号数 / 视频候选数 / 人工核对数。不是游戏进度。"]
    good = 0
    for row in doc["parts"]:
        if row["part"] not in selected:
            continue
        if row["route"]:
            p = local(path.parent/row["route"], "分 P 路线", (".groute",))
            route, _ = read_archive(p, decode_images=False)
            check_binding(doc, row, route)
            # Recalculate from files, not just counters in the manifest.
            row["actual"], row["reconciliation"] = reconcile(route["points"], row["expected"])
            good += 1
        lines.append(account_line(row))
    lines.append(f"本次生成 {good}/{len(selected)} 条分 P 路线。"
                 + ("可在校对台逐点检查。" if good else "没有可导航的新路线，请检查录像、地图和校准。"))
    return good, lines


def check_binding(doc, row, route):
    if route.get("series") != {"bvid": doc["bvid"], "part": row["part"]}:
        raise ValueError(f"P{row['part']} 路线不属于本系列或分 P 编号不一致。")
    for k in ("map", "map_sha256"):
        if k in doc and route.get(k) != doc[k]:
            raise ValueError(f"P{row['part']} 地图或摘要与清单不符。")


def demo_series(base=ROOT):
    for sub in ("demo", "examples/synthetic_three_p"):
        f = base/sub/"series.json"
        if f.is_file():
            return f
    raise ValueError("缺少合成演示。请完整解压便携包，不要只复制可执行文件。")


NAVIGATION_MODES = ("up_graph", "video", "terrain_guess")

def canonical_nav(value):
    if value == "gps":
        return "terrain_guess"
    return value if value in NAVIGATION_MODES else "up_graph"
MARKER_FILTERS = ("all", "current_part", "chest", "oculus", "wingdrop", "mora")


DISPLAY_DEFAULTS = {"overlay_opacity": 95, "hud_scale": 100, "auto_hide_menus": True}


GUIDE_VISIBILITY_DEFAULTS = {"allow_capture": False, "show_part_chain": True}


def display_choice(key, value):
    """Return whether this value round-trips exactly through the native setter."""
    if key == "auto_hide_menus" or key in GUIDE_VISIBILITY_DEFAULTS:
        return type(value) is bool
    bounds = {"overlay_opacity": (60, 100), "hud_scale": (85, 115)}.get(key)
    return bounds is not None and type(value) is int and bounds[0] <= value <= bounds[1]


def default_config(base=ROOT):
    """Native owns config writes. Only return a safe subset for the GUI."""
    paths = [base/"config.json"]
    if os.environ.get("LOCALAPPDATA"):
        paths.append(Path(os.environ["LOCALAPPDATA"])/"TeyvatGuide"/"config.json")
    for path in paths:
        if not path.is_file() or path.is_symlink():
            continue
        try:
            d = read_doc(path)
            if d.get("format_version") != 1:
                continue
            out = {}
            for key, allowed in (("theme", THEMES), ("auto_mark_mode", AUTO), ("marker_filter", MARKER_FILTERS),):
                if d.get(key) in allowed:
                    out[key] = d[key]
            for key in (*DISPLAY_DEFAULTS, *GUIDE_VISIBILITY_DEFAULTS):
                if display_choice(key, d.get(key)):
                    out[key] = d[key]
            if "nav_mode" in d:
                out["nav_mode"] = canonical_nav(d["nav_mode"])
            for key in ("show_other_parts_markers", "show_official_pins", "hide_completed", "sound_cue"):
                if type(d.get(key)) is bool:
                    out[key] = d[key]
            for key in ("route","map"):
                v = d.get(key)
                if isinstance(v,str) and v and not v.startswith(("//", "\\\\")) and "://" not in v:
                    out[key] = str(path.parent/v)
            return out
        except (OSError, ValueError, TypeError, RecursionError):
            continue
    return {}


def locate(base, key):
    names = {"native": ("TeyvatGuide.exe",), "builder": ("gmap_build.exe", "gmap-build.exe", "gmap-build"),
             "core": ("gtrack_core.dll", "libgtrack_core.dll", "libgtrack_core.so"),
             "ffmpeg": ("ffmpeg.exe", "ffmpeg"), "ffprobe": ("ffprobe.exe", "ffprobe"),
             "yt-dlp": ("yt-dlp.exe", "yt-dlp")}
    dirs = (base, base/"bin", base/"build-win"/"bin", base/"build-win"/"bin"/"Release")
    external = key in ("ffmpeg","ffprobe","yt-dlp")
    if external:
        dirs = (base/"tools", base/"tools"/"bin", base/"ffmpeg"/"bin", base)
    for d in dirs:
        for name in names[key]:
            p = d/name
            if _WINDOWS and p.suffix.lower() not in (".exe", ".dll"):
                continue
            if p.is_file() and not p.is_symlink():
                return p.resolve()
    if external:
        name = key + (".exe" if _WINDOWS else "")
        path = shutil.which(name)
        if path and (not _WINDOWS or Path(path).suffix.lower() == ".exe"):
            return Path(path).resolve()
    return None


def need(base, key):
    path = locate(base, key)
    if path:
        return path
    if key in ("ffmpeg","ffprobe"):
        raise ValueError("缺少 " + key + "。把可信来源的 ffmpeg.exe 和 ffprobe.exe 一起放进 tools 文件夹或 PATH 后重试。")
    if key == "yt-dlp":
        raise ValueError("公开下载需要 yt-dlp.exe。请放入 tools 或 PATH，或取消联网并选择本地分 P 视频。")
    name = {"native":"TeyvatGuide.exe","core":"gtrack_core.dll","builder":"gmap_build.exe"}[key]
    raise ValueError(f"缺少 {name}。请完整解压 Win64 便携包；若拿到的是源码，请先构建。")


def python_worker():
    # pythonw does not always supply stdout even when a child inherits a pipe.
    exe = Path(sys.executable)
    if exe.name.lower() == "pythonw.exe":
        exe = exe.with_name("python.exe")
    if not exe.is_file():
        raise ValueError("找不到工作进程 python.exe。请完整解压便携包，或用 Python 3.11 启动。")
    return str(exe)


def learner_deps(base):
    absent = [name for name, module in (("NumPy","numpy"),("Pillow","PIL"))
              if not importlib.util.find_spec(module)]
    if absent:
        raise ValueError("离线学习器缺少 " + "、".join(absent) +
                         "。启动器、演示和校对台不需要安装这些库。请参阅《快速上手指南》中的学习环境。")
    return ["--ffmpeg", str(need(base,"ffmpeg")), "--ffprobe", str(need(base,"ffprobe"))]


def paths_for_child(base=ROOT):
    child = os.environ.copy()
    child["PYTHONUTF8"] = "1"
    child["PYTHONIOENCODING"] = "utf-8"
    folders = [base/"tools", base/"tools"/"bin", base/"ffmpeg"/"bin", base]
    child["PATH"] = os.pathsep.join([str(p) for p in folders if p.is_dir()] + [child.get("PATH","")])
    return child


def number(raw, label, low, high):
    try:
        f = float(raw)
    except (ValueError, TypeError):
        f = math.nan
    if not math.isfinite(f) or not low <= f <= high:
        raise ValueError(f"{label}需在 {low} 到 {high} 之间。")
    return format(f, ".12g")


def rect_args(roi):
    out = []
    for key, label in RECT_NAMES.items():
        spec = roi.get(key,"").strip().lower().replace("，",",")
        if not spec:
            continue
        if spec != "off" or key == "minimap":
            try:
                x,y,w,h = map(int,spec.split(","))
                if min(x,y)<0 or min(w,h)<4 or max(x+w,y+h)>65535:
                    raise ValueError()
            except ValueError:
                raise ValueError(f"{label}请填 x,y,宽,高，单位是视频像素。") from None
            if key == "minimap" and (w!=h or w<32):
                raise ValueError("小地图应为不小于 32×32 的正方形。")
            spec = f"{x},{y},{w},{h}"
        out += ["--"+key, spec]
    return out


def map_info(path):
    with path.open("rb") as f:
        raw = f.read(64)
    if len(raw)!=64 or raw[:8]!=b"GMAP1\r\n\x00":
        raise ValueError("这不是 GMAP v1 地图。请选择已编译的 .gmap，不可直接改图片后缀。")
    v,w,h,z,levels,tile,ppm,total = struct.unpack_from("<6IdQ", raw,8)
    if (v!=1 or levels!=4 or tile!=128 or not 32<=w<=65535 or not 32<=h<=65535 or
            not 1<=z<=64 or w*h>268435456 or not .001<=ppm<=1e5 or total!=path.stat().st_size):
        raise ValueError("地图头或文件长度异常。请重新编译地图。")
    return w,h,z,ppm


def map_command(sources, ppm, destination, base=ROOT):
    if not 1 <= len(sources) <= 64:
        raise ValueError("请选择 1 到 64 张同尺寸、同原点的 PNG 或 JPG 地图；第一张为地表。")
    images = [local(p,"地图图片",(".png",".jpg",".jpeg")) for p in sources]
    if len(set(images)) != len(images):
        raise ValueError("同一图层图片只能添加一次。")
    dest = local(destination, "新地图", (".gmap",), new=True)
    if dest.suffix != ".gmap":
        raise ValueError("请用小写 .gmap 扩展名。")
    return [str(need(base,"builder")), "--output", str(dest), "--pixels-per-meter",
            number(ppm, "地图每米像素数", .001, 1e5), *map(str,images)]


def native_command(route=None, atlas=None, *, theme="itto", auto="off", calibrate=False,
                   demo=False, picker=False, base=ROOT):
    if theme not in THEMES or (auto is not None and auto not in AUTO):
        raise ValueError("主题或自动标记档位无效。")
    cmd = [str(need(base,"native"))]
    if demo:
        return cmd + ["--demo"]
    if picker:
        cmd += ["--open"]
    else:
        path = local(route,"路线或系列清单",(".groute",".json"))
        is_series = path.suffix.lower()==".json"
        if is_series:
            data = validate_manifest(read_doc(path))
            routes = [p for p in data["parts"] if p["route"]]
            if not routes:
                raise ValueError("这只是标题目录，尚没有真实路线。请先学习录像或选择演示。")
            for row in routes:
                local(path.parent/row["route"],"分 P 路线",(".groute",))
            if not data.get("map"):
                data, _ = read_archive(path.parent/routes[0]["route"], decode_images=False)
        else:
            data, _ = read_archive(path,decode_images=False)
        if not atlas and data.get("map"):
            atlas = path.parent/data["map"]
        gmap = local(atlas, "配套地图", (".gmap",))
        map_info(gmap)
        if data.get("map") and data["map"] != gmap.name:
            raise ValueError("路线需要同名地图：" + data["map"])
        if data.get("map_sha256") and sha256(gmap)!=data["map_sha256"]:
            raise ValueError("地图摘要不符。请找回学习时用的原版 .gmap，不能以改名代替配准。")
        cmd += ["--series" if is_series else "--route", str(path), "--map", str(gmap)]
    cmd += ["--theme", theme]
    if auto is not None:
        cmd += ["--auto-mark-mode", auto]
    return cmd + (["--calibrate"] if calibrate else [])


def progress_command(mode, filename, route, atlas, *, base=ROOT):
    if mode not in ("import", "export"):
        raise ValueError("无效的进度操作。")
    p = local(filename, "进度备份", (".json",), new=(mode=="export"))
    if p.name.lower() in ("config.json","series.json","official_collectibles.json"):
        raise ValueError("请为进度备份使用独立文件名，不能指向配置或路线清单。")
    if mode=="import" and (not p.stat().st_size or p.stat().st_size>32<<20):
        raise ValueError("备份为空或超过 32 MiB，请选择导出的进度 JSON。")
    # Never rely on a previous route in config: pin both the selected target
    # and its validated map. Native alone reads & writes the progress vault.
    cmd = native_command(route,atlas,base=base)
    return cmd[:cmd.index("--theme")] + ["--"+mode+"-progress",str(p)]


def progress_result(mode, lines, filename):
    try:
        obj = json.loads(lines[-1])
        def field(key):
            v = obj[key]
            if type(v) is not int or v < 0:
                raise ValueError("invalid progress count")
            return v
        if mode=="export":
            n = field("exported_parts")
            path = Path(filename)
            if not n or not path.is_file() or not 0 < path.stat().st_size <= 32 << 20:
                raise ValueError("missing progress file")
            return f"已备份 {n} 个分 P：{filename}"
        if mode!="import" or field("applied")!=sum(field(k) for k in ("exact","sequence","nearby")):
            raise ValueError("invalid merge count")
        return (f"已合并 {field('applied')} 项：相同 ID {field('exact')}，确认编号 {field('sequence')}，"
                f"近邻 {field('nearby')}。已有 {field('existing')}；冲突保留原状 {field('conflicts')}；"
                f"未匹配 {field('unmatched')}。")
    except (IndexError,KeyError,TypeError,ValueError,OSError) as e:
        raise ValueError("未能核实操作结果。请先查看备份或 F8 进度，不要重复导入。") from e


@dataclass(frozen=True)
class Study:
    selected: tuple[int,...]
    atlas: str
    clips: str
    output: str
    registered: bool
    public: bool = False
    scale: str = "1"
    rotation: str = "0"
    layer: str = "-1"
    fps: str = "4"
    public_parts: tuple[int,...] = ()
    pins: str = ""


def match_parts(doc, clips, selected):
    if not selected or any(type(n) is not int for n in selected) or not set(selected) <= {p["part"] for p in doc["parts"]}:
        raise ValueError("请至少勾选一个有效分 P。")
    matches = match_videos(local(clips,"录像文件夹",folder=True),doc) if clips else {}
    ambiguous = [n for n in selected if len(matches.get(n,[]))>1]
    missing = [n for n in selected if not matches.get(n)]
    return matches, missing, ambiguous


def study_command(data: Study, roi, base=ROOT, *, catalog=None):
    doc = load_catalog(catalog) if catalog else load_catalog()
    matches, missing, ambiguous = match_parts(doc, data.clips, data.selected)
    if not data.registered:
        raise ValueError("请先确认地图覆盖所选录像，图层、比例与小地图已经校准。")
    if not data.public and len(missing)+len(ambiguous)==len(set(data.selected)):
        raise ValueError("没有唯一匹配的本地视频。请检查文件夹，按 P02.mp4、P03.mkv 命名，避免同一 P 重名。")
    if data.public and not missing and len(ambiguous)==len(set(data.selected)):
        raise ValueError("同一 P 对应多个本地文件。请先移走重复文件。")
    if data.public and doc["bvid"]!=BVID:
        raise ValueError("公开下载仅适用于内置目录。")
    gmap = local(data.atlas,"录像对应的地图",(".gmap",))
    if gmap.suffix != ".gmap":
        raise ValueError("地图文件名需使用小写 .gmap 后缀。")
    _,_,layers,_ = map_info(gmap)
    if doc["bvid"] == BVID:
        # A renamed copy of the synthetic demo cannot ground real video.
        demos = {"af640220000cfe6312d4681758da377024df36c03ab6ad03614fb15199054ac3"}
        for demo in (base/"demo"/"series.json",base/"examples/synthetic_three_p"/"series.json"):
            if demo.is_file():
                demos.add(read_doc(demo).get("map_sha256"))
        if sha256(gmap) in demos:
            raise ValueError("演示地图仅供合成示例使用，不能定位影月月实录。请选择已配准的真实地图。")
    try:
        fps, layer = int(data.fps), int(data.layer)
        if not 1<=fps<=30 or not -1<=layer<layers:
            raise ValueError()
    except ValueError:
        raise ValueError(f"帧率需为 1–30；该地图指定层号可填 -1（全部）到 {layers-1}。") from None
    angle = data.rotation.strip().lower()
    if angle!="auto":
        angle = number(angle,"旋转角度",-360,360)
    output = local(data.output,"新学习目录",new=True)
    cmd = [python_worker(), "-B", "-u","-X","utf8", "-m","learner","learn-series",doc["bvid"],
           "--parts", ",".join(str(n) for n in sorted(set(data.selected))),
           "--map",str(gmap),"--core",str(need(base,"core")), "-o",str(output),
           "--scale",number(data.scale,"地图像素 / 小地图像素",.125,4.63),
           "--rotation",angle,"--layer",str(layer),"--fps",str(fps),
           "--event-thumbnails", *rect_args(roi), *learner_deps(base)]
    if catalog:
        cmd += ["--catalog", str(catalog)]
    if data.pins:
        cmd += ["--pins", str(local(data.pins, "已配准点位表", (".json",)))]
    if data.clips:
        cmd += ["--videos",str(local(data.clips,"录像文件夹",folder=True))]
    if data.public and missing:
        if not set(missing) <= set(data.public_parts):
            raise ValueError("录像文件夹已变化。请重新检查并确认本次允许公开下载的分 P。")
        if not locate(base,"yt-dlp") and not importlib.util.find_spec("yt_dlp"):
            need(base,"yt-dlp")
        cmd += ["--allow-public-download", "--public-parts", ",".join(map(str,sorted(set(missing))))]
    elif not data.clips:
        raise ValueError("请选择录像文件夹，或明确同意本次公开下载。")
    return cmd


def preview_command(clip, timestamp, roi, output, base=ROOT):
    source = local(clip,"本地视频",(".mkv",".mp4",".webm",".flv",".mov",".m4v",".ts",".avi"))
    dest = local(output,"校准预览",(".png",),new=True)
    return [python_worker(),"-B","-u","-X","utf8","-m","learner","calibrate",str(source),
            "--at",number(timestamp,"预览时间（秒）",0,7200),"-o",str(dest),*rect_args(roi),*learner_deps(base)]


def review_page(active, dest, *, embed_limit=MAX_LINKED):
    """Embed exactly the chosen route, or verified siblings explicitly named by its manifest.

    Never fetch paths in the browser. Very large/missing siblings remain explicit
    local file-picker inputs; downloaded fixes are not silently re-imported.
    """
    page = TEMPLATE.read_text(encoding="utf-8")
    encoded = {"SERIES":"","ROUTE":"","LINKED":""}
    linked, rest = [], []
    if active:
        path = local(active,"校对文件",(".groute",".json"))
        if path.suffix.lower()==".json":
            doc = validate_manifest(read_doc(path))
            encoded["SERIES"] = b64encode(json.dumps(doc,ensure_ascii=False,allow_nan=False).encode()).decode()
            budget = embed_limit
            for row in doc["parts"]:
                if not row["route"]:
                    continue
                src = path.parent/row["route"]
                if src.is_symlink():
                    raise ValueError("拒绝通过符号链接内嵌路线。")
                if not src.is_file() or src.stat().st_size>budget:
                    rest.append(src.name)
                    continue
                route, _ = read_archive(src,decode_images=False)
                check_binding(doc,row,route)
                payload = src.read_bytes()
                if len(payload)>budget:
                    raise ValueError("嵌入过程中路线发生变化，请重试。")
                linked.append([src.name,b64encode(payload).decode()])
                budget -= len(payload)
            if linked:
                encoded["LINKED"] = b64encode(json.dumps(linked,separators=(",",":")).encode()).decode()
        else:
            read_archive(path,decode_images=False)
            if path.stat().st_size>MAX_PACKAGE:
                raise ValueError("路线不能超过 128 MiB。")
            encoded["ROUTE"] = b64encode(path.read_bytes()).decode()
    for tag,value in encoded.items():
        marker = "<!--"+tag+"_BYTES-->"
        if page.count(marker)!=1:
            raise ValueError("校对台模板缺失或版本不兼容，请重新完整解压。")
        page = page.replace(marker,value)
    if dest.suffix.lower()!=".html":
        raise ValueError("校对台输出必须是 .html。")
    with atomic_output(dest) as temp:
        temp.write_text(page,encoding="utf-8",newline="\n")
    return [n for n,_ in linked], rest


def _own_worker_job(proc):
    """Bind only the worker we just launched (and its descendants) to a private job.

    On Windows a killed Python decoder can otherwise leave its own FFmpeg or
    yt-dlp process alive. A restricted host may disallow nested jobs. In that
    case cancellation is limited to the immediate child; never enumerate PIDs.
    """
    if not _WINDOWS:
        return None
    import ctypes as ct
    from ctypes import wintypes as wt
    kernel=ct.WinDLL("kernel32",use_last_error=True)
    for fn,ret,args in [
        ("CreateJobObjectW",wt.HANDLE,(wt.LPVOID,wt.LPCWSTR)),
        ("AssignProcessToJobObject",wt.BOOL,(wt.HANDLE,wt.HANDLE)),
        ("TerminateJobObject",wt.BOOL,(wt.HANDLE,wt.UINT)),
        ("CloseHandle",wt.BOOL,(wt.HANDLE,))]:
        f=getattr(kernel,fn)
        f.restype=ret
        f.argtypes=args
    handle=kernel.CreateJobObjectW(None,None)
    if handle:
        if kernel.AssignProcessToJobObject(handle,int(proc._handle)):
            return kernel,handle
        kernel.CloseHandle(handle)
    return None


def run_lines(argv, on_line: Callable[[str],None], *, base=ROOT, cancelled=None):
    """A worker-thread routine. No Tk accesses outside the UI thread."""
    if not isinstance(argv,(tuple,list)) or not argv or not all(isinstance(s,str) and "\0" not in s for s in argv):
        raise ValueError("程序参数无效。")
    if not Path(argv[0]).is_absolute() or (_WINDOWS and Path(argv[0]).suffix.lower()!=".exe"):
        raise ValueError("只允许直接启动已定位的可执行程序。")
    if cancelled and cancelled.is_set():
        return 130
    with subprocess.Popen(argv, cwd=base, env=paths_for_child(base), shell=False,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                          text=True, encoding="utf-8", errors="replace", bufsize=1,
                          creationflags=getattr(subprocess,"CREATE_NO_WINDOW",0),
                          start_new_session=not _WINDOWS) as proc:
        # Cancellation is requested only for a user-initiated study/preview.
        # Terminate this worker group, never a global task-name match.
        if cancelled is not None:
            import threading
            job=_own_worker_job(proc)
            done = threading.Event()
            def stop():
                while not done.wait(.15):
                    if not cancelled.is_set():
                        continue
                    if proc.poll() is None:
                        try:
                            if _WINDOWS:
                                if not job or not job[0].TerminateJobObject(job[1],130):
                                    proc.terminate()
                            else:
                                os.killpg(proc.pid,signal.SIGTERM)
                        except OSError:
                            pass
                    break
            watcher=threading.Thread(target=stop,daemon=True)
            watcher.start()
        try:
            for line in proc.stdout:
                on_line(line.rstrip()[:4096])
            result = proc.wait()
        finally:
            if cancelled is not None:
                done.set()
                watcher.join()
                if job:
                    job[0].CloseHandle(job[1])
        return 130 if cancelled and cancelled.is_set() else result


def drag_box(origin, end, ratio, size, name):
    """Map a drag on the subsampled Tk preview to the original video coordinates."""
    if name not in RECT_NAMES or type(ratio) is not int or ratio<1:
        raise ValueError("无效的预览比例或区域。")
    limits=size
    a,b=([max(0,min(cap,round(v*ratio))) for cap,v in zip(limits,point,strict=True)]
         for point in (origin,end))
    x,y=min(a[0],b[0]),min(a[1],b[1])
    w,h=abs(a[0]-b[0]),abs(a[1]-b[1])
    if name=="minimap":
        w=h=min(w,h)
        x=a[0] if b[0]>=a[0] else a[0]-w
        y=a[1] if b[1]>=a[1] else a[1]-h
    rect_args({name:f"{x},{y},{w},{h}"})
    return x,y,w,h
