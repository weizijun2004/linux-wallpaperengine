from __future__ import annotations

import json
import os
import shlex
import shutil
from pathlib import Path
from typing import Any

from models import AppConfig, GlobalSettings, MonitorAssignment

CONFIG_DIR = Path.home() / ".config" / "linux-wallpaperengine-gui"
CONFIG_FILE = CONFIG_DIR / "config.json"
PIDS_FILE = CONFIG_DIR / "pids.json"

PROJECT_ROOT = Path(__file__).resolve().parent.parent
DEV_BINARY = PROJECT_ROOT / "build" / "output" / "linux-wallpaperengine"
SYSTEM_BINARY = Path("/usr/lib64/linux-wallpaperengine/linux-wallpaperengine")
DEFAULT_BINARY = SYSTEM_BINARY if not DEV_BINARY.is_file() else DEV_BINARY
DEFAULT_WORKSHOP_DIRS = [
    Path.home() / ".steam" / "steam" / "steamapps" / "workshop" / "content" / "431960",
    Path.home() / ".local" / "share" / "Steam" / "steamapps" / "workshop" / "content" / "431960",
]
DEFAULT_ASSETS_DIRS = [
    Path.home() / ".steam" / "steam" / "steamapps" / "common" / "wallpaper_engine" / "assets",
    Path.home() / ".local" / "share" / "Steam" / "steamapps" / "common" / "wallpaper_engine" / "assets",
]


def detect_default_wallpaper_dirs() -> list[str]:
    found: list[str] = []
    seen: set[str] = set()
    for p in DEFAULT_WORKSHOP_DIRS:
        if p.is_dir():
            real = str(p.resolve())
            if real not in seen:
                seen.add(real)
                found.append(str(p))
    if not found:
        found.append(str(DEFAULT_WORKSHOP_DIRS[0]))
    return found


def detect_default_assets_dir() -> str:
    for p in DEFAULT_ASSETS_DIRS:
        if p.is_dir():
            return str(p)
    return str(DEFAULT_ASSETS_DIRS[0])


def detect_default_binary() -> str:
    env_bin = os.environ.get("WALLPAPERENGINE_BIN", "").strip()
    if env_bin and Path(env_bin).is_file() and os.access(env_bin, os.X_OK):
        return env_bin
    for candidate in (DEV_BINARY, SYSTEM_BINARY, Path("/usr/bin/linux-wallpaperengine")):
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate)
    which_bin = shutil.which("linux-wallpaperengine")
    if which_bin:
        return which_bin
    return str(DEFAULT_BINARY)


def get_restore_command() -> str:
    installed_gui = shutil.which("linux-wallpaperengine-gui")
    if installed_gui or str(Path(__file__).resolve()).startswith("/usr/"):
        return "linux-wallpaperengine-gui --restore"
    dev_launcher = PROJECT_ROOT / "run-gui.sh"
    if dev_launcher.is_file():
        return f"{shlex.quote(str(dev_launcher))} --restore"
    return "linux-wallpaperengine-gui --restore"


def load_config() -> AppConfig:
    cfg = AppConfig(
        settings=GlobalSettings(
            wallpaper_dirs=detect_default_wallpaper_dirs(),
            assets_dir=detect_default_assets_dir(),
            binary_path=detect_default_binary(),
        )
    )

    if not CONFIG_FILE.is_file():
        return cfg

    try:
        raw: dict[str, Any] = json.loads(CONFIG_FILE.read_text(encoding="utf-8"))
    except Exception:
        return cfg

    s = raw.get("settings", {})
    if isinstance(s, dict):
        dirs = s.get("wallpaper_dirs")
        if isinstance(dirs, list) and all(isinstance(x, str) for x in dirs):
            cfg.settings.wallpaper_dirs = dirs
        if isinstance(s.get("assets_dir"), str) and s["assets_dir"]:
            cfg.settings.assets_dir = s["assets_dir"]
        if isinstance(s.get("binary_path"), str) and s["binary_path"]:
            saved_bin = Path(s["binary_path"])
            if saved_bin.is_file() and os.access(saved_bin, os.X_OK):
                cfg.settings.binary_path = s["binary_path"]
        if s.get("x11_mode") in ("desktop", "root"):
            cfg.settings.x11_mode = s["x11_mode"]
        for bkey in (
            "mouse_passthrough",
            "disable_mouse",
            "disable_parallax",
            "no_fullscreen_pause",
            "no_automute",
            "disable_particles",
        ):
            if isinstance(s.get(bkey), bool):
                setattr(cfg.settings, bkey, s[bkey])
        if s.get("color_scheme") in ("dark", "light", "system"):
            cfg.settings.color_scheme = s["color_scheme"]

    mons = raw.get("monitors", {})
    if isinstance(mons, dict):
        for mname, mdata in mons.items():
            if not isinstance(mdata, dict):
                continue
            assign = MonitorAssignment(
                wallpaper_path=str(mdata.get("wallpaper_path", "")),
                scaling=mdata.get("scaling", "fill")
                if mdata.get("scaling") in ("fill", "fit", "stretch", "default")
                else "fill",
                silent=bool(mdata.get("silent", False)),
                volume=max(0, min(128, int(mdata.get("volume", 15)))),
                fps=max(10, min(240, int(mdata.get("fps", 30)))),
            )
            ov = mdata.get("property_overrides", {})
            if isinstance(ov, dict):
                cleaned: dict[str, dict[str, str]] = {}
                for wp_path, kvs in ov.items():
                    if isinstance(wp_path, str) and isinstance(kvs, dict):
                        cleaned[wp_path] = {str(k): str(v) for k, v in kvs.items()}
                assign.property_overrides = cleaned
            cfg.monitors[str(mname)] = assign

    return cfg


def save_config(cfg: AppConfig) -> None:
    CONFIG_DIR.mkdir(parents=True, exist_ok=True)
    payload = {
        "settings": {
            "wallpaper_dirs": cfg.settings.wallpaper_dirs,
            "assets_dir": cfg.settings.assets_dir,
            "binary_path": cfg.settings.binary_path,
            "x11_mode": cfg.settings.x11_mode,
            "mouse_passthrough": cfg.settings.mouse_passthrough,
            "disable_mouse": cfg.settings.disable_mouse,
            "disable_parallax": cfg.settings.disable_parallax,
            "no_fullscreen_pause": cfg.settings.no_fullscreen_pause,
            "no_automute": cfg.settings.no_automute,
            "disable_particles": cfg.settings.disable_particles,
            "color_scheme": cfg.settings.color_scheme,
        },
        "monitors": {
            mname: {
                "wallpaper_path": assign.wallpaper_path,
                "scaling": assign.scaling,
                "silent": assign.silent,
                "volume": assign.volume,
                "fps": assign.fps,
                "property_overrides": assign.property_overrides,
            }
            for mname, assign in cfg.monitors.items()
        },
    }
    tmp = CONFIG_FILE.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
    os.replace(tmp, CONFIG_FILE)


def load_pid_state() -> dict[str, dict[str, Any]]:
    if not PIDS_FILE.is_file():
        return {}
    try:
        data = json.loads(PIDS_FILE.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def save_pid_state(state: dict[str, dict[str, Any]]) -> None:
    CONFIG_DIR.mkdir(parents=True, exist_ok=True)
    tmp = PIDS_FILE.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(state, indent=2, ensure_ascii=False), encoding="utf-8")
    os.replace(tmp, PIDS_FILE)
