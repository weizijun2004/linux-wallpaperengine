from __future__ import annotations

import re
import subprocess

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


def parse_xrandr_output(text: str) -> list[MonitorInfo]:
    monitors: list[MonitorInfo] = []
    for line in text.splitlines():
        m = _XRANDR_RE.match(line.strip())
        if not m:
            continue
        monitors.append(
            MonitorInfo(
                name=m.group("name"),
                width=int(m.group("w")),
                height=int(m.group("h")),
                x=int(m.group("x")),
                y=int(m.group("y")),
                primary=bool(m.group("primary")),
                rotation=m.group("rot") or "normal",
            )
        )
    # Sort left-to-right, then top-to-bottom (primary tie-breaker)
    monitors.sort(key=lambda mon: (mon.x, mon.y, not mon.primary, mon.name))
    return monitors


def detect_monitors_xrandr() -> list[MonitorInfo]:
    try:
        res = subprocess.run(
            ["xrandr", "--query"],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode == 0 and res.stdout:
            return parse_xrandr_output(res.stdout)
    except Exception:
        pass
    return []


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
            monitors.append(
                MonitorInfo(
                    name=connector,
                    width=geom.width,
                    height=geom.height,
                    x=geom.x,
                    y=geom.y,
                    primary=(i == 0),
                )
            )
        monitors.sort(key=lambda m: (m.x, m.y, m.name))
        return monitors
    except Exception:
        return []


def detect_monitors() -> list[MonitorInfo]:
    monitors = detect_monitors_xrandr()
    if monitors:
        return monitors
    monitors = detect_monitors_gdk()
    if monitors:
        return monitors
    return [MonitorInfo(name="DP-1", width=1920, height=1080, x=0, y=0, primary=True)]
