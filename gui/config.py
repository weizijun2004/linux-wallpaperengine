from __future__ import annotations

from contextlib import contextmanager
import fcntl
import json
import os
import shlex
import shutil
import threading
from pathlib import Path
from typing import Any, Iterator

from models import AppConfig, GlobalSettings, MonitorAssignment, MonitorInfo

CONFIG_DIR = Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config")) / "linux-wallpaperengine-gui"
CONFIG_FILE = CONFIG_DIR / "config.json"
PIDS_FILE = CONFIG_DIR / "pids.json"
_CONFIG_LOCK_FILE = CONFIG_DIR / ".config.lock"
_PIDS_LOCK_FILE = CONFIG_DIR / ".pids.lock"


@contextmanager
def _file_lock(lock_path: Path) -> Iterator[None]:
    CONFIG_DIR.mkdir(parents=True, exist_ok=True)
    fd = os.open(lock_path, os.O_CREAT | os.O_RDWR, 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        try:
            fcntl.flock(fd, fcntl.LOCK_UN)
        finally:
            os.close(fd)


@contextmanager
def pid_state_lock() -> Iterator[None]:
    """Inter-process exclusive lock around read-modify-write sequences on pids.json."""
    with _file_lock(_PIDS_LOCK_FILE):
        yield


def _atomic_write_json_unlocked(target: Path, payload: Any) -> None:
    CONFIG_DIR.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(f".{target.name}.tmp.{os.getpid()}.{threading.get_ident()}")
    try:
        tmp.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
        os.replace(tmp, target)
    except Exception:
        try:
            tmp.unlink(missing_ok=True)
        except OSError:
            pass
        raise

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


def get_autostart_snippet() -> tuple[str, str]:
    """Return (compositor_label, autostart_line) matching the active desktop session."""
    restore_cmd = get_restore_command()
    parts = shlex.split(restore_cmd)
    if os.environ.get("NIRI_SOCKET"):
        kdl_args = " ".join(f'"{p}"' for p in parts)
        return ("Niri", f"spawn-at-startup {kdl_args}")
    if os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
        return ("Hyprland", f"exec-once = {restore_cmd}")
    if os.environ.get("SWAYSOCK"):
        return ("Sway", f"exec {restore_cmd}")
    st = os.environ.get("XDG_SESSION_TYPE", "").strip().lower()
    if st == "wayland" or os.environ.get("WAYLAND_DISPLAY"):
        return ("Wayland", restore_cmd)
    return ("i3 / X11", f"exec --no-startup-id {restore_cmd}")


def _connector_family(name: str) -> str:
    up = name.strip().upper()
    if up.startswith("HDMI"):
        return "HDMI"
    if up.startswith("EDP"):
        return "EDP"
    if up.startswith("DISPLAYPORT") or up.startswith("DP"):
        return "DP"
    if up.startswith("DVI"):
        return "DVI"
    if up.startswith("VGA"):
        return "VGA"
    if up.startswith("LVDS"):
        return "LVDS"
    return up.split("-", 1)[0]


def _norm_id(value: str) -> str:
    s = (value or "").strip()
    return "" if s.lower() == "unknown" else s


def _sync_monitor_metadata(assign: MonitorAssignment, mon: MonitorInfo, config_key: str) -> bool:
    """Persist discovered EDID/hardware metadata & cross-session connector alias onto assignment.
    Returns True if anything changed.
    """
    changed = False
    make = _norm_id(mon.make)
    model = _norm_id(mon.model)
    serial = _norm_id(mon.serial)

    # Prefer fuller manufacturer string (e.g. "Xiaomi Corporation") over 3-letter PNP code ("XMI")
    if make and (not assign.monitor_make or (len(assign.monitor_make) <= 3 < len(make))):
        assign.monitor_make = make
        changed = True
    if model and assign.monitor_model != model:
        assign.monitor_model = model
        changed = True
    if serial and assign.monitor_serial != serial:
        assign.monitor_serial = serial
        changed = True
    if mon.name and mon.name != config_key and mon.name not in assign.monitor_aliases:
        assign.monitor_aliases.append(mon.name)
        changed = True
    return changed


def _has_edid_conflict(mon: MonitorInfo, assign: MonitorAssignment) -> bool:
    """Return True if live monitor and saved assignment carry conflicting hardware identities."""
    mon_serial = _norm_id(mon.serial).lower()
    assign_serial = _norm_id(assign.monitor_serial).lower()
    if mon_serial and assign_serial and mon_serial != assign_serial:
        return True
    mon_model = _norm_id(mon.model).lower()
    assign_model = _norm_id(assign.monitor_model).lower()
    if mon_model and assign_model and mon_model != assign_model:
        return True
    return False


def resolve_monitor_keys(
    cfg: AppConfig,
    monitors: list[MonitorInfo],
    *,
    create_missing: bool = False,
) -> tuple[dict[str, str], bool]:
    """Map each currently connected monitor's live connector name to its config key in cfg.monitors.

    Resolution order (hardware identity first so swapping cables never overwrites EDIDs):
    1. EDID serial (+ model) match
    2. Exact connector name match (only when EDID does not conflict)
    3. Saved cross-session connector alias (e.g. HDMI-A-2 <-> HDMI-1, only when EDID does not conflict)
    4. Unique EDID model match (when serial is absent/unmatched, guarded against serial conflict)
    5. Unique connector-family fallback (only when neither side has a conflicting EDID)

    Returns (live_name_to_config_key, config_metadata_dirty).
    """
    mapping: dict[str, str] = {}
    claimed: set[str] = set()
    dirty = False

    # Pass 1: EDID serial match (most reliable across cables/ports/sessions)
    for mon in monitors:
        serial = _norm_id(mon.serial).lower()
        model = _norm_id(mon.model).lower()
        if not serial:
            continue
        candidates = [
            key
            for key, assign in cfg.monitors.items()
            if key not in claimed
            and _norm_id(assign.monitor_serial).lower() == serial
            and (not model or not _norm_id(assign.monitor_model) or _norm_id(assign.monitor_model).lower() == model)
        ]
        if len(candidates) == 1:
            mapping[mon.name] = candidates[0]
            claimed.add(candidates[0])

    # Pass 2: exact connector name (guarded against hardware identity conflict)
    for mon in monitors:
        if mon.name in mapping:
            continue
        assign = cfg.monitors.get(mon.name)
        if assign is not None and mon.name not in claimed and not _has_edid_conflict(mon, assign):
            mapping[mon.name] = mon.name
            claimed.add(mon.name)

    # Pass 3: previously recorded cross-session connector alias (guarded against EDID conflict)
    for mon in monitors:
        if mon.name in mapping:
            continue
        for key, assign in cfg.monitors.items():
            if key in claimed:
                continue
            if mon.name in assign.monitor_aliases and not _has_edid_conflict(mon, assign):
                mapping[mon.name] = key
                claimed.add(key)
                break

    # Pass 4: unique EDID model match
    unresolved = [m for m in monitors if m.name not in mapping]
    model_counts: dict[str, int] = {}
    for mon in unresolved:
        ml = _norm_id(mon.model).lower()
        if ml:
            model_counts[ml] = model_counts.get(ml, 0) + 1

    for mon in unresolved:
        ml = _norm_id(mon.model).lower()
        if not ml or model_counts.get(ml, 0) != 1:
            continue
        candidates = [
            key
            for key, assign in cfg.monitors.items()
            if key not in claimed
            and _norm_id(assign.monitor_model).lower() == ml
            and not _has_edid_conflict(mon, assign)
        ]
        if len(candidates) == 1:
            mapping[mon.name] = candidates[0]
            claimed.add(candidates[0])

    # Pass 5: unique connector-family fallback (only when EDID does not conflict)
    unresolved = [m for m in monitors if m.name not in mapping]
    fam_mon_counts: dict[str, int] = {}
    for mon in unresolved:
        fam = _connector_family(mon.name)
        fam_mon_counts[fam] = fam_mon_counts.get(fam, 0) + 1

    for mon in unresolved:
        fam = _connector_family(mon.name)
        if fam_mon_counts.get(fam, 0) != 1:
            continue
        candidates = [
            key
            for key, assign in cfg.monitors.items()
            if key not in claimed
            and _connector_family(key) == fam
            and not _has_edid_conflict(mon, assign)
        ]
        if len(candidates) == 1:
            mapping[mon.name] = candidates[0]
            claimed.add(candidates[0])

    # Sync hardware metadata and aliases on all matched entries
    for mon in monitors:
        key = mapping.get(mon.name)
        if key is not None:
            if _sync_monitor_metadata(cfg.monitors[key], mon, key):
                dirty = True
        elif create_missing:
            is_secondary = not mon.primary and len(monitors) > 1
            assign = MonitorAssignment(
                silent=is_secondary,
                monitor_make=_norm_id(mon.make),
                monitor_model=_norm_id(mon.model),
                monitor_serial=_norm_id(mon.serial),
            )
            cfg.monitors[mon.name] = assign
            mapping[mon.name] = mon.name
            claimed.add(mon.name)
            dirty = True

    return mapping, dirty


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
        if s.get("wayland_layer") in ("background", "bottom", "top", "overlay"):
            cfg.settings.wayland_layer = s["wayland_layer"]
        if s.get("hwdec") in ("auto", "nvdec-copy", "no"):
            cfg.settings.hwdec = s["hwdec"]
        ignore_ids = s.get("wayland_fullscreen_pause_ignore_appids")
        if isinstance(ignore_ids, list):
            cfg.settings.wayland_fullscreen_pause_ignore_appids = [
                str(x).strip() for x in ignore_ids if isinstance(x, str) and x.strip()
            ]
        for bkey in (
            "wayland_fullscreen_pause_only_active",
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
            raw_aliases = mdata.get("monitor_aliases", [])
            aliases = (
                [str(x).strip() for x in raw_aliases if isinstance(x, str) and x.strip()]
                if isinstance(raw_aliases, list)
                else []
            )
            assign = MonitorAssignment(
                wallpaper_path=str(mdata.get("wallpaper_path", "")),
                scaling=mdata.get("scaling", "fill")
                if mdata.get("scaling") in ("fill", "fit", "stretch", "default")
                else "fill",
                silent=bool(mdata.get("silent", False)),
                volume=max(0, min(128, int(mdata.get("volume", 15)))),
                fps=max(10, min(240, int(mdata.get("fps", 30)))),
                monitor_make=str(mdata.get("monitor_make", "") or ""),
                monitor_model=str(mdata.get("monitor_model", "") or ""),
                monitor_serial=str(mdata.get("monitor_serial", "") or ""),
                monitor_aliases=aliases,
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


def _serialize_monitor(assign: MonitorAssignment) -> dict[str, Any]:
    out: dict[str, Any] = {
        "wallpaper_path": assign.wallpaper_path,
        "scaling": assign.scaling,
        "silent": assign.silent,
        "volume": assign.volume,
        "fps": assign.fps,
        "property_overrides": assign.property_overrides,
    }
    if assign.monitor_make:
        out["monitor_make"] = assign.monitor_make
    if assign.monitor_model:
        out["monitor_model"] = assign.monitor_model
    if assign.monitor_serial:
        out["monitor_serial"] = assign.monitor_serial
    if assign.monitor_aliases:
        out["monitor_aliases"] = assign.monitor_aliases
    return out


def save_config(cfg: AppConfig) -> None:
    CONFIG_DIR.mkdir(parents=True, exist_ok=True)
    payload = {
        "settings": {
            "wallpaper_dirs": cfg.settings.wallpaper_dirs,
            "assets_dir": cfg.settings.assets_dir,
            "binary_path": cfg.settings.binary_path,
            "x11_mode": cfg.settings.x11_mode,
            "wayland_layer": cfg.settings.wayland_layer,
            "wayland_fullscreen_pause_only_active": cfg.settings.wayland_fullscreen_pause_only_active,
            "wayland_fullscreen_pause_ignore_appids": cfg.settings.wayland_fullscreen_pause_ignore_appids,
            "hwdec": cfg.settings.hwdec,
            "mouse_passthrough": cfg.settings.mouse_passthrough,
            "disable_mouse": cfg.settings.disable_mouse,
            "disable_parallax": cfg.settings.disable_parallax,
            "no_fullscreen_pause": cfg.settings.no_fullscreen_pause,
            "no_automute": cfg.settings.no_automute,
            "disable_particles": cfg.settings.disable_particles,
            "color_scheme": cfg.settings.color_scheme,
        },
        "monitors": {
            mname: _serialize_monitor(assign)
            for mname, assign in cfg.monitors.items()
        },
    }
    with _file_lock(_CONFIG_LOCK_FILE):
        _atomic_write_json_unlocked(CONFIG_FILE, payload)


def load_pid_state(*, locked: bool = False) -> dict[str, dict[str, Any]]:
    def _read() -> dict[str, dict[str, Any]]:
        if not PIDS_FILE.is_file():
            return {}
        try:
            data = json.loads(PIDS_FILE.read_text(encoding="utf-8"))
            return data if isinstance(data, dict) else {}
        except Exception:
            return {}

    if locked:
        return _read()
    with _file_lock(_PIDS_LOCK_FILE):
        return _read()


def save_pid_state(state: dict[str, dict[str, Any]], *, locked: bool = False) -> None:
    if locked:
        _atomic_write_json_unlocked(PIDS_FILE, state)
        return
    with _file_lock(_PIDS_LOCK_FILE):
        _atomic_write_json_unlocked(PIDS_FILE, state)
