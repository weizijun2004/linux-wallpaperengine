from __future__ import annotations

from collections import OrderedDict
from concurrent.futures import ThreadPoolExecutor
from typing import Callable

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("Pango", "1.0")
from gi.repository import Gdk, GLib, Gtk, Pango

from models import WallpaperItem
from widgets import load_cover_pixbuf, pixbuf_to_texture

_THUMB_W = 240
_THUMB_H = 135
_MAX_TEXTURE_CACHE = 256


class WallpaperCard(Gtk.Box):
    def __init__(self, item: WallpaperItem) -> None:
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.item = item
        self.add_css_class("wp-card")
        self.set_size_request(204, 154)

        # Thumbnail overlay
        overlay = Gtk.Overlay()
        overlay.add_css_class("wp-thumb-wrap")
        overlay.set_overflow(Gtk.Overflow.HIDDEN)
        overlay.set_size_request(204, 115)

        self.picture = Gtk.Picture()
        self.picture.set_content_fit(Gtk.ContentFit.COVER)
        self.picture.set_can_shrink(True)
        self.picture.set_size_request(204, 115)
        self.picture.add_css_class("wp-thumb")
        overlay.set_child(self.picture)

        # Top-left: type badge + optional GIF badge
        top_left = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
        top_left.set_halign(Gtk.Align.START)
        top_left.set_valign(Gtk.Align.START)
        top_left.set_margin_top(6)
        top_left.set_margin_start(6)

        type_lbl = Gtk.Label(label=item.wp_type.upper())
        type_lbl.add_css_class("wp-badge")
        type_lbl.add_css_class(f"wp-badge-{item.wp_type}")
        top_left.append(type_lbl)

        if item.is_gif_preview:
            gif_lbl = Gtk.Label(label="GIF")
            gif_lbl.add_css_class("wp-badge")
            gif_lbl.add_css_class("wp-badge-gif")
            top_left.append(gif_lbl)

        overlay.add_overlay(top_left)

        # Top-right: assigned monitor badges
        self.monitor_badge_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
        self.monitor_badge_box.set_halign(Gtk.Align.END)
        self.monitor_badge_box.set_valign(Gtk.Align.START)
        self.monitor_badge_box.set_margin_top(6)
        self.monitor_badge_box.set_margin_end(6)
        overlay.add_overlay(self.monitor_badge_box)

        # Bottom-right: native resolution / orientation badge
        res_text = item.card_resolution_badge
        if res_text:
            res_lbl = Gtk.Label(label=res_text)
            res_lbl.set_halign(Gtk.Align.END)
            res_lbl.set_valign(Gtk.Align.END)
            res_lbl.set_margin_bottom(6)
            res_lbl.set_margin_end(6)
            res_lbl.add_css_class("wp-badge")
            res_lbl.add_css_class("wp-badge-res")
            overlay.add_overlay(res_lbl)

        self.append(overlay)

        # Bottom title bar
        title_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
        title_box.add_css_class("wp-card-meta")
        title_box.set_margin_start(8)
        title_box.set_margin_end(8)
        title_box.set_margin_top(6)
        title_box.set_margin_bottom(6)

        title_lbl = Gtk.Label(label=item.title)
        title_lbl.set_xalign(0.0)
        title_lbl.set_ellipsize(Pango.EllipsizeMode.END)
        title_lbl.set_max_width_chars(22)
        title_lbl.add_css_class("wp-card-title")
        title_box.append(title_lbl)

        self.append(title_box)

    def set_texture(self, texture: Gdk.Texture) -> None:
        self.picture.set_paintable(texture)

    def set_assigned_monitors(self, monitor_names: list[tuple[str, bool]]) -> None:
        while (child := self.monitor_badge_box.get_first_child()) is not None:
            self.monitor_badge_box.remove(child)
        for name, is_running in monitor_names:
            lbl = Gtk.Label(label=("● " if is_running else "") + name)
            lbl.add_css_class("wp-badge")
            lbl.add_css_class("wp-badge-running" if is_running else "wp-badge-assigned")
            self.monitor_badge_box.append(lbl)


