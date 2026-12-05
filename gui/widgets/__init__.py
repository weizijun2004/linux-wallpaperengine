from __future__ import annotations

import io
import cairo
import gi

gi.require_version("Gdk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import Gdk, GdkPixbuf, GLib


def pixbuf_to_texture(pixbuf: GdkPixbuf.Pixbuf) -> Gdk.Texture:
    """Convert GdkPixbuf.Pixbuf to Gdk.MemoryTexture without deprecation warnings."""
    has_alpha = pixbuf.get_has_alpha()
    fmt = Gdk.MemoryFormat.R8G8B8A8 if has_alpha else Gdk.MemoryFormat.R8G8B8
    data = pixbuf.get_pixels()
    return Gdk.MemoryTexture.new(
        pixbuf.get_width(),
        pixbuf.get_height(),
        fmt,
        GLib.Bytes.new(data),
        pixbuf.get_rowstride(),
    )


def pixbuf_to_cairo_surface(pixbuf: GdkPixbuf.Pixbuf) -> cairo.ImageSurface | None:
    """Convert a small GdkPixbuf to a Cairo ImageSurface using C-speed PNG roundtrip."""
    try:
        ok, buf = pixbuf.save_to_bufferv("png", [], [])
        if not ok or not buf:
            return None
        return cairo.ImageSurface.create_from_png(io.BytesIO(buf))
    except Exception:
        return None


def load_cover_pixbuf(path: str, target_w: int, target_h: int) -> GdkPixbuf.Pixbuf | None:
    """Load an image/GIF first frame and center-crop scale it to cover target_w x target_h."""
    try:
        pb = GdkPixbuf.Pixbuf.new_from_file(path)
    except Exception:
        return None
    if pb is None:
        return None
    sw, sh = pb.get_width(), pb.get_height()
    if sw <= 0 or sh <= 0:
        return None

    scale = max(target_w / sw, target_h / sh)
    nw = max(target_w, int(round(sw * scale)))
    nh = max(target_h, int(round(sh * scale)))
    scaled = pb.scale_simple(nw, nh, GdkPixbuf.InterpType.BILINEAR)
    if scaled is None:
        return None
    ox = max(0, (nw - target_w) // 2)
    oy = max(0, (nh - target_h) // 2)
    return scaled.new_subpixbuf(ox, oy, min(target_w, nw - ox), min(target_h, nh - oy))
