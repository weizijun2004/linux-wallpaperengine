from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any


@dataclass
class MonitorInfo:
    name: str
    width: int
    height: int
    x: int = 0
    y: int = 0
    primary: bool = False
    rotation: str = "normal"  # normal, left, right, inverted
    make: str = ""
    model: str = ""
    serial: str = ""
    scale: float = 1.0

    @property
    def is_portrait(self) -> bool:
        return self.height > self.width

    @property
    def orientation_label(self) -> str:
        return "直向" if self.is_portrait else "橫向"

    @property
    def resolution_label(self) -> str:
        base = f"{self.width}×{self.height}"
        if abs(self.scale - 1.0) > 0.01:
            return f"{base} @{self.scale:g}×"
        return base

    @property
    def model_label(self) -> str:
        make = self.make.strip()
        model = self.model.strip()
        if make.lower() == "unknown":
            make = ""
        if model.lower() == "unknown":
            model = ""
        if make and model and model.lower().startswith(make.lower()):
            return model
        parts = [p for p in (make, model) if p]
        return " ".join(parts)

    @property
    def hardware_id(self) -> str:
        parts = [
            p.strip()
            for p in (self.make, self.model, self.serial)
            if p and p.strip() and p.strip().lower() != "unknown"
        ]
        return " | ".join(parts)


@dataclass
class WallpaperProperty:
    key: str
    prop_type: str  # bool, slider, combo, color, textinput, file, directory, text
    label: str
    default_value: Any
    order: int = 0
    min_val: float = 0.0
    max_val: float = 100.0
    step: float = 1.0
    fraction: bool = False
    options: list[tuple[str, str]] = field(default_factory=list)  # [(value, label), ...]


@dataclass
class WallpaperItem:
    id: str  # unique key (folder name or stable hash if duplicate across dirs)
    folder_name: str
    path: str
    source_root: str
    title: str
    wp_type: str  # scene, video, web
    main_file: str = ""
    preview_path: str = ""
    tags: list[str] = field(default_factory=list)
    description: str = ""
    supports_audio: bool = False
    properties: list[WallpaperProperty] = field(default_factory=list)
    width: int = 0
    height: int = 0
    is_dynamic_resolution: bool = False

    @property
    def is_gif_preview(self) -> bool:
        return self.preview_path.lower().endswith(".gif")

    @property
    def has_fixed_resolution(self) -> bool:
        return not self.is_dynamic_resolution and self.width > 0 and self.height > 0

    @property
    def is_portrait(self) -> bool:
        return self.has_fixed_resolution and self.height > self.width

    @property
    def aspect_label(self) -> str:
        if self.is_dynamic_resolution:
            return "動態適配"
        if not self.has_fixed_resolution:
            return "未知比例"
        r = self.width / self.height
        if r < 0.90:
            if 0.50 <= r <= 0.62:
                return "直向 9:16"
            if 0.62 < r <= 0.72:
                return "直向 2:3"
            return "直向"
        if r <= 1.12:
            return "方形 1:1"
        if r < 1.42:
            return "4:3"
        if r < 1.56:
            return "3:2"
        if r < 1.66:
            return "16:10"
        if r <= 1.88:
            return "16:9"
        if r < 2.15:
            return "2:1"
        if r < 2.85:
            return "21:9 超寬"
        return "32:9 超寬"

    @property
    def card_resolution_badge(self) -> str:
        if self.is_dynamic_resolution:
            return "動態適配"
        if not self.has_fixed_resolution:
            return ""
        res = f"{self.width}×{self.height}"
        r = self.width / self.height
        if self.height > self.width:
            return f"{res} · 直向"
        if r >= 2.85:
            return f"{res} · 32:9"
        if r >= 2.15:
            return f"{res} · 21:9"
        return res

    @property
    def resolution_summary(self) -> str:
        if self.is_dynamic_resolution:
            return "動態解析度（自動適配任意螢幕比例）"
        if not self.has_fixed_resolution:
            return "未偵測到固定解析度"
        return f"{self.width}×{self.height}（{self.aspect_label}）"

    @property
    def search_resolution_tokens(self) -> str:
        if self.is_dynamic_resolution:
            return "動態 dynamic adaptive"
        if not self.has_fixed_resolution:
            return ""
        tokens = [f"{self.width}x{self.height}", f"{self.width}×{self.height}", self.aspect_label]
        tokens.append("直向 portrait" if self.is_portrait else "橫向 landscape")
        long_edge = max(self.width, self.height)
        if long_edge >= 7680:
            tokens.append("8k")
        elif long_edge >= 3840:
            tokens.append("4k")
        elif long_edge >= 2560:
            tokens.append("2k 1440p")
        elif long_edge >= 1920:
            tokens.append("1080p fhd")
        if self.width / self.height >= 2.15:
            tokens.append("ultrawide 超寬 21:9")
        return " ".join(tokens)

    def monitor_fit_info(self, monitor: MonitorInfo | None) -> tuple[str, str]:
        """Return (css_class, compatibility_message) relative to the selected target monitor."""
        if monitor is None:
            return ("res-fit-info", "")
        if self.is_dynamic_resolution:
            return ("res-fit-good", f"✓ 自動適配 {monitor.name}（{monitor.resolution_label}）")
        if not self.has_fixed_resolution:
            return ("res-fit-info", "")

        wp_r = self.width / self.height
        mon_r = monitor.width / monitor.height
        rel_diff = abs(wp_r - mon_r) / max(wp_r, mon_r)

        if rel_diff <= 0.08:
            return ("res-fit-good", f"✓ 比例符合 {monitor.name}（{monitor.resolution_label}）")

        wp_landscape = self.width >= self.height
        mon_landscape = monitor.width >= monitor.height
        if wp_landscape != mon_landscape:
            target_orient = "直向" if self.is_portrait else "橫向"
            return (
                "res-fit-warn",
                f"⚠ 方向與 {monitor.name}（{monitor.orientation_label}）不同，建議套用至{target_orient}螢幕",
            )

        return (
            "res-fit-info",
            f"ℹ 與 {monitor.name}（{monitor.resolution_label}）比例不同：fill 會微幅裁切，fit 會補黑邊",
        )