class WallpaperGrid(Gtk.Box):
    """Scrollable responsive FlowBox of wallpaper cards with async thumbnail loading."""

    def __init__(
        self,
        on_select: Callable[[WallpaperItem], None],
        on_activate: Callable[[WallpaperItem], None],
    ) -> None:
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.set_hexpand(True)
        self.set_vexpand(True)

        self._on_select = on_select
        self._on_activate = on_activate
        self._all_items: list[WallpaperItem] = []
        self._cards: dict[str, WallpaperCard] = {}  # item.path -> card
        self._children: dict[str, Gtk.FlowBoxChild] = {}
        self._search_haystacks: dict[str, str] = {}
        self._texture_cache: OrderedDict[str, Gdk.Texture] = OrderedDict()
        self._executor = ThreadPoolExecutor(max_workers=4, thread_name_prefix="wp-thumb")
        self._search_text = ""
        self._type_filter = "all"
        self._load_gen = 0
        self._closed = False

        self._stack = Gtk.Stack()
        self._stack.set_vexpand(True)
        self._stack.set_hexpand(True)

        # Scrollable grid
        scrolled = Gtk.ScrolledWindow()
        scrolled.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scrolled.set_vexpand(True)
        scrolled.set_hexpand(True)

        self._flow = Gtk.FlowBox()
        self._flow.set_valign(Gtk.Align.START)
        self._flow.set_selection_mode(Gtk.SelectionMode.SINGLE)
        self._flow.set_activate_on_single_click(False)
        self._flow.set_homogeneous(True)
        self._flow.set_row_spacing(12)
        self._flow.set_column_spacing(12)
        self._flow.set_margin_top(12)
        self._flow.set_margin_bottom(16)
        self._flow.set_margin_start(14)
        self._flow.set_margin_end(14)
        self._flow.set_max_children_per_line(6)
        self._flow.set_min_children_per_line(2)
        self._flow.set_filter_func(self._flow_filter_func)
        self._flow.connect("selected-children-changed", self._handle_selected)
        self._flow.connect("child-activated", self._handle_activated)
        scrolled.set_child(self._flow)

        # Empty state
        empty_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        empty_box.set_valign(Gtk.Align.CENTER)
        empty_box.set_halign(Gtk.Align.CENTER)
        self._empty_title = Gtk.Label(label="找不到符合條件的桌布")
        self._empty_title.add_css_class("title-3")
        self._empty_sub = Gtk.Label(label="請調整搜尋條件，或在「設定」中新增桌布資料夾路徑")
        self._empty_sub.add_css_class("dim-label")
        empty_box.append(self._empty_title)
        empty_box.append(self._empty_sub)

        self._stack.add_named(scrolled, "grid")
        self._stack.add_named(empty_box, "empty")
        self.append(self._stack)

    def set_wallpapers(self, items: list[WallpaperItem]) -> None:
        self._all_items = list(items)
        self._search_haystacks = {
            item.path: (
                f"{item.title} {item.folder_name} {' '.join(item.tags)} {item.search_resolution_tokens}"
            ).lower()
            for item in self._all_items
        }
        # Prune cached textures belonging to removed wallpaper paths
        active_previews = {it.preview_path for it in self._all_items if it.preview_path}
        for old_path in list(self._texture_cache):
            if old_path not in active_previews:
                self._texture_cache.pop(old_path, None)
        self._rebuild_cards()

    def set_filter(self, search_text: str | None = None, type_filter: str | None = None) -> None:
        if search_text is not None:
            self._search_text = search_text.strip().lower()
        if type_filter is not None:
            self._type_filter = type_filter
        self._apply_filter()

    def select_path(self, wp_path: str) -> None:
        child = self._children.get(wp_path)
        if child is not None:
            self._flow.select_child(child)

    def update_badges(self, path_to_monitors: dict[str, list[tuple[str, bool]]]) -> None:
        for path, card in self._cards.items():
            card.set_assigned_monitors(path_to_monitors.get(path, []))

    def _matches(self, item: WallpaperItem) -> bool:
        if self._type_filter != "all" and item.wp_type != self._type_filter:
            return False
        if self._search_text:
            hay = self._search_haystacks.get(item.path, "")
            if self._search_text not in hay:
                return False
        return True

    def _flow_filter_func(self, child: Gtk.FlowBoxChild) -> bool:
        card = child.get_child()
        if isinstance(card, WallpaperCard):
            return self._matches(card.item)
        return True

    def _apply_filter(self) -> None:
        self._flow.invalidate_filter()
        has_any = any(self._matches(it) for it in self._all_items)
        self._stack.set_visible_child_name("grid" if has_any else "empty")

    def _put_cached_texture(self, preview_path: str, tex: Gdk.Texture) -> None:
        self._texture_cache[preview_path] = tex
        self._texture_cache.move_to_end(preview_path)
        while len(self._texture_cache) > _MAX_TEXTURE_CACHE:
            self._texture_cache.popitem(last=False)

    def _rebuild_cards(self) -> None:
        self._load_gen += 1
        gen = self._load_gen

        while (child := self._flow.get_first_child()) is not None:
            self._flow.remove(child)
        self._cards.clear()
        self._children.clear()

        for item in self._all_items:
            card = WallpaperCard(item)
            child = Gtk.FlowBoxChild()
            child.set_child(card)
            child.add_css_class("wp-flow-child")
            self._flow.append(child)
            self._cards[item.path] = card
            self._children[item.path] = child

            if item.preview_path:
                cached = self._texture_cache.get(item.preview_path)
                if cached is not None:
                    self._texture_cache.move_to_end(item.preview_path)
                    card.set_texture(cached)
                else:
                    self._executor.submit(self._load_thumb_worker, item.path, item.preview_path, gen)

        self._apply_filter()

    def _load_thumb_worker(self, item_path: str, preview_path: str, gen: int) -> None:
        if self._closed or gen != self._load_gen:
            return
        pb = load_cover_pixbuf(preview_path, _THUMB_W, _THUMB_H)
        if pb is None or self._closed or gen != self._load_gen:
            return

        def _apply() -> bool:
            if self._closed:
                return False
            tex = pixbuf_to_texture(pb)
            self._put_cached_texture(preview_path, tex)
            if gen == self._load_gen:
                card = self._cards.get(item_path)
                if card is not None:
                    card.set_texture(tex)
            return False

        GLib.idle_add(_apply)

    def _handle_selected(self, _flow: Gtk.FlowBox) -> None:
        sel = self._flow.get_selected_children()
        if not sel:
            return
        card = sel[0].get_child()
        if isinstance(card, WallpaperCard):
            self._on_select(card.item)

    def _handle_activated(self, _flow: Gtk.FlowBox, child: Gtk.FlowBoxChild) -> None:
        card = child.get_child()
        if isinstance(card, WallpaperCard):
            self._on_activate(card.item)

    def shutdown(self) -> None:
        self._closed = True
        self._load_gen += 1
        self._executor.shutdown(wait=False, cancel_futures=True)
