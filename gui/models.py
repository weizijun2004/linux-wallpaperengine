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

    @property
    def is_portrait(self) -> bool:
        return self.height > self.width

    @property
    def orientation_label(self) -> str:
        return "直向" if self.is_portrait else "橫向"

    @property
    def resolution_label(self) -> str:
        return f"{self.width}×{self.height}"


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

    @property
    def is_gif_preview(self) -> bool:
        return self.preview_path.lower().endswith(".gif")


@dataclass
class MonitorAssignment:
    wallpaper_path: str = ""
    scaling: str = "fill"  # fill, fit, stretch, default
    silent: bool = False
    volume: int = 15
    fps: int = 30
    # Nested map: wallpaper_path -> {prop_key: string_override_value}
    property_overrides: dict[str, dict[str, str]] = field(default_factory=dict)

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