@dataclass
class MonitorAssignment:
    wallpaper_path: str = ""
    scaling: str = "fill"  # fill, fit, stretch, default
    silent: bool = False
    volume: int = 15
    fps: int = 30
    # Nested map: wallpaper_path -> {prop_key: string_override_value}
    property_overrides: dict[str, dict[str, str]] = field(default_factory=dict)
    # Optional EDID/hardware metadata and cross-session connector aliases (e.g. HDMI-1 <-> HDMI-A-2)
    monitor_make: str = ""
    monitor_model: str = ""
    monitor_serial: str = ""
    monitor_aliases: list[str] = field(default_factory=list)

    def get_overrides_for(self, wp_path: str) -> dict[str, str]:
        return self.property_overrides.get(wp_path, {})

    def set_override(self, wp_path: str, key: str, value: str) -> None:
        self.property_overrides.setdefault(wp_path, {})[key] = value

    def clear_overrides_for(self, wp_path: str) -> None:
        self.property_overrides.pop(wp_path, None)


@dataclass
class GlobalSettings:
    wallpaper_dirs: list[str] = field(default_factory=list)
    assets_dir: str = ""
    binary_path: str = ""
    x11_mode: str = "desktop"  # desktop, root
    wayland_layer: str = "background"  # background, bottom, top, overlay
    wayland_fullscreen_pause_only_active: bool = False
    wayland_fullscreen_pause_ignore_appids: list[str] = field(default_factory=list)
    hwdec: str = "auto"  # auto, nvdec-copy, no
    mouse_passthrough: bool = False
    disable_mouse: bool = False
    disable_parallax: bool = False
    no_fullscreen_pause: bool = False
    no_automute: bool = False
    disable_particles: bool = False
    color_scheme: str = "dark"  # dark, light, system


@dataclass
class AppConfig:
    settings: GlobalSettings = field(default_factory=GlobalSettings)
    monitors: dict[str, MonitorAssignment] = field(default_factory=dict)
