from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
from pathlib import Path
from typing import Any

from models import MonitorInfo

# Example xrandr lines:
# DP-2 connected primary 2560x1440+0+267 (normal left inverted right x axis y axis) 600mm x 340mm
# HDMI-1 connected 1080x1920+2560+0 left (normal left inverted right x axis y axis) 527mm x 296mm
_XRANDR_RE = re.compile(
    r"^(?P<name>\S+)\s+connected\s+"
    r"(?P<primary>primary\s+)?"
    r"(?P<w>\d+)x(?P<h>\d+)\+(?P<x>-?\d+)\+(?P<y>-?\d+)"
    r"(?:\s+(?P<rot>left|right|inverted|normal))?"
)
_HEX_LINE_RE = re.compile(r"^[0-9a-fA-F]+$")
_WLR_OUTPUT_RE = re.compile(r"^(?P<name>\S+)\s+\"(?P<desc>.*)\"$")
_WLR_MODE_RE = re.compile(r"^(?P<w>\d+)x(?P<h>\d+)\s+px.*\(current")
_WLR_POS_RE = re.compile(r"^Position:\s*(?P<x>-?\d+),(?P<y>-?\d+)")
_DRM_CONNECTOR_RE = re.compile(r"^card\d+-(?P<name>.+)$")


def detect_session_type() -> str:
    """Return 'wayland' or 'x11' based on current environment variables."""
    st = os.environ.get("XDG_SESSION_TYPE", "").strip().lower()
    if st in ("wayland", "x11"):
        return st
    if (
        os.environ.get("WAYLAND_DISPLAY")
        or os.environ.get("NIRI_SOCKET")
        or os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
        or os.environ.get("SWAYSOCK")
    ):
        return "wayland"
    return "x11"


def is_wayland_session() -> bool:
    return detect_session_type() == "wayland"


def _clean_field(val: Any) -> str:
    s = str(val or "").strip()
    return "" if s.lower() == "unknown" else s


def _normalize_rotation(raw: Any) -> str:
    if isinstance(raw, int):
        return {
            0: "normal",
            1: "left",
            2: "inverted",
            3: "right",
            4: "normal",
            5: "left",
            6: "inverted",
            7: "right",
        }.get(raw, "normal")
    s = str(raw or "normal").strip().lower().replace("_", "-")
    if s in ("90", "flipped-90", "flipped90", "left"):
        return "left"
    if s in ("270", "flipped-270", "flipped270", "right"):
        return "right"
    if s in ("180", "flipped-180", "flipped180", "inverted"):
        return "inverted"
    return "normal"


def _logical_size_from_physical(w: int, h: int, rotation: str, scale: float) -> tuple[int, int]:
    if rotation in ("left", "right"):
        w, h = h, w
    sc = scale if scale and scale > 0 else 1.0
    return (max(1, int(round(w / sc))), max(1, int(round(h / sc))))


def _parse_edid_bytes(data: bytes) -> tuple[str, str, str]:
    """Parse VESA EDID 1.3/1.4 binary block into (pnp_make, model, serial)."""
    if len(data) < 128 or data[0:8] != b"\x00\xff\xff\xff\xff\xff\xff\x00":
        return ("", "", "")

    # 3-letter PNP manufacturer ID (bytes 8..9, big-endian)
    pnp_raw = (data[8] << 8) | data[9]
    c1 = chr(((pnp_raw >> 10) & 0x1F) + 64)
    c2 = chr(((pnp_raw >> 5) & 0x1F) + 64)
    c3 = chr((pnp_raw & 0x1F) + 64)
    make = (c1 + c2 + c3) if all("A" <= c <= "Z" for c in (c1, c2, c3)) else ""

    model = ""
    serial = ""
    for off in (54, 72, 90, 108):
        block = data[off : off + 18]
        if block[0:3] != b"\x00\x00\x00":
            continue
        tag = block[3]
        raw_text = block[5:18].split(b"\n", 1)[0].replace(b"\x00", b"").decode("ascii", errors="ignore").strip()
        if tag == 0xFC and raw_text and not model:
            model = raw_text
        elif tag == 0xFF and raw_text and not serial:
            serial = raw_text

    if not serial:
        num_serial = int.from_bytes(data[12:16], "little")
        if num_serial not in (0, 0x01010101):
            serial = str(num_serial)

    return (make, model, serial)


