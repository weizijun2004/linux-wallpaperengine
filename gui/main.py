#!/usr/bin/env python3
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import copy
import os
import sys
from pathlib import Path
from typing import Callable

# Ensure sibling modules under gui/ are importable regardless of cwd
GUI_DIR = Path(__file__).resolve().parent
if str(GUI_DIR) not in sys.path:
    sys.path.insert(0, str(GUI_DIR))

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
gi.require_version("Gdk", "4.0")
from gi.repository import Adw, Gdk, GLib, Gtk

from config import get_autostart_snippet, load_config, resolve_monitor_keys, save_config
from engine import EngineManager
from models import AppConfig, MonitorAssignment, MonitorInfo, WallpaperItem
from monitors import detect_monitors, detect_monitors_gdk, detect_session_type
from scanner import scan_wallpapers
from widgets.monitor_map import MonitorMap
from widgets.preview_pane import PreviewPane
from widgets.settings_dialog import SettingsDialog
from widgets.wallpaper_grid import WallpaperGrid

APP_ID = "io.github.linux_wallpaperengine.gui"

APP_CSS = """
.monitor-strip {
    background-color: color-mix(in srgb, var(--card-bg-color) 65%, transparent);
    border-bottom: 1px solid color-mix(in srgb, var(--border-color) 85%, transparent);
}

.inspector-pane {
    background-color: color-mix(in srgb, var(--card-bg-color) 42%, transparent);
    border-left: 1px solid color-mix(in srgb, var(--border-color) 85%, transparent);
}

.inspector-target {
    font-size: 12px;
    font-weight: 600;
    color: var(--accent-color);
}

.preview-frame {
    border-radius: 10px;
    background-color: rgba(0, 0, 0, 0.35);
    border: 1px solid color-mix(in srgb, var(--border-color) 70%, transparent);
}

.wp-flow-child {
    padding: 0;
    border-radius: 10px;
}

.wp-flow-child:selected {
    background-color: transparent;
}

.wp-flow-child:selected .wp-card {
    border-color: var(--accent-color);
    box-shadow: 0 0 0 2px color-mix(in srgb, var(--accent-color) 35%, transparent);
}

.wp-card {
    border-radius: 10px;
    background-color: var(--card-bg-color);
    border: 1px solid color-mix(in srgb, var(--border-color) 60%, transparent);
    transition: border-color 140ms ease, box-shadow 140ms ease;
}

.wp-card:hover {
    border-color: color-mix(in srgb, var(--accent-color) 65%, transparent);
}

.wp-thumb-wrap {
    border-top-left-radius: 9px;
    border-top-right-radius: 9px;
    background-color: rgba(0, 0, 0, 0.25);
}

.wp-card-title {
    font-size: 12.5px;
    font-weight: 600;
}

.wp-badge {
    font-size: 10px;
    font-weight: 700;
    padding: 2px 6px;
    border-radius: 6px;
    color: #ffffff;
    background-color: rgba(0, 0, 0, 0.68);
}

.wp-badge-scene {
    background-color: rgba(44, 107, 214, 0.88);
}

.wp-badge-video {
    background-color: rgba(139, 70, 196, 0.88);
}

.wp-badge-web {
    background-color: rgba(27, 143, 116, 0.88);
}

.wp-badge-gif {
    background-color: rgba(25, 29, 36, 0.82);
}

.wp-badge-assigned {
    background-color: rgba(53, 132, 228, 0.92);
}

.wp-badge-running {
    background-color: rgba(30, 158, 82, 0.94);
}

.wp-badge-res {
    font-size: 9.5px;
    font-weight: 600;
    background-color: rgba(16, 20, 26, 0.78);
    color: rgba(240, 245, 250, 0.94);
}

.res-info-box {
    padding: 7px 10px;
    border-radius: 8px;
    background-color: color-mix(in srgb, var(--card-bg-color) 85%, transparent);
    border: 1px solid color-mix(in srgb, var(--border-color) 75%, transparent);
}

.res-info-main {
    font-weight: 600;
}

.res-fit-good {
    color: var(--success-color);
}

.res-fit-info {
    color: var(--accent-color);
}

.res-fit-warn {
    color: var(--warning-color);
}

.filter-bar button {
    min-height: 28px;
    padding: 2px 10px;
    font-size: 12px;
}
"""


