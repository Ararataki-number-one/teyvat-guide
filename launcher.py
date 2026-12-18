#!/usr/bin/env python3
"""Local player launcher. Always serves bundled assets on a random loopback port."""
from __future__ import annotations

import argparse
from pathlib import Path
import os
import sys

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

# Preserve the public R3 controller import and --ui-smoke entry for advanced tools.
from launcher_tk import App, tk, TITLE
import launcher_tk
from learner import player


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if sys.version_info < (3, 11):
        raise RuntimeError("请使用 Python 3.11 或更新版本。Win64 包已包含 Python。")
    if args in (["--self-test"], ["--ui-smoke"]):
        player.check_assets()
        return launcher_tk.main()
    if args == ["--pick-series"]:
        # Tk owns the main thread of this short-lived helper, not an HTTP worker.
        player.pick_series()
        return 0
    options = argparse.ArgumentParser(description=TITLE)
    options.add_argument("--series", type=Path, help="本地 series.json；演示请用 --demo")
    options.add_argument("--map", type=Path, help="本地配套 .gmap")
    options.add_argument("--demo", action="store_true", help="打开独立合成示例目录")
    options.add_argument("--no-browser", action="store_true", help="仅启动本机页面并在终端输出私有地址")
    params = options.parse_args(args)
    if params.map and not params.series or params.demo and params.series:
        options.error("--map 需指定 --series；合成演示与正式路线不得混用。")
    return player.serve(params.series, params.map, demo=params.demo, open_window=not params.no_browser)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        msg = f"无法打开{TITLE}：{exc}\n请完整解压便携包。可运行 launcher_tk.py 使用高级工具。"
        if os.name == "nt":
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, msg, TITLE, 0x10)
        elif sys.stderr:
            print(msg, file=sys.stderr)
        raise SystemExit(1)