def _read_drm_edid_map() -> dict[str, tuple[str, str, str]]:
    """Read EDID (make, model, serial) per DRM connector name from /sys/class/drm."""
    out: dict[str, tuple[str, str, str]] = {}
    drm_root = Path("/sys/class/drm")
    if not drm_root.is_dir():
        return out
    try:
        for entry in sorted(drm_root.iterdir()):
            m = _DRM_CONNECTOR_RE.match(entry.name)
            if not m:
                continue
            conn = m.group("name")
            edid_path = entry / "edid"
            try:
                raw = edid_path.read_bytes()
            except OSError:
                continue
            if raw:
                parsed = _parse_edid_bytes(raw)
                if any(parsed):
                    out[conn] = parsed
    except OSError:
        pass
    return out


def _enrich_with_drm_edid(monitors: list[MonitorInfo]) -> list[MonitorInfo]:
    if not monitors:
        return monitors
    needs = any(not (m.make and m.model and m.serial) for m in monitors)
    if not needs:
        return monitors
    edid_map = _read_drm_edid_map()
    if not edid_map:
        return monitors
    for mon in monitors:
        info = edid_map.get(mon.name)
        if not info:
            continue
        make, model, serial = info
        if not mon.make and make:
            mon.make = make
        if not mon.model and model:
            mon.model = model
        if not mon.serial and serial:
            mon.serial = serial
    return monitors


def _finalize_monitors(monitors: list[MonitorInfo]) -> list[MonitorInfo]:
    if not monitors:
        return []
    monitors.sort(key=lambda mon: (mon.x, mon.y, not mon.primary, mon.name))
    if not any(m.primary for m in monitors):
        # Wayland has no formal primary output flag; choose leftmost landscape/largest monitor
        best = min(
            monitors,
            key=lambda m: (m.x, m.is_portrait, -(m.width * m.height), m.y, m.name),
        )
        best.primary = True
    return _enrich_with_drm_edid(monitors)


def parse_xrandr_output(text: str) -> list[MonitorInfo]:
    monitors: list[MonitorInfo] = []
    current_mon: MonitorInfo | None = None
    in_edid = False
    edid_hex: list[str] = []

    def _flush_edid() -> None:
        nonlocal in_edid, edid_hex
        if current_mon is not None and edid_hex:
            try:
                make, model, serial = _parse_edid_bytes(bytes.fromhex("".join(edid_hex)))
                if make and not current_mon.make:
                    current_mon.make = make
                if model and not current_mon.model:
                    current_mon.model = model
                if serial and not current_mon.serial:
                    current_mon.serial = serial
            except ValueError:
                pass
        in_edid = False
        edid_hex = []

    for raw_line in text.splitlines():
        if not raw_line.startswith((" ", "\t")):
            _flush_edid()
            current_mon = None
            m = _XRANDR_RE.match(raw_line.strip())
            if not m:
                continue
            current_mon = MonitorInfo(
                name=m.group("name"),
                width=int(m.group("w")),
                height=int(m.group("h")),
                x=int(m.group("x")),
                y=int(m.group("y")),
                primary=bool(m.group("primary")),
                rotation=m.group("rot") or "normal",
            )
            monitors.append(current_mon)
            continue

        if current_mon is None:
            continue

        stripped = raw_line.strip()
        if stripped.startswith("EDID:"):
            in_edid = True
            edid_hex = []
            tail = stripped[5:].strip()
            if tail and _HEX_LINE_RE.match(tail):
                edid_hex.append(tail)
        elif in_edid:
            if stripped and _HEX_LINE_RE.match(stripped):
                edid_hex.append(stripped)
            else:
                _flush_edid()

    _flush_edid()
    return _finalize_monitors(monitors)


def detect_monitors_xrandr() -> list[MonitorInfo]:
    if not shutil.which("xrandr"):
        return []
    for args in (["xrandr", "--props"], ["xrandr", "--query"]):
        try:
            res = subprocess.run(
                args,
                capture_output=True,
                text=True,
                timeout=3.0,
                check=False,
            )
            if res.returncode == 0 and res.stdout:
                mons = parse_xrandr_output(res.stdout)
                if mons:
                    return mons
        except Exception:
            continue
    return []


