from __future__ import annotations

from pathlib import Path
from typing import Callable

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
gi.require_version("Gdk", "4.0")
gi.require_version("Gio", "2.0")
from gi.repository import Adw, Gdk, Gio, Gtk

from config import get_restore_command
from models import GlobalSettings
from scanner import count_wallpapers_in_dir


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
            subtitle=settings.assets_dir or "未設定",
        )
        assets_btn = Gtk.Button(label="選擇…")
        assets_btn.set_valign(Gtk.Align.CENTER)
        assets_btn.connect("clicked", self._on_pick_assets_dir)
        self._assets_row.add_suffix(assets_btn)
        engine_group.add(self._assets_row)

        self._bin_row = Adw.ActionRow(
            title="linux-wallpaperengine 執行檔",
            subtitle=settings.binary_path or "未設定",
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

        render_group = Adw.PreferencesGroup(
            title="X11 渲染與互動",
            description="修改後將於下次套用桌布時生效",
        )

        x11_row = Adw.ComboRow(
            title="X11 背景模式",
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
        render_group.add(x11_row)

        self._add_switch(
            render_group,
            "滑鼠點擊穿透 (--mouse-passthrough)",
            "即使游標在一般視窗上，點擊也能傳遞給互動式桌布",
            "mouse_passthrough",
        )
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
        self._add_switch(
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

        app_group = Adw.PreferencesGroup(
            title="應用程式行為",
            description="關閉本視窗後桌布會持續在背景執行；需要停止時請使用上方「全部停止」或指令 --stop",
        )

        restore_cmd = get_restore_command()
        autostart_row = Adw.ActionRow(
            title="開機自動還原指令（類似 nitrogen --restore）",
            subtitle=f"exec --no-startup-id {restore_cmd}",
        )
        copy_restore_btn = Gtk.Button(label="複製")
        copy_restore_btn.set_valign(Gtk.Align.CENTER)
        copy_restore_btn.connect(
            "clicked",
            lambda _b, cmd=f"exec --no-startup-id {restore_cmd}": Gdk.Display.get_default()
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

    def _add_switch(self, group: Adw.PreferencesGroup, title: str, subtitle: str, attr: str) -> None:
        row = Adw.SwitchRow(title=title, subtitle=subtitle)
        row.set_active(bool(getattr(self._settings, attr)))
        row.connect("notify::active", lambda r, *_: self._set_attr(attr, r.get_active(), rescan=False))
        group.add(row)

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

            row = Adw.ActionRow(title=path_str, subtitle=sub)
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
                    self._assets_row.set_subtitle(self._settings.assets_dir)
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
                    self._bin_row.set_subtitle(self._settings.binary_path)
                    self._on_changed(False)
            except Exception:
                pass

        dialog.open(self._parent, None, _done)
