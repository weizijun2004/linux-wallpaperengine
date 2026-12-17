from __future__ import annotations

from pathlib import Path
from typing import Callable

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
gi.require_version("Gdk", "4.0")
gi.require_version("Gio", "2.0")
from gi.repository import Adw, Gdk, Gio, GLib, Gtk

from config import get_autostart_snippet
from models import GlobalSettings
from monitors import is_wayland_session
from scanner import count_wallpapers_in_dir


def _esc(text: str) -> str:
    return GLib.markup_escape_text(str(text), -1)


class SettingsDialog(Adw.PreferencesDialog):
    """Clean Libadwaita preferences dialog for managing wallpaper paths, engine paths, and global options."""

    def __init__(
        self,
        parent: Gtk.Window,
        settings: GlobalSettings,
        on_changed: Callable[[bool], None],  # arg: paths_changed -> rescan wallpapers
    ) -> None:
        super().__init__()
        self.set_title("設定")
        self.set_content_width(600)
        self.set_content_height(620)

        self._parent = parent
        self._settings = settings
        self._on_changed = on_changed
        self._dir_rows: list[Gtk.Widget] = []

        # Page 1: Paths
        paths_page = Adw.PreferencesPage(title="路徑", icon_name="folder-symbolic")

        self._dirs_group = Adw.PreferencesGroup(
            title="桌布資料夾路徑",
            description="可加入多個 Steam Workshop 目錄或自訂桌布資料夾（會自動掃描其下的 project.json）",
        )
        add_btn = Gtk.Button(label="新增資料夾…")
        add_btn.add_css_class("suggested-action")
        add_btn.set_valign(Gtk.Align.CENTER)
        add_btn.connect("clicked", self._on_pick_wallpaper_dir)
        self._dirs_group.set_header_suffix(add_btn)

        # Manual path entry row
        self._manual_row = Adw.EntryRow(title="手動輸入路徑並按 Enter 新增")
        self._manual_row.set_show_apply_button(True)
        self._manual_row.connect("apply", self._on_manual_add_dir)
        self._dirs_group.add(self._manual_row)

        paths_page.add(self._dirs_group)
        self._rebuild_dir_rows()

        # Engine & assets paths
        engine_group = Adw.PreferencesGroup(title="引擎與資源路徑")

        self._assets_row = Adw.ActionRow(
            title="Wallpaper Engine Assets 資料夾",
            subtitle=_esc(settings.assets_dir or "未設定"),
        )
        assets_btn = Gtk.Button(label="選擇…")
        assets_btn.set_valign(Gtk.Align.CENTER)
        assets_btn.connect("clicked", self._on_pick_assets_dir)
        self._assets_row.add_suffix(assets_btn)
        engine_group.add(self._assets_row)

        self._bin_row = Adw.ActionRow(
            title="linux-wallpaperengine 執行檔",
            subtitle=_esc(settings.binary_path or "未設定"),
        )
        bin_btn = Gtk.Button(label="選擇…")
        bin_btn.set_valign(Gtk.Align.CENTER)
        bin_btn.connect("clicked", self._on_pick_binary)
        self._bin_row.add_suffix(bin_btn)
        engine_group.add(self._bin_row)

        paths_page.add(engine_group)
        self.add(paths_page)

        # Page 2: Rendering & Behavior
        behav_page = Adw.PreferencesPage(title="引擎與外觀", icon_name="emblem-system-symbolic")
        wayland_active = is_wayland_session()

        # General rendering & interaction options (both Wayland & X11)
        render_group = Adw.PreferencesGroup(
            title="通用渲染與互動",
            description="修改後將於下次套用桌布時生效",
        )

        hwdec_values = ["auto", "nvdec-copy", "no"]
        hwdec_labels = ["auto（自動偵測，支援零拷貝硬解）", "nvdec-copy（NVIDIA 硬體解碼）", "no（軟體解碼）"]
        hwdec_row = Adw.ComboRow(
            title="影片硬體解碼 (--hwdec)",
            subtitle="控制 Video 桌布的 libmpv 硬體解碼模式",
        )
        hwdec_row.set_model(Gtk.StringList.new(hwdec_labels))
        hwdec_row.set_selected(hwdec_values.index(settings.hwdec) if settings.hwdec in hwdec_values else 0)
        hwdec_row.connect(
            "notify::selected",
            lambda r, *_: self._set_attr("hwdec", hwdec_values[r.get_selected()], rescan=False),
        )
        render_group.add(hwdec_row)

        self._add_switch(
            render_group,
            "停用滑鼠互動 (--disable-mouse)",
            "不傳送滑鼠位置與點擊事件給桌布",
            "disable_mouse",
        )
        self._add_switch(
            render_group,
            "停用視差效果 (--disable-parallax)",
            "鎖定鏡頭視差位移",
            "disable_parallax",
        )
        no_fs_row = self._add_switch(
            render_group,
            "全螢幕時不暫停 (--no-fullscreen-pause)",
            "有全螢幕視窗時仍維持桌布渲染",
            "no_fullscreen_pause",
        )
        self._add_switch(
            render_group,
            "停用自動靜音 (--noautomute)",
            "其他應用程式播放聲音時不自動靜音桌布",
            "no_automute",
        )
        self._add_switch(
            render_group,
            "停用粒子特效 (--disable-particles)",
            "降低 GPU 負載用",
            "disable_particles",
        )
        behav_page.add(render_group)

        # Wayland-specific options (wlr-layer-shell / wlroots / Niri / Sway / Hyprland)
        wayland_group = Adw.PreferencesGroup(
            title="Wayland 選項（wlr-layer-shell）",
            description="目前為 Wayland 工作階段，下列選項生效中"
            if wayland_active
            else "僅在 Wayland 工作階段套用（支援 Sway / Hyprland / Niri / wlroots）",
        )

        layer_values = ["background", "bottom", "top", "overlay"]
        layer_labels = [
            "background（標準桌布底層，推薦）",
            "bottom（位於背景層之上）",
            "top（置頂圖層）",
            "overlay（覆蓋層）",
        ]
        layer_row = Adw.ComboRow(
            title="Layer-Shell 圖層 (--layer)",
            subtitle="background 為標準桌布層（亦適用 Niri place-within-backdrop）",
        )
        layer_row.set_model(Gtk.StringList.new(layer_labels))
        layer_row.set_selected(
            layer_values.index(settings.wayland_layer) if settings.wayland_layer in layer_values else 0
        )
        layer_row.connect(
            "notify::selected",
            lambda r, *_: self._set_attr("wayland_layer", layer_values[r.get_selected()], rescan=False),
        )
        wayland_group.add(layer_row)

        wl_active_row = self._add_switch(
            wayland_group,
            "僅在作用中全螢幕視窗時暫停 (--fullscreen-pause-only-active)",
            "非聚焦的全螢幕視窗不觸發暫停",
            "wayland_fullscreen_pause_only_active",
        )
        wl_active_row.set_sensitive(not settings.no_fullscreen_pause)

        wl_ignore_row = Adw.EntryRow(title="忽略全螢幕暫停的 App ID (--fullscreen-pause-ignore-appid)")
        wl_ignore_row.set_text(", ".join(settings.wayland_fullscreen_pause_ignore_appids))
        wl_ignore_row.set_tooltip_text("以逗號分隔多個 app_id 關鍵字（例如 noctalia, waybar）")
        wl_ignore_row.set_sensitive(not settings.no_fullscreen_pause)

        def _on_ignore_appids_changed(row: Adw.EntryRow) -> None:
            items = [part.strip() for part in row.get_text().split(",") if part.strip()]
            self._set_attr("wayland_fullscreen_pause_ignore_appids", items, rescan=False)

        wl_ignore_row.connect("changed", _on_ignore_appids_changed)
        wayland_group.add(wl_ignore_row)

        def _sync_wl_pause_sensitivity(sw: Adw.SwitchRow, _pspec: object) -> None:
            enabled = not sw.get_active()
            wl_active_row.set_sensitive(enabled)
            wl_ignore_row.set_sensitive(enabled)

        no_fs_row.connect("notify::active", _sync_wl_pause_sensitivity)
        behav_page.add(wayland_group)

        # X11-specific options
        x11_group = Adw.PreferencesGroup(
            title="X11 選項",
            description="目前為 X11 工作階段，下列選項生效中"
            if not wayland_active
            else "僅在 X11 工作階段套用",
        )

        x11_row = Adw.ComboRow(
            title="X11 背景模式 (--x11-mode)",
            subtitle="desktop 為 GPU 加速視窗（推薦），root 為傳統 Pixmap",
        )
        x11_row.set_model(Gtk.StringList.new(["desktop", "root"]))
        x11_row.set_selected(0 if settings.x11_mode == "desktop" else 1)
        x11_row.connect(
            "notify::selected",
            lambda r, *_: self._set_attr(
                "x11_mode", "desktop" if r.get_selected() == 0 else "root", rescan=False
            ),
        )
        x11_group.add(x11_row)

        self._add_switch(
            x11_group,
            "滑鼠點擊穿透 (--mouse-passthrough)",
            "即使游標在一般視窗上，點擊也能傳遞給互動式桌布",
            "mouse_passthrough",
        )
        behav_page.add(x11_group)

        app_group = Adw.PreferencesGroup(
            title="應用程式行為",
            description="關閉本視窗後桌布會持續在背景執行；需要停止時請使用上方「全部停止」或指令 --stop",
        )

        comp_label, autostart_cmd = get_autostart_snippet()
        autostart_row = Adw.ActionRow(
            title=_esc(f"開機自動還原指令（{comp_label}）"),
            subtitle=_esc(autostart_cmd),
        )
        copy_restore_btn = Gtk.Button(label="複製")
        copy_restore_btn.set_valign(Gtk.Align.CENTER)
        copy_restore_btn.connect(
            "clicked",
            lambda _b, cmd=autostart_cmd: Gdk.Display.get_default()
            .get_clipboard()
            .set(cmd),
        )
        autostart_row.add_suffix(copy_restore_btn)
        app_group.add(autostart_row)

        theme_row = Adw.ComboRow(title="介面配色")
        theme_row.set_model(Gtk.StringList.new(["深色", "淺色", "跟隨系統"]))
        theme_map = ["dark", "light", "system"]
        theme_row.set_selected(theme_map.index(settings.color_scheme) if settings.color_scheme in theme_map else 0)
        theme_row.connect(
            "notify::selected",
            lambda r, *_: self._set_attr("color_scheme", theme_map[r.get_selected()], rescan=False),
        )
        app_group.add(theme_row)

        behav_page.add(app_group)
        self.add(behav_page)

    def _add_switch(self, group: Adw.PreferencesGroup, title: str, subtitle: str, attr: str) -> Adw.SwitchRow:
        row = Adw.SwitchRow(title=title, subtitle=subtitle)
        row.set_active(bool(getattr(self._settings, attr)))
        row.connect("notify::active", lambda r, *_: self._set_attr(attr, r.get_active(), rescan=False))
        group.add(row)
        return row

    def _set_attr(self, attr: str, value: object, rescan: bool) -> None:
        setattr(self._settings, attr, value)
        self._on_changed(rescan)

    def _rebuild_dir_rows(self) -> None:
        for row in self._dir_rows:
            self._dirs_group.remove(row)
        self._dir_rows.clear()

        for path_str in list(self._settings.wallpaper_dirs):
            p = Path(path_str).expanduser()
            exists = p.is_dir()
            count = count_wallpapers_in_dir(path_str) if exists else 0
            sub = f"偵測到 {count} 張桌布" if exists else "資料夾不存在"

            row = Adw.ActionRow(title=_esc(path_str), subtitle=_esc(sub))
            rm_btn = Gtk.Button(icon_name="user-trash-symbolic")
            rm_btn.add_css_class("flat")
            rm_btn.set_valign(Gtk.Align.CENTER)
            rm_btn.set_tooltip_text("移除此路徑")
            rm_btn.connect("clicked", lambda _b, target=path_str: self._remove_dir(target))
            row.add_suffix(rm_btn)

            self._dirs_group.add(row)
            self._dir_rows.append(row)

    def _add_dir(self, raw_path: str) -> None:
        cleaned = str(Path(raw_path.strip()).expanduser())
        if not cleaned or cleaned in self._settings.wallpaper_dirs:
            return
        self._settings.wallpaper_dirs.append(cleaned)
        self._rebuild_dir_rows()
        self._on_changed(True)

    def _remove_dir(self, target: str) -> None:
        if target in self._settings.wallpaper_dirs:
            self._settings.wallpaper_dirs.remove(target)
            self._rebuild_dir_rows()
            self._on_changed(True)

    def _on_manual_add_dir(self, row: Adw.EntryRow) -> None:
        txt = row.get_text().strip()
        if txt:
            self._add_dir(txt)
            row.set_text("")

    def _on_pick_wallpaper_dir(self, _btn: Gtk.Button) -> None:
        dialog = Gtk.FileDialog(title="選擇桌布資料夾")

        def _done(dlg: Gtk.FileDialog, res: Gio.AsyncResult) -> None:
            try:
                folder = dlg.select_folder_finish(res)
                if folder and folder.get_path():
                    self._add_dir(folder.get_path())
            except Exception:
                pass

        dialog.select_folder(self._parent, None, _done)

    def _on_pick_assets_dir(self, _btn: Gtk.Button) -> None:
        dialog = Gtk.FileDialog(title="選擇 Wallpaper Engine assets 資料夾")

        def _done(dlg: Gtk.FileDialog, res: Gio.AsyncResult) -> None:
            try:
                folder = dlg.select_folder_finish(res)
                if folder and folder.get_path():
                    self._settings.assets_dir = folder.get_path()
                    self._assets_row.set_subtitle(_esc(self._settings.assets_dir))
                    self._on_changed(False)
            except Exception:
                pass

        dialog.select_folder(self._parent, None, _done)

    def _on_pick_binary(self, _btn: Gtk.Button) -> None:
        dialog = Gtk.FileDialog(title="選擇 linux-wallpaperengine 執行檔")

        def _done(dlg: Gtk.FileDialog, res: Gio.AsyncResult) -> None:
            try:
                f = dlg.open_finish(res)
                if f and f.get_path():
                    self._settings.binary_path = f.get_path()
                    self._bin_row.set_subtitle(_esc(self._settings.binary_path))
                    self._on_changed(False)
            except Exception:
                pass

        dialog.open(self._parent, None, _done)