def detect_monitors_niri() -> list[MonitorInfo]:
    if not os.environ.get("NIRI_SOCKET") or not shutil.which("niri"):
        return []
    try:
        res = subprocess.run(
            ["niri", "msg", "-j", "outputs"],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode != 0 or not res.stdout:
            return []
        data = json.loads(res.stdout)
    except Exception:
        return []

    if not isinstance(data, dict):
        return []

    focused_name = ""
    try:
        fres = subprocess.run(
            ["niri", "msg", "-j", "focused-output"],
            capture_output=True,
            text=True,
            timeout=1.5,
            check=False,
        )
        if fres.returncode == 0 and fres.stdout:
            fdata = json.loads(fres.stdout)
            if isinstance(fdata, dict):
                focused_name = str(fdata.get("name", "") or "")
    except Exception:
        pass

    monitors: list[MonitorInfo] = []
    for key, info in data.items():
        if not isinstance(info, dict):
            continue
        logical = info.get("logical")
        if not isinstance(logical, dict):
            continue
        name = str(info.get("name") or key)
        w = int(logical.get("width", 0))
        h = int(logical.get("height", 0))
        if w <= 0 or h <= 0:
            continue
        monitors.append(
            MonitorInfo(
                name=name,
                width=w,
                height=h,
                x=int(logical.get("x", 0)),
                y=int(logical.get("y", 0)),
                primary=False,
                rotation=_normalize_rotation(logical.get("transform")),
                make=_clean_field(info.get("make")),
                model=_clean_field(info.get("model")),
                serial=_clean_field(info.get("serial")),
                scale=float(logical.get("scale", 1.0) or 1.0),
            )
        )

    # Prefer leftmost landscape/largest as primary via _finalize_monitors; if single output use focused
    if len(monitors) == 1 and focused_name and monitors[0].name == focused_name:
        monitors[0].primary = True
    return _finalize_monitors(monitors)


def detect_monitors_hyprland() -> list[MonitorInfo]:
    if not os.environ.get("HYPRLAND_INSTANCE_SIGNATURE") or not shutil.which("hyprctl"):
        return []
    try:
        res = subprocess.run(
            ["hyprctl", "monitors", "-j"],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode != 0 or not res.stdout:
            return []
        data = json.loads(res.stdout)
    except Exception:
        return []

    if not isinstance(data, list):
        return []

    monitors: list[MonitorInfo] = []
    for item in data:
        if not isinstance(item, dict) or item.get("disabled"):
            continue
        name = str(item.get("name", "") or "")
        pw = int(item.get("width", 0))
        ph = int(item.get("height", 0))
        if not name or pw <= 0 or ph <= 0:
            continue
        rot = _normalize_rotation(item.get("transform", 0))
        scale = float(item.get("scale", 1.0) or 1.0)
        lw, lh = _logical_size_from_physical(pw, ph, rot, scale)
        monitors.append(
            MonitorInfo(
                name=name,
                width=lw,
                height=lh,
                x=int(item.get("x", 0)),
                y=int(item.get("y", 0)),
                primary=False,
                rotation=rot,
                make=_clean_field(item.get("make")),
                model=_clean_field(item.get("model")),
                serial=_clean_field(item.get("serial")),
                scale=scale,
            )
        )
    return _finalize_monitors(monitors)


def detect_monitors_sway() -> list[MonitorInfo]:
    if not os.environ.get("SWAYSOCK") or not shutil.which("swaymsg"):
        return []
    try:
        res = subprocess.run(
            ["swaymsg", "-t", "get_outputs", "-r"],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode != 0 or not res.stdout:
            return []
        data = json.loads(res.stdout)
    except Exception:
        return []

    if not isinstance(data, list):
        return []

    monitors: list[MonitorInfo] = []
    for item in data:
        if not isinstance(item, dict) or not item.get("active", True):
            continue
        name = str(item.get("name", "") or "")
        rect = item.get("rect")
        if not name or not isinstance(rect, dict):
            continue
        w = int(rect.get("width", 0))
        h = int(rect.get("height", 0))
        if w <= 0 or h <= 0:
            continue
        monitors.append(
            MonitorInfo(
                name=name,
                width=w,
                height=h,
                x=int(rect.get("x", 0)),
                y=int(rect.get("y", 0)),
                primary=bool(item.get("primary", False)),
                rotation=_normalize_rotation(item.get("transform")),
                make=_clean_field(item.get("make")),
                model=_clean_field(item.get("model")),
                serial=_clean_field(item.get("serial")),
                scale=float(item.get("scale", 1.0) or 1.0),
            )
        )
    return _finalize_monitors(monitors)


def _parse_wlr_randr_text(text: str) -> list[MonitorInfo]:
    monitors: list[MonitorInfo] = []
    cur: dict[str, Any] | None = None

    def _flush() -> None:
        if cur is None or not cur.get("enabled", True):
            return
        pw, ph = cur.get("w", 0), cur.get("h", 0)
        if not cur.get("name") or pw <= 0 or ph <= 0:
            return
        rot = _normalize_rotation(cur.get("transform", "normal"))
        scale = float(cur.get("scale", 1.0) or 1.0)
        lw, lh = _logical_size_from_physical(pw, ph, rot, scale)
        monitors.append(
            MonitorInfo(
                name=cur["name"],
                width=lw,
                height=lh,
                x=int(cur.get("x", 0)),
                y=int(cur.get("y", 0)),
                primary=False,
                rotation=rot,
                make=_clean_field(cur.get("make")),
                model=_clean_field(cur.get("model")),
                serial=_clean_field(cur.get("serial")),
                scale=scale,
            )
        )

    for raw_line in text.splitlines():
        if not raw_line.startswith((" ", "\t")):
            _flush()
            cur = None
            m = _WLR_OUTPUT_RE.match(raw_line.strip())
            if m:
                cur = {"name": m.group("name"), "enabled": True}
            elif raw_line.strip():
                cur = {"name": raw_line.strip().split()[0], "enabled": True}
            continue
        if cur is None:
            continue
        s = raw_line.strip()
        if s.startswith("Enabled:"):
            cur["enabled"] = s.split(":", 1)[1].strip().lower() == "yes"
        elif s.startswith("Make:"):
            cur["make"] = s.split(":", 1)[1].strip()
        elif s.startswith("Model:"):
            cur["model"] = s.split(":", 1)[1].strip()
        elif s.startswith("Serial:"):
            cur["serial"] = s.split(":", 1)[1].strip()
        elif s.startswith("Transform:"):
            cur["transform"] = s.split(":", 1)[1].strip()
        elif s.startswith("Scale:"):
            try:
                cur["scale"] = float(s.split(":", 1)[1].strip())
            except ValueError:
                pass
        else:
            pm = _WLR_POS_RE.match(s)
            if pm:
                cur["x"] = int(pm.group("x"))
                cur["y"] = int(pm.group("y"))
                continue
            mm = _WLR_MODE_RE.match(s)
            if mm:
                cur["w"] = int(mm.group("w"))
                cur["h"] = int(mm.group("h"))

    _flush()
    return _finalize_monitors(monitors)


def detect_monitors_wlr_randr() -> list[MonitorInfo]:
    if not shutil.which("wlr-randr"):
        return []
    # Try structured JSON first (wlr-randr >= 0.4)
    try:
        res = subprocess.run(
            ["wlr-randr", "--json"],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode == 0 and res.stdout.strip().startswith("["):
            data = json.loads(res.stdout)
            monitors: list[MonitorInfo] = []
            for item in data:
                if not isinstance(item, dict) or not item.get("enabled", True):
                    continue
                name = str(item.get("name", "") or "")
                modes = item.get("modes") or []
                cur_mode = next((m for m in modes if isinstance(m, dict) and m.get("current")), None)
                if not name or not cur_mode:
                    continue
                pw = int(cur_mode.get("width", 0))
                ph = int(cur_mode.get("height", 0))
                if pw <= 0 or ph <= 0:
                    continue
                rot = _normalize_rotation(item.get("transform"))
                scale = float(item.get("scale", 1.0) or 1.0)
                lw, lh = _logical_size_from_physical(pw, ph, rot, scale)
                pos = item.get("position") or {}
                monitors.append(
                    MonitorInfo(
                        name=name,
                        width=lw,
                        height=lh,
                        x=int(pos.get("x", 0)),
                        y=int(pos.get("y", 0)),
                        primary=False,
                        rotation=rot,
                        make=_clean_field(item.get("make")),
                        model=_clean_field(item.get("model")),
                        serial=_clean_field(item.get("serial")),
                        scale=scale,
                    )
                )
            if monitors:
                return _finalize_monitors(monitors)
    except Exception:
        pass

    # Fallback to plain text wlr-randr output
    try:
        res = subprocess.run(
            ["wlr-randr"],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode == 0 and res.stdout:
            return _parse_wlr_randr_text(res.stdout)
    except Exception:
        pass
    return []


def detect_monitors_drm_sysfs() -> list[MonitorInfo]:
    """Universal headless fallback using /sys/class/drm connectors + EDID."""
    drm_root = Path("/sys/class/drm")
    if not drm_root.is_dir():
        return []
    monitors: list[MonitorInfo] = []
    seen: set[str] = set()
    x_cursor = 0
    try:
        for entry in sorted(drm_root.iterdir()):
            m = _DRM_CONNECTOR_RE.match(entry.name)
            if not m:
                continue
            conn = m.group("name")
            if conn in seen:
                continue
            try:
                status = (entry / "status").read_text(encoding="utf-8", errors="ignore").strip().lower()
            except OSError:
                continue
            if status != "connected":
                continue
            enabled_path = entry / "enabled"
            if enabled_path.is_file():
                try:
                    if enabled_path.read_text(encoding="utf-8", errors="ignore").strip().lower() != "enabled":
                        continue
                except OSError:
                    pass

            w, h = 1920, 1080
            modes_path = entry / "modes"
            if modes_path.is_file():
                try:
                    first_mode = modes_path.read_text(encoding="utf-8", errors="ignore").splitlines()
                    if first_mode:
                        mm = re.match(r"^(\d+)x(\d+)", first_mode[0].strip())
                        if mm:
                            w, h = int(mm.group(1)), int(mm.group(2))
                except OSError:
                    pass

            make = model = serial = ""
            try:
                raw_edid = (entry / "edid").read_bytes()
                make, model, serial = _parse_edid_bytes(raw_edid)
            except OSError:
                pass

            seen.add(conn)
            monitors.append(
                MonitorInfo(
                    name=conn,
                    width=w,
                    height=h,
                    x=x_cursor,
                    y=0,
                    primary=False,
                    rotation="normal",
                    make=make,
                    model=model,
                    serial=serial,
                )
            )
            x_cursor += w
    except OSError:
        return []
    return _finalize_monitors(monitors)


def detect_monitors_gdk() -> list[MonitorInfo]:
    try:
        import gi

        gi.require_version("Gdk", "4.0")
        from gi.repository import Gdk

        display = Gdk.Display.get_default()
        if display is None:
            return []
        model = display.get_monitors()
        monitors: list[MonitorInfo] = []
        for i in range(model.get_n_items()):
            mon = model.get_item(i)
            geom = mon.get_geometry()
            connector = mon.get_connector() or f"Monitor-{i + 1}"
            w = int(geom.width)
            h = int(geom.height)
            # GDK4 geometry already reflects compositor transform; infer rotation when portrait
            rot = "left" if h > w else "normal"
            make = _clean_field(mon.get_manufacturer() if hasattr(mon, "get_manufacturer") else "")
            mon_model = _clean_field(mon.get_model() if hasattr(mon, "get_model") else "")
            scale = float(mon.get_scale() if hasattr(mon, "get_scale") else mon.get_scale_factor())
            monitors.append(
                MonitorInfo(
                    name=connector,
                    width=w,
                    height=h,
                    x=int(geom.x),
                    y=int(geom.y),
                    primary=False,
                    rotation=rot,
                    make=make,
                    model=mon_model,
                    scale=scale,
                )
            )
        return _finalize_monitors(monitors)
    except Exception:
        return []


def detect_monitors_wayland(*, allow_gdk: bool = True) -> list[MonitorInfo]:
    """Detect active outputs on Wayland across compositors without touching XWayland xrandr."""
    detectors = [
        detect_monitors_niri,
        detect_monitors_hyprland,
        detect_monitors_sway,
        detect_monitors_wlr_randr,
    ]
    if allow_gdk:
        detectors.append(detect_monitors_gdk)
    detectors.append(detect_monitors_drm_sysfs)
    for detector in detectors:
        monitors = detector()
        if monitors:
            return monitors
    return []


def detect_monitors(*, allow_gdk: bool = True) -> list[MonitorInfo]:
    if is_wayland_session():
        monitors = detect_monitors_wayland(allow_gdk=allow_gdk)
        if monitors:
            return monitors
    else:
        monitors = detect_monitors_xrandr()
        if monitors:
            return monitors
        if allow_gdk:
            monitors = detect_monitors_gdk()
            if monitors:
                return monitors
    return [MonitorInfo(name="DP-1", width=1920, height=1080, x=0, y=0, primary=True)]
