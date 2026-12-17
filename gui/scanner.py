from __future__ import annotations

import json
import os
import re
import struct
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

from models import WallpaperItem, WallpaperProperty

_HTML_TAG_RE = re.compile(r"<[^>]+>")
_RES_CACHE_FILE = Path.home() / ".cache" / "linux-wallpaperengine-gui" / "res_cache.json"


def _load_res_cache() -> dict[str, dict[str, int]]:
    if not _RES_CACHE_FILE.is_file():
        return {}
    try:
        data = json.loads(_RES_CACHE_FILE.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def _save_res_cache(cache: dict[str, dict[str, int]]) -> None:
    try:
        _RES_CACHE_FILE.parent.mkdir(parents=True, exist_ok=True)
        tmp = _RES_CACHE_FILE.with_name(f".{_RES_CACHE_FILE.name}.tmp.{os.getpid()}")
        tmp.write_text(json.dumps(cache), encoding="utf-8")
        os.replace(tmp, _RES_CACHE_FILE)
    except Exception:
        pass


def _probe_scene_resolution(wp_dir: Path, main_file: str) -> tuple[int, int, bool]:
    """Return (width, height, is_dynamic) from scene.json / gifscene.json or scene.pkg."""
    scene_data: dict[str, Any] | None = None
    target_json_names = []
    if main_file and main_file.lower().endswith(".json"):
        target_json_names.append(main_file)
    if "scene.json" not in target_json_names:
        target_json_names.append("scene.json")

    for jname in target_json_names:
        raw_scene = wp_dir / jname
        if raw_scene.is_file():
            try:
                scene_data = json.loads(raw_scene.read_text(encoding="utf-8-sig", errors="replace"))
                break
            except Exception:
                scene_data = None

    if scene_data is None:
        pkg_candidates = []
        if main_file:
            if main_file.lower().endswith(".pkg"):
                pkg_candidates.append(wp_dir / main_file)
            else:
                pkg_candidates.append(wp_dir / (Path(main_file).stem + ".pkg"))
        pkg_candidates.append(wp_dir / "scene.pkg")
        pkg_path = next((p for p in pkg_candidates if p.is_file()), None)
        if pkg_path is not None:
            try:
                with open(pkg_path, "rb") as fh:
                    hdr = fh.read(4)
                    if len(hdr) == 4:
                        mlen = struct.unpack("<I", hdr)[0]
                        if 0 < mlen < 128:
                            fh.seek(4 + mlen)
                            cnt_raw = fh.read(4)
                            if len(cnt_raw) == 4:
                                cnt = struct.unpack("<I", cnt_raw)[0]
                                entries: list[tuple[str, int, int]] = []
                                for _ in range(min(cnt, 50000)):
                                    nlen_raw = fh.read(4)
                                    if len(nlen_raw) < 4:
                                        break
                                    nlen = struct.unpack("<I", nlen_raw)[0]
                                    name = fh.read(nlen).decode("utf-8", errors="replace")
                                    meta = fh.read(8)
                                    if len(meta) < 8:
                                        break
                                    off, sz = struct.unpack("<II", meta)
                                    entries.append((name, off, sz))
                                base = fh.tell()
                                wanted = set(target_json_names)
                                for name, off, sz in entries:
                                    if name in wanted and sz < 64 * 1024 * 1024:
                                        fh.seek(base + off)
                                        scene_data = json.loads(
                                            fh.read(sz).decode("utf-8-sig", errors="replace")
                                        )
                                        break
            except Exception:
                scene_data = None

    if isinstance(scene_data, dict):
        general = scene_data.get("general")
        if isinstance(general, dict):
            op = general.get("orthogonalprojection")
            if isinstance(op, dict):
                try:
                    w = int(round(float(op.get("width", 0))))
                    h = int(round(float(op.get("height", 0))))
                    if w > 0 and h > 0:
                        return (w, h, False)
                except (TypeError, ValueError):
                    pass
        # 3D perspective scenes without orthogonalprojection adapt to viewport aspect ratio
        return (0, 0, True)

    return (0, 0, False)


def _probe_mp4_dimensions_fast(video_path: Path) -> tuple[int, int] | None:
    """Fast pure-Python ISO BMFF (MP4/MOV) parser reading video tkhd dimensions (~0.1ms)."""
    try:
        file_size = video_path.stat().st_size
        with open(video_path, "rb") as fh:

            def _iter_boxes(start: int, end: int):
                pos = start
                while pos + 8 <= end:
                    fh.seek(pos)
                    hdr = fh.read(8)
                    if len(hdr) < 8:
                        break
                    size, btype = struct.unpack(">I4s", hdr)
                    hdr_len = 8
                    if size == 1:
                        ext = fh.read(8)
                        if len(ext) < 8:
                            break
                        size = struct.unpack(">Q", ext)[0]
                        hdr_len = 16
                    elif size == 0:
                        size = end - pos
                    if size < hdr_len or pos + size > end:
                        break
                    yield btype, pos + hdr_len, pos + size
                    pos += size

            for btype, dstart, dend in _iter_boxes(0, file_size):
                if btype != b"moov":
                    continue
                for sub_type, sstart, send in _iter_boxes(dstart, dend):
                    if sub_type != b"trak":
                        continue
                    w, h = 0, 0
                    is_video = False
                    for ttype, tstart, tend in _iter_boxes(sstart, send):
                        if ttype == b"tkhd" and tend - tstart >= 84:
                            fh.seek(tstart)
                            ver = fh.read(1)[0]
                            mat_off = 52 if ver == 1 else 40
                            off = 88 if ver == 1 else 76
                            if tend - tstart >= off + 8:
                                fh.seek(tstart + mat_off)
                                ma, mb, _mu, mc, md = struct.unpack(">iiiii", fh.read(20))
                                fh.seek(tstart + off)
                                raw_w, raw_h = struct.unpack(">II", fh.read(8))
                                w = raw_w >> 16
                                h = raw_h >> 16
                                # Swap width/height when tkhd matrix encodes a 90/270-degree rotation
                                if ma == 0 and md == 0 and (mb != 0 or mc != 0):
                                    w, h = h, w
                        elif ttype == b"mdia":
                            for mtype, mstart, mend in _iter_boxes(tstart, tend):
                                if mtype == b"hdlr" and mend - mstart >= 12:
                                    fh.seek(mstart + 8)
                                    if fh.read(4) == b"vide":
                                        is_video = True
                    if is_video and w > 0 and h > 0:
                        return (w, h)
    except Exception:
        return None
    return None


def _probe_video_ffprobe(video_path: Path) -> tuple[int, int] | None:
    try:
        res = subprocess.run(
            [
                "ffprobe",
                "-v",
                "error",
                "-select_streams",
                "v:0",
                "-show_entries",
                "stream=width,height",
                "-of",
                "csv=p=0:s=x",
                str(video_path),
            ],
            capture_output=True,
            text=True,
            timeout=3.0,
            check=False,
        )
        if res.returncode == 0 and "x" in res.stdout:
            first = res.stdout.strip().splitlines()[0]
            w_s, h_s = first.split("x", 1)
            w, h = int(w_s), int(h_s)
            if w > 0 and h > 0:
                return (w, h)
    except Exception:
        pass
    return None


def _resolve_wallpapers_resolution(items: list[WallpaperItem]) -> None:
    cache = _load_res_cache()
    cache_dirty = False
    ffprobe_queue: list[tuple[WallpaperItem, Path, str, int, int]] = []

    for item in items:
        if item.wp_type == "web":
            item.is_dynamic_resolution = True
            continue

        wp_dir = Path(item.path)
        if item.wp_type == "scene":
            candidates = []
            if item.main_file:
                candidates.append(wp_dir / item.main_file)
                candidates.append(wp_dir / (Path(item.main_file).stem + ".pkg"))
            candidates.extend([wp_dir / "scene.pkg", wp_dir / "scene.json"])
            target = next((p for p in candidates if p.is_file()), None)
            if target is not None:
                try:
                    st = target.stat()
                    ckey = str(target.resolve())
                    entry = cache.get(ckey)
                    if (
                        isinstance(entry, dict)
                        and entry.get("mtime") == st.st_mtime_ns
                        and entry.get("size") == st.st_size
                    ):
                        item.width = int(entry.get("w", 0))
                        item.height = int(entry.get("h", 0))
                        item.is_dynamic_resolution = bool(entry.get("dyn", 0))
                        continue
                    w, h, dyn = _probe_scene_resolution(wp_dir, item.main_file)
                    item.width, item.height, item.is_dynamic_resolution = w, h, dyn
                    cache[ckey] = {"mtime": st.st_mtime_ns, "size": st.st_size, "w": w, "h": h, "dyn": int(dyn)}
                    cache_dirty = True
                except OSError:
                    pass
            else:
                w, h, dyn = _probe_scene_resolution(wp_dir, item.main_file)
                item.width, item.height, item.is_dynamic_resolution = w, h, dyn
            continue

        if item.wp_type == "video" and item.main_file:
            vpath = wp_dir / item.main_file
            if not vpath.is_file():
                continue
            try:
                st = vpath.stat()
                ckey = str(vpath.resolve())
            except OSError:
                continue
            entry = cache.get(ckey)
            if (
                isinstance(entry, dict)
                and entry.get("mtime") == st.st_mtime_ns
                and entry.get("size") == st.st_size
            ):
                item.width = int(entry.get("w", 0))
                item.height = int(entry.get("h", 0))
                continue

            fast = _probe_mp4_dimensions_fast(vpath) if vpath.suffix.lower() in (".mp4", ".m4v", ".mov") else None
            if fast is not None:
                item.width, item.height = fast
                cache[ckey] = {"mtime": st.st_mtime_ns, "size": st.st_size, "w": fast[0], "h": fast[1], "dyn": 0}
                cache_dirty = True
            else:
                ffprobe_queue.append((item, vpath, ckey, st.st_mtime_ns, st.st_size))

    if ffprobe_queue:
        with ThreadPoolExecutor(max_workers=min(4, len(ffprobe_queue))) as pool:
            futs = [(entry, pool.submit(_probe_video_ffprobe, entry[1])) for entry in ffprobe_queue]
            for (item, _vpath, ckey, mtime, fsize), fut in futs:
                res = fut.result()
                if res is not None:
                    item.width, item.height = res
                    cache[ckey] = {"mtime": mtime, "size": fsize, "w": res[0], "h": res[1], "dyn": 0}
                    cache_dirty = True

    if cache_dirty:
        _save_res_cache(cache)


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
        data = json.loads(proj_file.read_text(encoding="utf-8-sig", errors="replace"))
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

    _resolve_wallpapers_resolution(items)
    items.sort(key=lambda w: (w.title.lower(), w.folder_name))
    return items