class MainWindow(Adw.ApplicationWindow):
    def __init__(self, app: Adw.Application, cfg: AppConfig) -> None:
        super().__init__(application=app, title="Wallpaper Engine")
        self.set_default_size(1240, 780)
        self.set_size_request(920, 600)

        self._cfg = cfg
        self._engine = EngineManager()
        self._monitors: list[MonitorInfo] = []
        self._monitor_config_keys: dict[str, str] = {}
        self._selected_monitor: str = ""
        self._wallpapers: list[WallpaperItem] = []
        self._wp_by_path: dict[str, WallpaperItem] = {}
        self._selected_wp: WallpaperItem | None = None
        self._save_timer_id: int = 0
        self._poll_timer_id: int = 0
        self._search_timer_id: int = 0
        self._hotplug_timer_id: int = 0
        self._scan_gen: int = 0
        self._mon_gen: int = 0
        self._busy_ops: int = 0
        self._closed: bool = False
        self._io_executor = ThreadPoolExecutor(max_workers=2, thread_name_prefix="wp-io")
        self._engine_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="wp-engine")
        self._gdk_monitors_model = None
        self._gdk_monitors_handler_id: int = 0

        # Toast overlay wraps everything
        self._toast_overlay = Adw.ToastOverlay()
        toolbar_view = Adw.ToolbarView()

        # --- Top HeaderBar ---
        header = Adw.HeaderBar()

        # Left: compact count badge
        self._count_lbl = Gtk.Label(label="")
        self._count_lbl.add_css_class("caption")
        self._count_lbl.add_css_class("dim-label")
        self._count_lbl.set_margin_start(6)
        header.pack_start(self._count_lbl)

        # Center: search + type filter
        center_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        self._search = Gtk.SearchEntry()
        self._search.set_placeholder_text("搜尋名稱、標籤、解析度或直向…")
        self._search.set_size_request(250, -1)
        self._search.connect("search-changed", self._on_search_changed)
        center_box.append(self._search)

        filter_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=0)
        filter_box.add_css_class("linked")
        filter_box.add_css_class("filter-bar")
        self._filter_buttons: dict[str, Gtk.ToggleButton] = {}
        first_btn: Gtk.ToggleButton | None = None
        for key, lbl in (("all", "全部"), ("scene", "Scene"), ("video", "Video"), ("web", "Web")):
            btn = Gtk.ToggleButton(label=lbl)
            if first_btn is None:
                first_btn = btn
                btn.set_active(True)
            else:
                btn.set_group(first_btn)
            btn.connect("toggled", self._on_filter_toggled, key)
            filter_box.append(btn)
            self._filter_buttons[key] = btn
        center_box.append(filter_box)
        header.set_title_widget(center_box)

        # Right: Settings, Stop All, Apply All
        settings_btn = Gtk.Button(icon_name="emblem-system-symbolic")
        settings_btn.set_tooltip_text("設定（桌布路徑與引擎選項）")
        settings_btn.connect("clicked", self._on_open_settings)
        header.pack_end(settings_btn)

        self._stop_all_btn = Gtk.Button(label="全部停止")
        self._stop_all_btn.set_tooltip_text("停止所有螢幕的動態桌布")
        self._stop_all_btn.connect("clicked", self._on_stop_all)
        header.pack_end(self._stop_all_btn)

        self._apply_all_btn = Gtk.Button(label="套用全部")
        self._apply_all_btn.add_css_class("suggested-action")
        self._apply_all_btn.set_tooltip_text("套用所有已指派桌布的螢幕")
        self._apply_all_btn.connect("clicked", self._on_apply_all)
        header.pack_end(self._apply_all_btn)

        toolbar_view.add_top_bar(header)

        # --- Main Vertical Layout ---
        root_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)

        # 1. Visual Monitor Layout Strip
        mon_strip = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
        mon_strip.add_css_class("monitor-strip")
        mon_strip.set_margin_start(0)
        mon_strip.set_margin_end(0)

        self._monitor_map = MonitorMap(on_select=self._on_monitor_selected)
        mon_strip.append(self._monitor_map)

        mon_actions = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        mon_actions.set_valign(Gtk.Align.CENTER)
        mon_actions.set_margin_end(14)

        self._mon_summary_lbl = Gtk.Label(label="")
        self._mon_summary_lbl.set_xalign(1.0)
        self._mon_summary_lbl.add_css_class("caption")
        self._mon_summary_lbl.add_css_class("dim-label")
        mon_actions.append(self._mon_summary_lbl)

        self._refresh_mon_btn = Gtk.Button(label="重新偵測螢幕")
        self._refresh_mon_btn.add_css_class("flat")
        self._refresh_mon_btn.connect("clicked", lambda *_: self._refresh_monitors(notify=True))
        mon_actions.append(self._refresh_mon_btn)

        self._apply_same_btn = Gtk.Button(label="此桌布套用全螢幕")
        self._apply_same_btn.add_css_class("flat")
        self._apply_same_btn.set_tooltip_text("將目前選取的桌布同時指派並套用到所有螢幕")
        self._apply_same_btn.connect("clicked", self._on_apply_selected_to_all)
        mon_actions.append(self._apply_same_btn)

        mon_strip.append(mon_actions)
        root_box.append(mon_strip)

        # 2. Content Split: Left Grid + Right Inspector
        body_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=0)
        body_box.set_vexpand(True)
        body_box.set_hexpand(True)

        self._grid = WallpaperGrid(
            on_select=self._on_wallpaper_selected,
            on_activate=self._on_wallpaper_activated,
        )
        body_box.append(self._grid)

        self._preview_pane = PreviewPane(
            on_apply_monitor=self._on_apply_current_monitor,
            on_stop_monitor=self._on_stop_current_monitor,
            on_toggle_live_preview=self._on_toggle_live_preview,
            on_assignment_changed=self._on_assignment_edited,
            on_copy_cli=self._on_copy_cli,
        )
        body_box.append(self._preview_pane)

        root_box.append(body_box)
        toolbar_view.set_content(root_box)
        self._toast_overlay.set_child(toolbar_view)
        self.set_content(self._toast_overlay)

        self.connect("close-request", self._on_close_request)
        self.connect("notify::is-active", self._on_window_active_changed)

        # Listen for live monitor connect/disconnect/wake events from GDK4
        display = Gdk.Display.get_default()
        if display is not None:
            self._gdk_monitors_model = display.get_monitors()
            self._gdk_monitors_handler_id = self._gdk_monitors_model.connect(
                "items-changed", self._on_gdk_monitors_changed
            )

        # Initial async load so the window appears immediately without blocking on subprocesses/ffprobe
        self._refresh_monitors(notify=False)
        self._reload_wallpapers()

        # Poll running state every 2 seconds to stay synced with external stops / preview close
        self._poll_timer_id = GLib.timeout_add_seconds(2, self._on_poll_status)

    def _toast(self, message: str, timeout: int = 3) -> None:
        toast = Adw.Toast(title=message)
        toast.set_timeout(timeout)
        self._toast_overlay.add_toast(toast)

    def _schedule_save(self) -> None:
        if self._save_timer_id:
            GLib.source_remove(self._save_timer_id)
        self._save_timer_id = GLib.timeout_add(300, self._flush_save)

    def _flush_save(self) -> bool:
        self._save_timer_id = 0
        try:
            save_config(self._cfg)
        except Exception:
            pass
        return False

    def _get_monitor_info(self, name: str) -> MonitorInfo | None:
        return next((m for m in self._monitors if m.name == name), None)

    def _get_existing_assignment(self, monitor_name: str) -> MonitorAssignment | None:
        cfg_key = self._monitor_config_keys.get(monitor_name, monitor_name)
        return self._cfg.monitors.get(cfg_key)

    def _get_assignment(self, monitor_name: str) -> MonitorAssignment:
        cfg_key = self._monitor_config_keys.get(monitor_name, monitor_name)
        if cfg_key not in self._cfg.monitors:
            # Default secondary monitors to silent to avoid overlapping audio
            mon = self._get_monitor_info(monitor_name)
            is_secondary = mon is not None and not mon.primary and len(self._monitors) > 1
            self._cfg.monitors[cfg_key] = MonitorAssignment(
                silent=is_secondary,
                monitor_make=mon.make if mon else "",
                monitor_model=mon.model if mon else "",
                monitor_serial=mon.serial if mon else "",
            )
        return self._cfg.monitors[cfg_key]

    def _set_engine_busy(self, delta: int) -> None:
        self._busy_ops = max(0, self._busy_ops + delta)
        busy = self._busy_ops > 0
        self._apply_all_btn.set_sensitive(not busy)
        self._apply_same_btn.set_sensitive(not busy)
        self._stop_all_btn.set_sensitive((not busy) and self._engine.any_running(refresh=False))
        self._preview_pane.set_busy(busy)

    def _run_engine_async(
        self,
        worker: Callable[[], tuple[bool, str] | None],
        on_done: Callable[[tuple[bool, str] | None], None] | None = None,
    ) -> None:
        self._set_engine_busy(+1)

        def _task() -> None:
            result: tuple[bool, str] | None = None
            try:
                result = worker()
            except Exception as exc:
                result = (False, f"執行失敗：{exc}")

            def _finish() -> bool:
                if self._closed:
                    return False
                self._set_engine_busy(-1)
                if on_done is not None:
                    on_done(result)
                self._sync_visual_states()
                self._sync_inspector()
                return False

            GLib.idle_add(_finish)

        self._engine_executor.submit(_task)

    def _on_window_active_changed(self, _win: Gtk.Window, _pspec: object) -> None:
        self._preview_pane.set_paused(not self.is_active())

    def _on_gdk_monitors_changed(self, _model: object, _pos: int, _removed: int, _added: int) -> None:
        if self._closed:
            return
        if self._hotplug_timer_id:
            GLib.source_remove(self._hotplug_timer_id)
        self._hotplug_timer_id = GLib.timeout_add(500, self._flush_hotplug_refresh)

    def _flush_hotplug_refresh(self) -> bool:
        self._hotplug_timer_id = 0
        if not self._closed:
            self._refresh_monitors(notify=False)
        return False

    def _refresh_monitors(self, notify: bool = False) -> None:
        self._mon_gen += 1
        gen = self._mon_gen
        self._refresh_mon_btn.set_sensitive(False)

        def _worker() -> None:
            # Query compositor IPC / xrandr / DRM sysfs off the GTK main thread
            detected = detect_monitors(allow_gdk=False)

            def _apply() -> bool:
                if self._closed or gen != self._mon_gen:
                    return False
                self._refresh_mon_btn.set_sensitive(True)
                # If non-GDK detectors only returned the dummy fallback, try GDK on the main thread
                monitors = detected
                if len(monitors) == 1 and monitors[0].name == "DP-1" and not monitors[0].hardware_id:
                    gdk_mons = detect_monitors_gdk()
                    if gdk_mons:
                        monitors = gdk_mons
                self._apply_detected_monitors(monitors, notify=notify)
                return False

            GLib.idle_add(_apply)

        self._io_executor.submit(_worker)

    def _apply_detected_monitors(self, monitors: list[MonitorInfo], *, notify: bool) -> None:
        self._monitors = monitors
        self._monitor_config_keys, meta_dirty = resolve_monitor_keys(
            self._cfg, self._monitors, create_missing=True
        )
        if meta_dirty:
            self._schedule_save()

        prev_selected = self._selected_monitor
        names = [m.name for m in self._monitors]
        if self._selected_monitor not in names and self._monitors:
            prim = next((m.name for m in self._monitors if m.primary), self._monitors[0].name)
            self._selected_monitor = prim

        # If monitors finished loading after wallpapers on startup, sync grid selection to target monitor
        if not prev_selected and self._selected_monitor and self._wp_by_path:
            assign = self._get_existing_assignment(self._selected_monitor)
            running_wp = self._engine.get_running_wallpaper(self._selected_monitor, refresh=True)
            wp_path = running_wp or (assign.wallpaper_path if assign else "")
            if wp_path and wp_path in self._wp_by_path:
                self._selected_wp = self._wp_by_path[wp_path]
                self._grid.select_path(wp_path)

        self._monitor_map.set_monitors(self._monitors, self._selected_monitor)
        session_lbl = "Wayland" if detect_session_type() == "wayland" else "X11"
        desc_parts = [f"{m.name} {m.resolution_label}({m.orientation_label})" for m in self._monitors]
        self._mon_summary_lbl.set_label(
            f"{session_lbl} · 偵測到 {len(self._monitors)} 個螢幕\n" + " · ".join(desc_parts)
        )
        self._sync_visual_states()
        self._sync_inspector()
        if notify:
            self._toast(f"已重新偵測到 {len(self._monitors)} 個螢幕 ({session_lbl})")

    def _reload_wallpapers(self) -> None:
        self._scan_gen += 1
        gen = self._scan_gen
        dirs = list(self._cfg.settings.wallpaper_dirs)
        self._count_lbl.set_label("掃描桌布中…")

        def _worker() -> None:
            items = scan_wallpapers(dirs)

            def _apply() -> bool:
                if self._closed or gen != self._scan_gen:
                    return False
                self._wallpapers = items
                self._wp_by_path = {w.path: w for w in self._wallpapers}
                self._grid.set_wallpapers(self._wallpapers)
                self._count_lbl.set_label(f"共 {len(self._wallpapers)} 張桌布")

                # Restore selection: prefer currently assigned wallpaper on selected monitor, else first item
                assign = self._get_assignment(self._selected_monitor) if self._selected_monitor else None
                target_path = ""
                if assign and assign.wallpaper_path in self._wp_by_path:
                    target_path = assign.wallpaper_path
                elif self._selected_wp and self._selected_wp.path in self._wp_by_path:
                    target_path = self._selected_wp.path
                elif self._wallpapers:
                    target_path = self._wallpapers[0].path

                if target_path:
                    self._selected_wp = self._wp_by_path[target_path]
                    self._grid.select_path(target_path)
                else:
                    self._selected_wp = None

                self._sync_visual_states()
                self._sync_inspector()
                return False

            GLib.idle_add(_apply)

        self._io_executor.submit(_worker)

    def _sync_visual_states(self) -> None:
        self._engine.refresh_running_state()
        assigned_previews: dict[str, str] = {}
        assigned_titles: dict[str, str] = {}
        running_monitors: set[str] = set()
        path_to_monitors: dict[str, list[tuple[str, bool]]] = {}

        for mon in self._monitors:
            is_run = self._engine.is_monitor_running(mon.name, refresh=False)
            if is_run:
                running_monitors.add(mon.name)
            running_wp = self._engine.get_running_wallpaper(mon.name, refresh=False) if is_run else ""
            assign = self._get_existing_assignment(mon.name)
            wp_path = running_wp or (assign.wallpaper_path if assign else "")

            if wp_path:
                item = self._wp_by_path.get(wp_path)
                if item:
                    assigned_previews[mon.name] = item.preview_path
                    assigned_titles[mon.name] = item.title
                else:
                    assigned_titles[mon.name] = Path(wp_path).name
                path_to_monitors.setdefault(wp_path, []).append((mon.name, is_run))

        self._monitor_map.set_monitor_states(assigned_previews, assigned_titles, running_monitors)
        self._grid.update_badges(path_to_monitors)
        self._stop_all_btn.set_sensitive(self._busy_ops == 0 and self._engine.any_running(refresh=False))

    def _sync_inspector(self) -> None:
        mon = self._get_monitor_info(self._selected_monitor)
        assign = self._get_assignment(self._selected_monitor) if self._selected_monitor else None
        is_run = (
            self._engine.is_monitor_running(self._selected_monitor, refresh=False)
            if self._selected_monitor
            else False
        )
        self._preview_pane.set_context(
            item=self._selected_wp,
            monitor=mon,
            assignment=assign,
            monitor_running=is_run,
            preview_running=self._engine.is_preview_running(),
        )

    def _on_poll_status(self) -> bool:
        if self._closed or self._busy_ops > 0:
            return not self._closed
        self._sync_visual_states()
        is_run = (
            self._engine.is_monitor_running(self._selected_monitor, refresh=False)
            if self._selected_monitor
            else False
        )
        self._preview_pane.set_running_states(is_run, self._engine.is_preview_running())
        return True

    def _on_monitor_selected(self, monitor_name: str) -> None:
        self._selected_monitor = monitor_name
        assign = self._get_assignment(monitor_name)
        running_wp = self._engine.get_running_wallpaper(monitor_name, refresh=False)
        wp_path = running_wp or assign.wallpaper_path
        if wp_path and wp_path in self._wp_by_path:
            self._selected_wp = self._wp_by_path[wp_path]
            self._grid.select_path(wp_path)
        self._sync_inspector()

    def _on_wallpaper_selected(self, item: WallpaperItem) -> None:
        self._selected_wp = item
        self._sync_inspector()

    def _on_wallpaper_activated(self, item: WallpaperItem) -> None:
        self._selected_wp = item
        self._on_apply_current_monitor()

    def _on_search_changed(self, entry: Gtk.SearchEntry) -> None:
        text = entry.get_text()
        if self._search_timer_id:
            GLib.source_remove(self._search_timer_id)

        def _apply() -> bool:
            self._search_timer_id = 0
            if not self._closed:
                self._grid.set_filter(search_text=text)
            return False

        self._search_timer_id = GLib.timeout_add(120, _apply)

    def _on_filter_toggled(self, btn: Gtk.ToggleButton, key: str) -> None:
        if btn.get_active():
            self._grid.set_filter(type_filter=key)

    def _on_assignment_edited(self) -> None:
        self._schedule_save()

    def _on_apply_current_monitor(self) -> None:
        if not self._selected_monitor or self._selected_wp is None:
            return
        mon_name = self._selected_monitor
        assign = self._get_assignment(mon_name)
        assign.wallpaper_path = self._selected_wp.path
        save_config(self._cfg)

        assign_snap = copy.deepcopy(assign)
        settings_snap = copy.deepcopy(self._cfg.settings)
        live_all_snap = {mon.name: copy.deepcopy(self._get_assignment(mon.name)) for mon in self._monitors}

        self._run_engine_async(
            lambda: self._engine.apply_monitor(
                mon_name,
                assign_snap,
                settings_snap,
                all_assignments=live_all_snap,
            ),
            on_done=lambda res: self._toast(res[1], timeout=4 if not res[0] else 2) if res else None,
        )

    def _on_apply_all(self, _btn: Gtk.Button | None = None) -> None:
        # Build active monitor assignments keyed by current session's live connector names
        active: dict[str, MonitorAssignment] = {}
        for mon in self._monitors:
            assign = self._get_existing_assignment(mon.name)
            if assign and assign.wallpaper_path:
                active[mon.name] = assign
        if not active and self._selected_monitor and self._selected_wp:
            assign = self._get_assignment(self._selected_monitor)
            assign.wallpaper_path = self._selected_wp.path
            active = {self._selected_monitor: assign}
        save_config(self._cfg)

        active_snap = {k: copy.deepcopy(v) for k, v in active.items()}
        settings_snap = copy.deepcopy(self._cfg.settings)

        self._run_engine_async(
            lambda: self._engine.apply_all(active_snap, settings_snap),
            on_done=lambda res: self._toast(res[1], timeout=4 if not res[0] else 2) if res else None,
        )

    def _on_apply_selected_to_all(self, _btn: Gtk.Button) -> None:
        if self._selected_wp is None:
            self._toast("請先選擇一張桌布")
            return
        for mon in self._monitors:
            assign = self._get_assignment(mon.name)
            assign.wallpaper_path = self._selected_wp.path
        save_config(self._cfg)
        self._on_apply_all()

    def _on_stop_current_monitor(self) -> None:
        if not self._selected_monitor:
            return
        mon_name = self._selected_monitor
        self._run_engine_async(
            lambda: (self._engine.stop_monitor(mon_name), (True, f"已停止 {mon_name} 的桌布"))[1],
            on_done=lambda res: self._toast(res[1]) if res else None,
        )

    def _on_stop_all(self, _btn: Gtk.Button) -> None:
        self._run_engine_async(
            lambda: (self._engine.stop_all(), (True, "已停止全部桌布"))[1],
            on_done=lambda res: self._toast(res[1]) if res else None,
        )

    def _on_toggle_live_preview(self) -> None:
        if self._engine.is_preview_running():
            self._run_engine_async(
                lambda: (self._engine.stop_live_preview(), (True, "已關閉即時預覽視窗"))[1],
                on_done=lambda res: self._toast(res[1]) if res else None,
            )
            return

        if self._selected_wp is None:
            return
        wp_path = self._selected_wp.path
        mon = self._get_monitor_info(self._selected_monitor)
        assign = self._get_assignment(self._selected_monitor) if self._selected_monitor else None
        assign_snap = copy.deepcopy(assign) if assign is not None else None
        settings_snap = copy.deepcopy(self._cfg.settings)
        portrait = mon.is_portrait if mon else False

        self._run_engine_async(
            lambda: self._engine.start_live_preview(
                wp_path,
                settings_snap,
                assignment=assign_snap,
                portrait=portrait,
            ),
            on_done=lambda res: self._toast(res[1], timeout=4 if not res[0] else 3) if res else None,
        )

    def _on_copy_cli(self) -> None:
        label, snippet = get_autostart_snippet()
        clipboard = Gdk.Display.get_default().get_clipboard()
        clipboard.set(snippet)
        self._toast(f"已複製 {label} 開機還原指令：{snippet}")

    def _on_open_settings(self, _btn: Gtk.Button) -> None:
        def _changed(paths_changed: bool) -> None:
            self._apply_color_scheme()
            self._schedule_save()
            if paths_changed:
                self._reload_wallpapers()

        dlg = SettingsDialog(self, self._cfg.settings, on_changed=_changed)
        dlg.present(self)

    def _apply_color_scheme(self) -> None:
        sm = Adw.StyleManager.get_default()
        mode = self._cfg.settings.color_scheme
        if mode == "light":
            sm.set_color_scheme(Adw.ColorScheme.FORCE_LIGHT)
        elif mode == "system":
            sm.set_color_scheme(Adw.ColorScheme.DEFAULT)
        else:
            sm.set_color_scheme(Adw.ColorScheme.FORCE_DARK)

    def _on_close_request(self, _win: Gtk.Window) -> bool:
        self._closed = True
        if self._gdk_monitors_model is not None and self._gdk_monitors_handler_id:
            self._gdk_monitors_model.disconnect(self._gdk_monitors_handler_id)
            self._gdk_monitors_handler_id = 0
        for attr in ("_poll_timer_id", "_save_timer_id", "_search_timer_id", "_hotplug_timer_id"):
            tid = getattr(self, attr)
            if tid:
                GLib.source_remove(tid)
                setattr(self, attr, 0)
        save_config(self._cfg)
        self._preview_pane.shutdown()
        self._monitor_map.shutdown()
        self._grid.shutdown()
        self._engine.stop_live_preview()
        self._io_executor.shutdown(wait=False, cancel_futures=True)
        self._engine_executor.shutdown(wait=False, cancel_futures=False)
        return False


