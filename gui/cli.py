from __future__ import annotations

import argparse
import os
import sys
import time
from pathlib import Path

APP_VERSION = "1.0.0"

# Ensure sibling modules in gui/ are importable regardless of cwd or symlink invocation
_GUI_DIR = str(Path(__file__).resolve().parent)
if _GUI_DIR not in sys.path:
    sys.path.insert(0, _GUI_DIR)


def _cmd_restore(delay: float) -> int:
    from config import load_config, resolve_monitor_keys, save_config
    from engine import EngineManager
    from monitors import detect_monitors, detect_session_type

    if delay > 0:
        time.sleep(delay)

    cfg = load_config()
    connected = detect_monitors()

    if connected:
        key_map, dirty = resolve_monitor_keys(cfg, connected, create_missing=False)
        if dirty:
            try:
                save_config(cfg)
            except Exception:
                pass
        active = {}
        for mon in connected:
            cfg_key = key_map.get(mon.name)
            if not cfg_key:
                continue
            assign = cfg.monitors.get(cfg_key)
            if assign and assign.wallpaper_path and Path(assign.wallpaper_path).is_dir():
                active[mon.name] = assign
    else:
        active = {
            m: a
            for m, a in cfg.monitors.items()
            if a.wallpaper_path and Path(a.wallpaper_path).is_dir()
        }

    engine = EngineManager()
    if not active:
        print("linux-wallpaperengine-gui: 尚無已儲存的桌布組合可還原。", file=sys.stderr)
        return 1

    # Clear any stale processes from monitors no longer in the saved layout
    engine.stop_all()
    ok, msg = engine.apply_all(active, cfg.settings)
    if ok:
        mons = ", ".join(active.keys())
        print(f"linux-wallpaperengine-gui: [{detect_session_type()}] {msg} ({mons})")
        return 0
    print(f"linux-wallpaperengine-gui: 還原失敗: {msg}", file=sys.stderr)
    return 1


def _cmd_stop() -> int:
    from engine import EngineManager

    engine = EngineManager()
    engine.stop_all()
    print("linux-wallpaperengine-gui: 已停止全部桌布。")
    return 0


def _cmd_status() -> int:
    from engine import EngineManager

    engine = EngineManager()
    state = engine.refresh_running_state()
    if not state:
        print("linux-wallpaperengine-gui: 目前沒有執行中的桌布。")
        return 0
    for key, entry in state.items():
        pid = entry.get("pid")
        if key == "__root__":
            mons = entry.get("monitors", {})
            desc = ", ".join(f"{m}={Path(p).name}" for m, p in mons.items())
            print(f"[root] pid={pid} {desc}")
        else:
            wp = entry.get("wallpaper_path", "")
            print(f"[{key}] pid={pid} {wp}")
    return 0


def main(argv: list[str] | None = None) -> int:
    args_list = list(sys.argv[1:] if argv is None else argv)

    parser = argparse.ArgumentParser(
        prog="linux-wallpaperengine-gui",
        description="Linux Wallpaper Engine 前端管理工具（支援類似 nitrogen --restore 的開機自動還原）",
    )
    parser.add_argument(
        "--restore",
        action="store_true",
        help="不開啟視窗，直接背景套用上次儲存的多螢幕桌布組合（支援 Wayland / X11 開機自動執行）",
    )
    parser.add_argument(
        "--delay",
        type=float,
        default=0.0,
        metavar="SEC",
        help="搭配 --restore 使用，延遲指定秒數再套用（等待輸出裝置初始化用）",
    )
    parser.add_argument(
        "--stop",
        action="store_true",
        help="停止所有由本工具啟動的背景桌布",
    )
    parser.add_argument(
        "--status",
        action="store_true",
        help="顯示目前執行中的背景桌布與 PID",
    )
    parser.add_argument(
        "--version",
        action="version",
        version=f"%(prog)s {APP_VERSION}",
    )

    # Parse known args so GTK/GLib flags can pass through when opening the GUI
    ns, remaining = parser.parse_known_args(args_list)

    from monitors import detect_session_type

    os.environ["XDG_SESSION_TYPE"] = detect_session_type()
    os.environ.setdefault("__GL_THREADED_OPTIMIZATIONS", "0")

    if ns.restore:
        return _cmd_restore(ns.delay)
    if ns.stop:
        return _cmd_stop()
    if ns.status:
        return _cmd_status()

    # Launch GTK4 GUI
    import main as gui_main

    return gui_main.main([sys.argv[0], *remaining])


if __name__ == "__main__":
    raise SystemExit(main())
