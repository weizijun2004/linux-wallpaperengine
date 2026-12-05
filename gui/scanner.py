from __future__ import annotations

import json
import os
import re
from pathlib import Path
from typing import Any

from models import WallpaperItem, WallpaperProperty

_HTML_TAG_RE = re.compile(r"<[^>]+>")


def _clean_label(raw: str, fallback: str) -> str:
    text = _HTML_TAG_RE.sub("", str(raw or "")).strip()
    # Skip internal Steam localization keys like ui_browse_properties_scheme_color
    if not text or text.startswith("ui_browse_"):
        return fallback
    return text


def _parse_properties(project_json: dict[str, Any]) -> list[WallpaperProperty]:
    general = project_json.get("general")
    if not isinstance(general, dict):
        return []
    raw_props = general.get("properties")
    if not isinstance(raw_props, dict):
        return []

    props: list[WallpaperProperty] = []
    for key, pdata in raw_props.items():
        if not isinstance(pdata, dict):
            continue
        ptype = str(pdata.get("type", "")).lower().strip()
        if ptype not in ("bool", "slider", "combo", "color", "textinput"):
            continue
        if key == "schemecolor":
            # Usually just Windows accent theme hint; keep editable only if explicit label exists
            continue

        label = _clean_label(pdata.get("text", ""), key)
        order = int(pdata.get("order", 999)) if isinstance(pdata.get("order"), (int, float)) else 999
        val = pdata.get("value")

        if ptype == "bool":
            props.append(
                WallpaperProperty(
                    key=key,
                    prop_type="bool",
                    label=label,
                    default_value=bool(val) if val is not None else False,
                    order=order,
                )
            )
        elif ptype == "slider":
            try:
                fval = float(val) if val is not None else 0.0
                fmin = float(pdata.get("min", 0.0))
                fmax = float(pdata.get("max", max(1.0, fval)))
                if fmax <= fmin:
                    fmax = fmin + 1.0
                is_frac = bool(pdata.get("fraction", False))
                default_step = 0.01 if is_frac or (fmax - fmin) <= 2.0 else 1.0
                step = float(pdata.get("step", default_step))
                if step <= 0:
                    step = default_step
                props.append(
                    WallpaperProperty(
                        key=key,
                        prop_type="slider",
                        label=label,
                        default_value=fval,
                        order=order,
                        min_val=fmin,
                        max_val=fmax,
                        step=step,
                        fraction=is_frac or (step < 1.0),
                    )
                )
            except (TypeError, ValueError):
                continue
        elif ptype == "combo":
            raw_opts = pdata.get("options", [])
            options: list[tuple[str, str]] = []
            if isinstance(raw_opts, list):
                for opt in raw_opts:
                    if isinstance(opt, dict) and "value" in opt:
                        ov = str(opt["value"])
                        ol = _clean_label(opt.get("label", ov), ov)
                        options.append((ov, ol))
            if not options:
                continue
            props.append(
                WallpaperProperty(
                    key=key,
                    prop_type="combo",
                    label=label,
                    default_value=str(val) if val is not None else options[0][0],
                    order=order,
                    options=options,
                )
            )
        elif ptype == "color":
            props.append(
                WallpaperProperty(
                    key=key,
                    prop_type="color",
                    label=label,
                    default_value=str(val) if val is not None else "1 1 1",
                    order=order,
                )
            )
        elif ptype == "textinput":
            props.append(
                WallpaperProperty(
                    key=key,
                    prop_type="textinput",
                    label=label,
                    default_value=str(val) if val is not None else "",
                    order=order,
                )
            )

    props.sort(key=lambda p: (p.order, p.label.lower()))
    return props


def _find_preview_file(wp_dir: Path, project_json: dict[str, Any]) -> str:
    preview = project_json.get("preview")
    if isinstance(preview, str) and preview:
        candidate = wp_dir / preview
        if candidate.is_file():
            return str(candidate)
    for fallback in ("preview.gif", "preview.jpg", "preview.jpeg", "preview.png"):
        candidate = wp_dir / fallback
        if candidate.is_file():
            return str(candidate)
    return ""


def _parse_wallpaper_dir(wp_dir: Path, source_root: str) -> WallpaperItem | None:
    proj_file = wp_dir / "project.json"
    if not proj_file.is_file():
        return None
    try:
        data = json.loads(proj_file.read_text(encoding="utf-8", errors="replace"))
    except Exception:
        return None
    if not isinstance(data, dict):
        return None

    wtype = str(data.get("type", "")).strip().lower()
    if wtype not in ("scene", "video", "web"):
        return None

    folder_name = wp_dir.name
    title = str(data.get("title", "")).strip() or folder_name
    main_file = str(data.get("file", "")).strip()
    preview_path = _find_preview_file(wp_dir, data)

    tags_raw = data.get("tags", [])
    tags = [str(t).strip() for t in tags_raw if str(t).strip()] if isinstance(tags_raw, list) else []

    general = data.get("general", {})
    supports_audio = bool(general.get("supportsaudioprocessing", False)) if isinstance(general, dict) else False

    return WallpaperItem(
        id=str(wp_dir.resolve()),
        folder_name=folder_name,
        path=str(wp_dir),
        source_root=source_root,
        title=title,
        wp_type=wtype,
        main_file=main_file,
        preview_path=preview_path,
        tags=tags,
        description=str(data.get("description", "")).strip(),
        supports_audio=supports_audio,
        properties=_parse_properties(data),
    )


def count_wallpapers_in_dir(root_dir: str) -> int:
    p = Path(root_dir).expanduser()
    if not p.is_dir():
        return 0
    if (p / "project.json").is_file():
        return 1
    count = 0
    try:
        with os.scandir(p) as it:
            for entry in it:
                if entry.is_dir() and (Path(entry.path) / "project.json").is_file():
                    count += 1
    except OSError:
        return 0
    return count


def scan_wallpapers(wallpaper_dirs: list[str]) -> list[WallpaperItem]:
    items: list[WallpaperItem] = []
    seen_realpaths: set[str] = set()

    for raw_root in wallpaper_dirs:
        root = Path(raw_root).expanduser()
        if not root.is_dir():
            continue

        # Case 1: The user directly added a single wallpaper folder
        if (root / "project.json").is_file():
            real = str(root.resolve())
            if real not in seen_realpaths:
                item = _parse_wallpaper_dir(root, str(root))
                if item:
                    seen_realpaths.add(real)
                    items.append(item)
            continue

        # Case 2: Standard directory containing wallpaper subfolders (e.g. Steam 431960/)
        try:
            entries = sorted(os.scandir(root), key=lambda e: e.name)
        except OSError:
            continue

        for entry in entries:
            if not entry.is_dir():
                continue
            subdir = Path(entry.path)
            if (subdir / "project.json").is_file():
                real = str(subdir.resolve())
                if real not in seen_realpaths:
                    item = _parse_wallpaper_dir(subdir, str(root))
                    if item:
                        seen_realpaths.add(real)
                        items.append(item)
            else:
                # Case 3: One extra nesting level (e.g. organized folders like Anime/<id>/)
                try:
                    for subentry in sorted(os.scandir(subdir), key=lambda e: e.name):
                        if not subentry.is_dir():
                            continue
                        leaf = Path(subentry.path)
                        if (leaf / "project.json").is_file():
                            real = str(leaf.resolve())
                            if real not in seen_realpaths:
                                item = _parse_wallpaper_dir(leaf, str(root))
                                if item:
                                    seen_realpaths.add(real)
                                    items.append(item)
                except OSError:
                    pass

    items.sort(key=lambda w: (w.title.lower(), w.folder_name))
    return items