class WallpaperApp(Adw.Application):
    def __init__(self) -> None:
        super().__init__(application_id=APP_ID)
        self._cfg = load_config()
        self._win: MainWindow | None = None

    def do_startup(self) -> None:
        Adw.Application.do_startup(self)
        sm = Adw.StyleManager.get_default()
        mode = self._cfg.settings.color_scheme
        if mode == "light":
            sm.set_color_scheme(Adw.ColorScheme.FORCE_LIGHT)
        elif mode == "system":
            sm.set_color_scheme(Adw.ColorScheme.DEFAULT)
        else:
            sm.set_color_scheme(Adw.ColorScheme.FORCE_DARK)

        provider = Gtk.CssProvider()
        provider.load_from_string(APP_CSS)
        display = Gdk.Display.get_default()
        if display is not None:
            Gtk.StyleContext.add_provider_for_display(
                display, provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
            )

    def do_activate(self) -> None:
        if self._win is None:
            self._win = MainWindow(self, self._cfg)
        self._win.present()


def main(argv: list[str] | None = None) -> int:
    os.environ["XDG_SESSION_TYPE"] = detect_session_type()
    app = WallpaperApp()
    return app.run(sys.argv if argv is None else argv)


if __name__ == "__main__":
    raise SystemExit(main())
