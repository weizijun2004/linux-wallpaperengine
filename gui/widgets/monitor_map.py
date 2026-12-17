from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import math
from typing import Callable

import cairo
import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("Pango", "1.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GLib, Gtk, Pango, PangoCairo

from models import MonitorInfo
from widgets import load_cover_pixbuf, pixbuf_to_cairo_surface


def _draw_pango_text(
    cr: cairo.Context,
    text: str,
    x: float,
    y: float,
    max_w: float,
    font_desc: str,
    rgba: tuple[float, float, float, float],
) -> float:
    layout = PangoCairo.create_layout(cr)
    layout.set_font_description(Pango.FontDescription.from_string(font_desc))
    layout.set_text(text, -1)
    layout.set_width(int(max(1.0, max_w) * Pango.SCALE))
    layout.set_ellipsize(Pango.EllipsizeMode.END)
    cr.save()
    cr.set_source_rgba(*rgba)
    cr.move_to(x, y)
    PangoCairo.show_layout(cr, layout)
    cr.restore()
    _, logical = layout.get_pixel_extents()
    return float(logical.height)


def _rounded_rect(cr: cairo.Context, x: float, y: float, w: float, h: float, r: float) -> None:
    r = min(r, w / 2.0, h / 2.0)
    cr.new_sub_path()
    cr.arc(x + w - r, y + r, r, -math.pi / 2.0, 0.0)
    cr.arc(x + w - r, y + h - r, r, 0.0, math.pi / 2.0)
    cr.arc(x + r, y + h - r, r, math.pi / 2.0, math.pi)
    cr.arc(x + r, y + r, r, math.pi, 3.0 * math.pi / 2.0)
    cr.close_path()


class MonitorMap(Gtk.DrawingArea):
    """Proportional interactive visual layout of connected monitors (supports landscape & portrait)."""

    def __init__(self, on_select: Callable[[str], None]) -> None:
        super().__init__()
        self._on_select = on_select
        self._monitors: list[MonitorInfo] = []
        self._selected_name: str = ""
        self._hovered_name: str = ""
        self._assigned_previews: dict[str, str] = {}  # monitor_name -> preview image path
        self._assigned_titles: dict[str, str] = {}  # monitor_name -> wallpaper title
        self._running_monitors: set[str] = set()
        self._surface_cache: dict[str, cairo.ImageSurface | None] = {}
        self._loading_paths: set[str] = set()
        self._executor = ThreadPoolExecutor(max_workers=2, thread_name_prefix="wp-monmap")
        self._closed = False
        self._hit_rects: list[tuple[str, float, float, float, float]] = []

        self.set_content_height(150)
        self.set_hexpand(True)
        self.set_draw_func(self._on_draw)
        self.add_css_class("monitor-map")

        click = Gtk.GestureClick.new()
        click.connect("released", self._on_click)
        self.add_controller(click)

        motion = Gtk.EventControllerMotion.new()
        motion.connect("motion", self._on_motion)
        motion.connect("leave", self._on_leave)
        self.add_controller(motion)

    def set_monitors(self, monitors: list[MonitorInfo], selected_name: str = "") -> None:
        self._monitors = list(monitors)
        names = {m.name for m in self._monitors}
        if selected_name in names:
            self._selected_name = selected_name
        elif self._selected_name not in names and self._monitors:
            prim = next((m.name for m in self._monitors if m.primary), self._monitors[0].name)
            self._selected_name = prim
        self.queue_draw()

    def set_selected(self, monitor_name: str) -> None:
        if monitor_name != self._selected_name:
            self._selected_name = monitor_name
            self.queue_draw()

    def set_monitor_states(
        self,
        assigned_previews: dict[str, str],
        assigned_titles: dict[str, str],
        running_monitors: set[str],
    ) -> None:
        self._assigned_previews = dict(assigned_previews)
        self._assigned_titles = dict(assigned_titles)
        self._running_monitors = set(running_monitors)

        active_paths = {p for p in self._assigned_previews.values() if p}
        if len(self._surface_cache) > 16:
            for cached_path in list(self._surface_cache):
                if cached_path not in active_paths:
                    self._surface_cache.pop(cached_path, None)

        for preview_path in active_paths:
            if preview_path not in self._surface_cache and preview_path not in self._loading_paths:
                self._loading_paths.add(preview_path)
                self._executor.submit(self._load_surface_worker, preview_path)

        self.queue_draw()

    def _load_surface_worker(self, preview_path: str) -> None:
        if self._closed:
            return
        pb = load_cover_pixbuf(preview_path, 320, 200)
        surf = pixbuf_to_cairo_surface(pb) if pb is not None else None
        if self._closed:
            return

        def _apply() -> bool:
            self._loading_paths.discard(preview_path)
            if not self._closed:
                self._surface_cache[preview_path] = surf
                self.queue_draw()
            return False

        GLib.idle_add(_apply)

    def _get_surface(self, preview_path: str) -> cairo.ImageSurface | None:
        # Never perform synchronous disk I/O or PNG decoding inside _on_draw().
        if not preview_path:
            return None
        return self._surface_cache.get(preview_path)

    def shutdown(self) -> None:
        self._closed = True
        self._executor.shutdown(wait=False, cancel_futures=True)

    def _hit_test(self, px: float, py: float) -> str:
        for name, rx, ry, rw, rh in self._hit_rects:
            if rx <= px <= rx + rw and ry <= py <= ry + rh:
                return name
        return ""

    def _on_click(self, _gesture: Gtk.GestureClick, _n: int, x: float, y: float) -> None:
        hit = self._hit_test(x, y)
        if hit:
            self._selected_name = hit
            self.queue_draw()
            self._on_select(hit)

    def _on_motion(self, _ctrl: Gtk.EventControllerMotion, x: float, y: float) -> None:
        hit = self._hit_test(x, y)
        if hit != self._hovered_name:
            self._hovered_name = hit
            self.set_cursor(Gdk.Cursor.new_from_name("pointer") if hit else None)
            self.queue_draw()

    def _on_leave(self, _ctrl: Gtk.EventControllerMotion) -> None:
        if self._hovered_name:
            self._hovered_name = ""
            self.set_cursor(None)
            self.queue_draw()

    def _on_draw(self, _area: Gtk.DrawingArea, cr: cairo.Context, width: int, height: int) -> None:
        self._hit_rects.clear()
        if not self._monitors or width <= 0 or height <= 0:
            return

        # Compute bounding box of physical monitor layout
        min_x = min(m.x for m in self._monitors)
        min_y = min(m.y for m in self._monitors)
        max_x = max(m.x + m.width for m in self._monitors)
        max_y = max(m.y + m.height for m in self._monitors)
        total_w = max(1, max_x - min_x)
        total_h = max(1, max_y - min_y)

        pad_x = 18.0
        pad_y = 12.0
        avail_w = max(10.0, width - 2 * pad_x)
        avail_h = max(10.0, height - 2 * pad_y)
        scale = min(avail_w / total_w, avail_h / total_h)

        # Center layout horizontally and vertically
        drawn_w = total_w * scale
        drawn_h = total_h * scale
        off_x = (width - drawn_w) / 2.0
        off_y = (height - drawn_h) / 2.0

        gap = 3.0  # crisp visual gap between adjacent monitors

        for mon in self._monitors:
            rx = off_x + (mon.x - min_x) * scale + gap
            ry = off_y + (mon.y - min_y) * scale + gap
            rw = max(56.0, mon.width * scale - gap * 2)
            rh = max(56.0, mon.height * scale - gap * 2)
            self._hit_rects.append((mon.name, rx, ry, rw, rh))

            is_sel = mon.name == self._selected_name
            is_hov = mon.name == self._hovered_name
            is_run = mon.name in self._running_monitors
            preview = self._assigned_previews.get(mon.name, "")
            wp_title = self._assigned_titles.get(mon.name, "")

            # Soft glow for selected monitor
            if is_sel:
                cr.save()
                _rounded_rect(cr, rx - 2.5, ry - 2.5, rw + 5.0, rh + 5.0, 11.0)
                cr.set_source_rgba(0.38, 0.63, 0.92, 0.25)
                cr.fill()
                cr.restore()

            # Clip monitor card
            cr.save()
            _rounded_rect(cr, rx, ry, rw, rh, 9.0)
            cr.clip()

            # Base fill
            cr.set_source_rgba(0.14, 0.15, 0.18, 0.96)
            cr.rectangle(rx, ry, rw, rh)
            cr.fill()

            # Assigned wallpaper thumbnail cover
            surf = self._get_surface(preview)
            if surf is not None:
                sw = surf.get_width()
                sh = surf.get_height()
                if sw > 0 and sh > 0:
                    img_scale = max(rw / sw, rh / sh)
                    ix = rx + (rw - sw * img_scale) / 2.0
                    iy = ry + (rh - sh * img_scale) / 2.0
                    cr.save()
                    cr.translate(ix, iy)
                    cr.scale(img_scale, img_scale)
                    cr.set_source_surface(surf, 0, 0)
                    cr.paint_with_alpha(0.75 if is_sel else 0.55)
                    cr.restore()

                # Subtle dark gradient scrim for crisp text legibility
                grad = cairo.LinearGradient(rx, ry, rx, ry + rh)
                grad.add_color_stop_rgba(0.0, 0.05, 0.06, 0.08, 0.55)
                grad.add_color_stop_rgba(0.5, 0.05, 0.06, 0.08, 0.25)
                grad.add_color_stop_rgba(1.0, 0.04, 0.05, 0.07, 0.78)
                cr.set_source(grad)
                cr.rectangle(rx, ry, rw, rh)
                cr.fill()

            # Monitor name + running status dot + resolution/orientation via PangoCairo (proper CJK + ellipsize)
            pad_in = 8.0
            inner_w = max(20.0, rw - pad_in * 2 - (12.0 if is_run else 0.0))
            label = f"{mon.name}" + (" (主)" if mon.primary and rw >= 110 else "")
            y_cur = ry + 6.0
            h1 = _draw_pango_text(cr, label, rx + pad_in, y_cur, inner_w, "Sans Bold 9.5", (0.97, 0.98, 1.0, 0.98))
            y_cur += h1 + 1.0

            # Running status green dot (top-right)
            if is_run:
                cr.arc(rx + rw - 11.0, ry + 13.0, 4.0, 0, math.tau)
                cr.set_source_rgba(0.24, 0.85, 0.48, 0.98)
                cr.fill()

            # Resolution & orientation (stack onto two neat lines on narrow portrait monitors)
            full_w = max(20.0, rw - pad_in * 2)
            if rw < 115.0:
                h2 = _draw_pango_text(
                    cr, f"{mon.width}×{mon.height}", rx + pad_in, y_cur, full_w, "Sans 7.5", (0.85, 0.88, 0.93, 0.9)
                )
                _draw_pango_text(
                    cr,
                    mon.orientation_label + (" · 主" if mon.primary else ""),
                    rx + pad_in,
                    y_cur + h2,
                    full_w,
                    "Sans 7.5",
                    (0.75, 0.82, 0.92, 0.85),
                )
            else:
                _draw_pango_text(
                    cr,
                    f"{mon.width}×{mon.height} · {mon.orientation_label}",
                    rx + pad_in,
                    y_cur,
                    full_w,
                    "Sans 8",
                    (0.85, 0.88, 0.93, 0.9),
                )

            # Assigned wallpaper title at bottom if room
            if rh >= 68.0:
                shown = wp_title if wp_title else "未指派桌布"
                col = (0.94, 0.96, 1.0, 0.95) if wp_title else (0.64, 0.68, 0.75, 0.78)
                _draw_pango_text(cr, shown, rx + pad_in, ry + rh - 20.0, full_w, "Sans 7.5", col)

            cr.restore()

            # Border outline
            _rounded_rect(cr, rx + 0.75, ry + 0.75, rw - 1.5, rh - 1.5, 9.0)
            if is_sel:
                cr.set_line_width(2.2)
                cr.set_source_rgba(0.38, 0.65, 0.96, 1.0)
            elif is_hov:
                cr.set_line_width(1.6)
                cr.set_source_rgba(0.65, 0.72, 0.82, 0.8)
            else:
                cr.set_line_width(1.2)
                cr.set_source_rgba(0.42, 0.46, 0.54, 0.45)
            cr.stroke()
