from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from typing import Callable

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
gi.require_version("Gdk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
gi.require_version("Pango", "1.0")
from gi.repository import Adw, Gdk, GdkPixbuf, GLib, Gtk, Pango

from config import get_autostart_snippet
from models import MonitorAssignment, MonitorInfo, WallpaperItem, WallpaperProperty
from widgets import pixbuf_to_texture


def _esc(text: str) -> str:
    return GLib.markup_escape_text(str(text), -1)

SCALING_OPTIONS = [
    ("fill", "填滿 (fill)"),
    ("fit", "符合比例 (fit)"),
    ("stretch", "延展 (stretch)"),
    ("default", "原始預設 (default)"),
]


def _parse_color_str(color_str: str) -> Gdk.RGBA:
    rgba = Gdk.RGBA()
    rgba.red, rgba.green, rgba.blue, rgba.alpha = 1.0, 1.0, 1.0, 1.0
    parts = str(color_str or "").strip().split()
    if len(parts) >= 3:
        try:
            r, g, b = float(parts[0]), float(parts[1]), float(parts[2])
            if r > 1.0 or g > 1.0 or b > 1.0:
                r, g, b = r / 255.0, g / 255.0, b / 255.0
            rgba.red = max(0.0, min(1.0, r))
            rgba.green = max(0.0, min(1.0, g))
            rgba.blue = max(0.0, min(1.0, b))
        except ValueError:
            pass
    return rgba


class PreviewPane(Gtk.Box):
    """Right-side inspector: animated GIF/JPG preview, live window preview, per-monitor opts, properties."""

    def __init__(
        self,
        on_apply_monitor: Callable[[], None],
        on_stop_monitor: Callable[[], None],
        on_toggle_live_preview: Callable[[], None],
        on_assignment_changed: Callable[[], None],
        on_copy_cli: Callable[[], None],
    ) -> None:
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.set_size_request(380, -1)
        self.set_hexpand(False)
        self.set_halign(Gtk.Align.END)
        self.add_css_class("inspector-pane")

        self._on_apply_monitor = on_apply_monitor
        self._on_stop_monitor = on_stop_monitor
        self._on_toggle_live_preview = on_toggle_live_preview
        self._on_assignment_changed = on_assignment_changed
        self._on_copy_cli = on_copy_cli

        self._current_item: WallpaperItem | None = None
        self._current_monitor: MonitorInfo | None = None
        self._current_assignment: MonitorAssignment | None = None
        self._updating_ui = False

        # GIF animation & async media loading state
        self._anim: GdkPixbuf.PixbufAnimation | None = None
        self._anim_iter: GdkPixbuf.PixbufAnimationIter | None = None
        self._anim_timer_id: int = 0
        self._anim_paused: bool = False
        self._media_gen: int = 0
        self._media_executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix="wp-preview")
        self._closed: bool = False
        self._busy: bool = False
        self._monitor_running: bool = False
        self._preview_running: bool = False

        self._stack = Gtk.Stack()
        self._stack.set_vexpand(True)

        # Empty state
        empty = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        empty.set_valign(Gtk.Align.CENTER)
        empty.set_halign(Gtk.Align.CENTER)
        empty.set_margin_start(24)
        empty.set_margin_end(24)
        el1 = Gtk.Label(label="選擇一張桌布")
        el1.add_css_class("title-3")
        el2 = Gtk.Label(label="點擊左側清單中的桌布可在此預覽效果與調整參數，雙擊可直接套用。")
        el2.set_wrap(True)
        el2.set_justify(Gtk.Justification.CENTER)
        el2.add_css_class("dim-label")
        empty.append(el1)
        empty.append(el2)
        self._stack.add_named(empty, "empty")

        # Main scrollable inspector body
        scrolled = Gtk.ScrolledWindow()
        scrolled.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scrolled.set_vexpand(True)
        scrolled.set_hexpand(False)
        scrolled.set_min_content_width(380)
        scrolled.set_max_content_width(380)

        clamp = Adw.Clamp()
        clamp.set_maximum_size(380)
        clamp.set_tightening_threshold(380)

        content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        content.set_margin_top(14)
        content.set_margin_bottom(18)
        content.set_margin_start(14)
        content.set_margin_end(14)

        # Target monitor banner
        self._target_lbl = Gtk.Label(label="")
        self._target_lbl.set_xalign(0.0)
        self._target_lbl.add_css_class("inspector-target")
        content.append(self._target_lbl)

        # Large animated preview frame (crisp 16:9 inside 352px column)
        preview_overlay = Gtk.Overlay()
        preview_overlay.add_css_class("preview-frame")
        preview_overlay.set_overflow(Gtk.Overflow.HIDDEN)
        preview_overlay.set_size_request(352, 198)
        preview_overlay.set_halign(Gtk.Align.CENTER)

        self._picture = Gtk.Picture()
        self._picture.set_content_fit(Gtk.ContentFit.COVER)
        self._picture.set_can_shrink(True)
        self._picture.set_size_request(352, 198)
        preview_overlay.set_child(self._picture)

        self._preview_tag = Gtk.Label(label="")
        self._preview_tag.set_halign(Gtk.Align.END)
        self._preview_tag.set_valign(Gtk.Align.END)
        self._preview_tag.set_margin_bottom(8)
        self._preview_tag.set_margin_end(8)
        self._preview_tag.add_css_class("wp-badge")
        self._preview_tag.add_css_class("wp-badge-gif")
        preview_overlay.add_overlay(self._preview_tag)
        content.append(preview_overlay)

        # Title + meta
        meta_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self._title_lbl = Gtk.Label(label="")
        self._title_lbl.set_xalign(0.0)
        self._title_lbl.set_wrap(True)
        self._title_lbl.add_css_class("title-4")
        meta_box.append(self._title_lbl)

        self._sub_lbl = Gtk.Label(label="")
        self._sub_lbl.set_xalign(0.0)
        self._sub_lbl.set_wrap(True)
        self._sub_lbl.set_selectable(True)
        self._sub_lbl.add_css_class("caption")
        self._sub_lbl.add_css_class("dim-label")
        meta_box.append(self._sub_lbl)

        # Native resolution & target monitor compatibility box
        self._res_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=3)
        self._res_box.add_css_class("res-info-box")
        self._res_box.set_margin_top(4)

        self._res_lbl = Gtk.Label(label="")
        self._res_lbl.set_xalign(0.0)
        self._res_lbl.set_wrap(True)
        self._res_lbl.add_css_class("caption")
        self._res_lbl.add_css_class("res-info-main")
        self._res_box.append(self._res_lbl)

        self._fit_lbl = Gtk.Label(label="")
        self._fit_lbl.set_xalign(0.0)
        self._fit_lbl.set_wrap(True)
        self._fit_lbl.add_css_class("caption")
        self._res_box.append(self._fit_lbl)
        meta_box.append(self._res_box)
        content.append(meta_box)

        # Primary action buttons
        self._apply_btn = Gtk.Button(label="套用桌布")
        self._apply_btn.add_css_class("suggested-action")
        self._apply_btn.add_css_class("pill")
        self._apply_btn.connect("clicked", lambda *_: self._on_apply_monitor())
        content.append(self._apply_btn)

        sec_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        sec_row.set_homogeneous(True)

        self._live_btn = Gtk.Button(label="即時視窗預覽")
        self._live_btn.connect("clicked", lambda *_: self._on_toggle_live_preview())
        sec_row.append(self._live_btn)

        self._stop_btn = Gtk.Button(label="停止此螢幕")
        self._stop_btn.add_css_class("destructive-action")
        self._stop_btn.connect("clicked", lambda *_: self._on_stop_monitor())
        sec_row.append(self._stop_btn)
        content.append(sec_row)

        # Per-monitor settings group
        mon_group = Adw.PreferencesGroup(title="螢幕播放設定")

        # Scaling combo row
        self._scaling_row = Adw.ComboRow(title="縮放模式")
        self._scaling_row.set_model(Gtk.StringList.new([lbl for _, lbl in SCALING_OPTIONS]))
        self._scaling_row.connect("notify::selected", self._on_scaling_changed)
        mon_group.add(self._scaling_row)

        # FPS spin row
        self._fps_row = Adw.SpinRow.new_with_range(15, 144, 5)
        self._fps_row.set_title("幀率上限 (FPS)")
        self._fps_row.set_value(30)
        self._fps_row.connect("notify::value", self._on_fps_changed)
        mon_group.add(self._fps_row)

        # Silent switch row
        self._silent_row = Adw.SwitchRow(title="靜音")
        self._silent_row.connect("notify::active", self._on_silent_changed)
        mon_group.add(self._silent_row)

        # Volume row
        vol_row = Adw.ActionRow(title="音量")
        self._vol_scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 128, 1)
        self._vol_scale.set_size_request(148, -1)
        self._vol_scale.set_draw_value(True)
        self._vol_scale.set_value_pos(Gtk.PositionType.LEFT)
        self._vol_scale.set_digits(0)
        self._vol_scale.set_valign(Gtk.Align.CENTER)
        self._vol_scale.connect("value-changed", self._on_volume_changed)
        vol_row.add_suffix(self._vol_scale)
        self._vol_row = vol_row
        mon_group.add(vol_row)

        content.append(mon_group)

        # Wallpaper properties (from project.json)
        self._props_group = Adw.PreferencesGroup(title="桌布自訂屬性")
        self._reset_props_btn = Gtk.Button(label="重設預設")
        self._reset_props_btn.add_css_class("flat")
        self._reset_props_btn.connect("clicked", self._on_reset_props)
        self._props_group.set_header_suffix(self._reset_props_btn)

        self._props_expander = Adw.ExpanderRow(title="屬性參數", subtitle="套用時生效")
        self._props_expander.set_expanded(False)
        self._props_group.add(self._props_expander)
        self._props_rows: list[Gtk.Widget] = []
        content.append(self._props_group)

        # Subtle footer: copy session-appropriate autostart restore command
        comp_label, _ = get_autostart_snippet()
        cli_btn = Gtk.Button(label=f"複製開機自動還原指令 ({comp_label})")
        cli_btn.set_tooltip_text(
            "複製類似 nitrogen --restore 的指令，加入視窗管理員／桌面設定即可每次開機自動套用最新桌布組合"
        )
        cli_btn.add_css_class("flat")
        cli_btn.connect("clicked", lambda *_: self._on_copy_cli())
        content.append(cli_btn)

        clamp.set_child(content)
        scrolled.set_child(clamp)
        self._stack.add_named(scrolled, "inspector")
        self._stack.set_visible_child_name("empty")
        self.append(self._stack)

    def stop_animation(self) -> None:
        if self._anim_timer_id:
            GLib.source_remove(self._anim_timer_id)
            self._anim_timer_id = 0
        self._anim = None
        self._anim_iter = None

    def set_paused(self, paused: bool) -> None:
        """Pause GIF decoding/ticks while the window is unfocused or hidden."""
        if self._anim_paused == paused:
            return
        self._anim_paused = paused
        if paused:
            if self._anim_timer_id:
                GLib.source_remove(self._anim_timer_id)
                self._anim_timer_id = 0
        elif self._anim_iter is not None and self._anim_timer_id == 0:
            self._anim_timer_id = GLib.timeout_add(33, self._tick_gif)

    def shutdown(self) -> None:
        self._closed = True
        self._media_gen += 1
        self.stop_animation()
        self._media_executor.shutdown(wait=False, cancel_futures=True)

    def _start_preview_media(self, item: WallpaperItem) -> None:
        self.stop_animation()
        self._media_gen += 1
        gen = self._media_gen

        if not item.preview_path:
            self._picture.set_paintable(None)
            self._preview_tag.set_visible(False)
            return

        preview_path = item.preview_path
        is_gif = item.is_gif_preview
        self._preview_tag.set_label("載入預覽中…")
        self._preview_tag.set_visible(True)

        def _worker() -> None:
            if self._closed or gen != self._media_gen:
                return
            anim: GdkPixbuf.PixbufAnimation | None = None
            static_pb: GdkPixbuf.Pixbuf | None = None
            if is_gif:
                try:
                    loaded = GdkPixbuf.PixbufAnimation.new_from_file(preview_path)
                    if loaded is not None and not loaded.is_static_image():
                        anim = loaded
                    elif loaded is not None:
                        static_pb = loaded.get_static_image()
                except Exception:
                    anim = None
            if anim is None and static_pb is None:
                try:
                    static_pb = GdkPixbuf.Pixbuf.new_from_file(preview_path)
                except Exception:
                    static_pb = None

            if self._closed or gen != self._media_gen:
                return

            def _apply() -> bool:
                if self._closed or gen != self._media_gen:
                    return False
                if anim is not None:
                    self._anim = anim
                    self._anim_iter = anim.get_iter(None)
                    self._preview_tag.set_label("GIF 動態預覽")
                    self._preview_tag.set_visible(True)
                    pb = self._anim_iter.get_pixbuf()
                    if pb is not None:
                        self._picture.set_paintable(pixbuf_to_texture(pb))
                    if not self._anim_paused:
                        delay = self._anim_iter.get_delay_time()
                        if delay >= 0:
                            self._anim_timer_id = GLib.timeout_add(max(33, min(delay, 1000)), self._tick_gif)
                    return False

                if static_pb is not None:
                    self._picture.set_paintable(pixbuf_to_texture(static_pb))
                else:
                    self._picture.set_paintable(None)
                self._preview_tag.set_label("靜態縮圖")
                self._preview_tag.set_visible(True)
                return False

            GLib.idle_add(_apply)

        self._media_executor.submit(_worker)

    def _tick_gif(self) -> bool:
        self._anim_timer_id = 0
        if self._anim_iter is None or self._anim_paused or self._closed:
            return False
        self._anim_iter.advance(None)
        pb = self._anim_iter.get_pixbuf()
        if pb is not None:
            self._picture.set_paintable(pixbuf_to_texture(pb))
        delay = self._anim_iter.get_delay_time()
        if delay < 0:
            return False
        delay = max(33, min(delay, 1000))
        self._anim_timer_id = GLib.timeout_add(delay, self._tick_gif)
        return False

    def set_context(
        self,
        item: WallpaperItem | None,
        monitor: MonitorInfo | None,
        assignment: MonitorAssignment | None,
        monitor_running: bool,
        preview_running: bool,
    ) -> None:
        same_item = (
            self._current_item is not None and item is not None and self._current_item.path == item.path
        )
        self._current_item = item
        self._current_monitor = monitor
        self._current_assignment = assignment

        if item is None:
            self.stop_animation()
            self._stack.set_visible_child_name("empty")
            return

        self._stack.set_visible_child_name("inspector")
        if not same_item:
            self._start_preview_media(item)

        if monitor:
            model_part = f" · {monitor.model_label}" if monitor.model_label else ""
            self._target_lbl.set_label(
                f"目標螢幕：{monitor.name}{model_part} ({monitor.resolution_label} · {monitor.orientation_label})"
            )
            self._apply_btn.set_label(f"套用到 {monitor.name}")
        else:
            self._target_lbl.set_label("目標螢幕：未偵測")
            self._apply_btn.set_label("套用桌布")

        self._title_lbl.set_label(item.title)
        tags_str = (" · " + ", ".join(item.tags[:3])) if item.tags else ""
        audio_str = " · 音頻回應" if item.supports_audio else ""
        self._sub_lbl.set_label(f"{item.wp_type.upper()} · ID {item.folder_name}{audio_str}{tags_str}")

        res_prefix = "" if item.is_dynamic_resolution else "原始解析度："
        self._res_lbl.set_label(f"{res_prefix}{item.resolution_summary}")

        fit_cls, fit_msg = item.monitor_fit_info(monitor)
        for cls in ("res-fit-good", "res-fit-info", "res-fit-warn"):
            self._fit_lbl.remove_css_class(cls)
        if fit_msg:
            self._fit_lbl.add_css_class(fit_cls)
            self._fit_lbl.set_label(fit_msg)
            self._fit_lbl.set_visible(True)
        else:
            self._fit_lbl.set_visible(False)

        self.set_running_states(monitor_running, preview_running)
        self._sync_assignment_controls()
        self._rebuild_properties(item, assignment)

    def set_busy(self, busy: bool) -> None:
        self._busy = busy
        self._apply_btn.set_sensitive(not busy)
        self._stop_btn.set_sensitive((not busy) and self._monitor_running)
        self._live_btn.set_sensitive(not busy)

    def set_running_states(self, monitor_running: bool, preview_running: bool) -> None:
        self._monitor_running = monitor_running
        self._preview_running = preview_running
        self._stop_btn.set_sensitive((not self._busy) and monitor_running)
        self._live_btn.set_label("關閉預覽視窗" if preview_running else "即時視窗預覽")

    def _sync_assignment_controls(self) -> None:
        assign = self._current_assignment
        if assign is None:
            return
        self._updating_ui = True
        try:
            scale_idx = next((i for i, (k, _) in enumerate(SCALING_OPTIONS) if k == assign.scaling), 0)
            self._scaling_row.set_selected(scale_idx)
            self._fps_row.set_value(assign.fps)
            self._silent_row.set_active(assign.silent)
            self._vol_scale.set_value(assign.volume)
            self._vol_row.set_sensitive(not assign.silent)
        finally:
            self._updating_ui = False

    def _rebuild_properties(
        self,
        item: WallpaperItem,
        assignment: MonitorAssignment | None,
    ) -> None:
        for row in self._props_rows:
            self._props_expander.remove(row)
        self._props_rows.clear()

        if not item.properties:
            self._props_group.set_visible(False)
            return

        self._props_group.set_visible(True)
        overrides = assignment.get_overrides_for(item.path) if assignment else {}
        self._props_expander.set_title(f"共 {len(item.properties)} 項可調參數")
        self._props_expander.set_subtitle(
            f"已修改 {len(overrides)} 項" if overrides else "展開調整，套用後生效"
        )

        for prop in item.properties:
            row = self._make_property_row(prop, item.path, overrides.get(prop.key))
            if row is not None:
                self._props_expander.add_row(row)
                self._props_rows.append(row)

    def _make_property_row(
        self,
        prop: WallpaperProperty,
        wp_path: str,
        override_val: str | None,
    ) -> Gtk.Widget | None:
        safe_title = _esc(prop.label)
        if prop.prop_type == "bool":
            row = Adw.SwitchRow(title=safe_title)
            active = (
                override_val in ("1", "true", "True")
                if override_val is not None
                else bool(prop.default_value)
            )
            row.set_active(active)

            def _cb(sw: Adw.SwitchRow, _pspec: object, key: str = prop.key) -> None:
                if self._updating_ui or self._current_assignment is None:
                    return
                self._current_assignment.set_override(wp_path, key, "1" if sw.get_active() else "0")
                self._on_assignment_changed()

            row.connect("notify::active", _cb)
            return row

        if prop.prop_type == "slider":
            row = Adw.ActionRow(title=safe_title)
            scale = Gtk.Scale.new_with_range(
                Gtk.Orientation.HORIZONTAL, prop.min_val, prop.max_val, prop.step
            )
            scale.set_size_request(132, -1)
            scale.set_draw_value(True)
            scale.set_value_pos(Gtk.PositionType.LEFT)
            scale.set_digits(2 if prop.fraction else 0)
            scale.set_valign(Gtk.Align.CENTER)
            try:
                cur = float(override_val) if override_val is not None else float(prop.default_value)
            except ValueError:
                cur = float(prop.default_value)
            scale.set_value(cur)

            def _cb(sc: Gtk.Scale, key: str = prop.key, frac: bool = prop.fraction) -> None:
                if self._updating_ui or self._current_assignment is None:
                    return
                v = sc.get_value()
                sval = f"{v:.3f}".rstrip("0").rstrip(".") if frac else str(int(round(v)))
                self._current_assignment.set_override(wp_path, key, sval)
                self._on_assignment_changed()

            scale.connect("value-changed", _cb)
            row.add_suffix(scale)
            return row

        if prop.prop_type == "combo":
            row = Adw.ComboRow(title=safe_title)
            row.set_model(Gtk.StringList.new([lbl for _, lbl in prop.options]))
            cur = override_val if override_val is not None else str(prop.default_value)
            idx = next((i for i, (ov, _) in enumerate(prop.options) if ov == cur), 0)
            row.set_selected(idx)

            def _cb(
                cb: Adw.ComboRow,
                _pspec: object,
                key: str = prop.key,
                opts: list[tuple[str, str]] = prop.options,
            ) -> None:
                if self._updating_ui or self._current_assignment is None:
                    return
                sel = cb.get_selected()
                if 0 <= sel < len(opts):
                    self._current_assignment.set_override(wp_path, key, opts[sel][0])
                    self._on_assignment_changed()

            row.connect("notify::selected", _cb)
            return row

        if prop.prop_type == "color":
            row = Adw.ActionRow(title=safe_title)
            color_btn = Gtk.ColorDialogButton(dialog=Gtk.ColorDialog())
            color_btn.set_valign(Gtk.Align.CENTER)
            cur = override_val if override_val is not None else str(prop.default_value)
            color_btn.set_rgba(_parse_color_str(cur))

            def _cb(btn: Gtk.ColorDialogButton, _pspec: object, key: str = prop.key) -> None:
                if self._updating_ui or self._current_assignment is None:
                    return
                c = btn.get_rgba()
                self._current_assignment.set_override(
                    wp_path, key, f"{c.red:.4f} {c.green:.4f} {c.blue:.4f}"
                )
                self._on_assignment_changed()

            color_btn.connect("notify::rgba", _cb)
            row.add_suffix(color_btn)
            return row

        if prop.prop_type == "textinput":
            row = Adw.EntryRow(title=safe_title)
            cur = override_val if override_val is not None else str(prop.default_value)
            row.set_text(cur)

            def _cb(ent: Adw.EntryRow, key: str = prop.key) -> None:
                if self._updating_ui or self._current_assignment is None:
                    return
                self._current_assignment.set_override(wp_path, key, ent.get_text())
                self._on_assignment_changed()

            row.connect("changed", _cb)
            return row

        return None

    def _on_scaling_changed(self, row: Adw.ComboRow, _pspec: object) -> None:
        if self._updating_ui or self._current_assignment is None:
            return
        idx = row.get_selected()
        if 0 <= idx < len(SCALING_OPTIONS):
            self._current_assignment.scaling = SCALING_OPTIONS[idx][0]
            self._on_assignment_changed()

    def _on_fps_changed(self, row: Adw.SpinRow, _pspec: object) -> None:
        if self._updating_ui or self._current_assignment is None:
            return
        self._current_assignment.fps = int(round(row.get_value()))
        self._on_assignment_changed()

    def _on_silent_changed(self, row: Adw.SwitchRow, _pspec: object) -> None:
        if self._updating_ui or self._current_assignment is None:
            return
        self._current_assignment.silent = row.get_active()
        self._vol_row.set_sensitive(not self._current_assignment.silent)
        self._on_assignment_changed()

    def _on_volume_changed(self, scale: Gtk.Scale) -> None:
        if self._updating_ui or self._current_assignment is None:
            return
        self._current_assignment.volume = int(round(scale.get_value()))
        self._on_assignment_changed()

    def _on_reset_props(self, _btn: Gtk.Button) -> None:
        if self._current_item is None or self._current_assignment is None:
            return
        self._current_assignment.clear_overrides_for(self._current_item.path)
        self._on_assignment_changed()
        self._rebuild_properties(self._current_item, self._current_assignment)
