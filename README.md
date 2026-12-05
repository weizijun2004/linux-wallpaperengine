<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue.svg" alt="License: GPL-3.0-or-later" /></a>
  <a href="https://github.com/Almamu/linux-wallpaperengine"><img src="https://img.shields.io/badge/Fork%20of-Almamu%2Flinux--wallpaperengine-green" alt="Fork of Almamu/linux-wallpaperengine" /></a>
</p>

# Linux Wallpaper Engine (Enhanced X11 + GTK4 GUI Fork)

> **Fork & Upstream Attribution**
>
> This repository is a modified fork of [**Almamu/linux-wallpaperengine**](https://github.com/Almamu/linux-wallpaperengine), branched from upstream commit [`a0ddce5`](https://github.com/Almamu/linux-wallpaperengine/commit/a0ddce5).
> All credit for the original engine architecture, OpenGL renderer, asset loaders, and Wayland/X11 foundation belongs to [@Almamu](https://github.com/Almamu) and the [upstream contributors](https://github.com/Almamu/linux-wallpaperengine/graphs/contributors).
> Distributed under the original **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** — see [LICENSE](LICENSE).

Run **Steam Wallpaper Engine** live wallpapers (Scene, Video, and Web) on Linux with expanded interactive wallpaper compatibility, a native **GTK4 / Libadwaita** multi-monitor manager, a **`nitrogen --restore`-style** autostart command, and **openSUSE Tumbleweed RPM** packaging.

---

## ✨ What's New in This Fork

- **X11 GPU Desktop-Window Mode & Input**: Renders into per-monitor `_NET_WM_WINDOW_TYPE_DESKTOP` windows (`--x11-mode desktop|root`) compatible with `i3`, `xfce4-panel`, and `picom`, plus `--mouse-passthrough` and EWMH fullscreen detection.
- **Broader Scene / Web / Audio Compatibility**:
  - `CText`: FreeType UTF-8/CJK fallback, 300 DPI (`300/72`) point-size scaling, and glyph-content alignment.
  - `CImage` / `CParticle`: `.mdl` puppet skeletal animations, timeline frame-0 evaluation, parallax anchoring fixes, and ropetrail/control-point/collision fixes.
  - `CWeb` (CEF 135): Early subprocess entry, full output viewport sizing, and property parsing fixes.
  - `SceneScript` (QuickJS): Expanded `shared`, `engine`, `input`, `thisScene`, `thisLayer` getters/setters, `Vec2/3/4`, `WEColor`, `WEMath`, and `scriptProperties`.
  - Interactive `CSound`/`AudioStream`, MPRIS2 D-Bus cover art, and deterministic exit teardown.
- **Native GTK4 / Libadwaita GUI & Headless Restore**: Visual `xrandr` monitor map, per-monitor scaling/FPS/audio/properties, animated & live previews, multi-folder scanning, background persistence after closing the window, and `linux-wallpaperengine-gui --restore` for session autostart.
- **openSUSE RPM Packaging**: Self-contained `.rpm` spec and build script under [packaging/rpm/](packaging/rpm/) for native `zypper` management.

---

## 📚 Documentation

- **[Download, Build & RPM Packaging Guide](docs/BUILD.md)** — Steam assets setup, distro dependencies (openSUSE / Ubuntu / Fedora), building from source, and building/installing the `.rpm` via `zypper`.
- **[GUI, Autostart & CLI Reference](docs/CLI.md)** — `linux-wallpaperengine-gui` (`--restore`, `--status`, `--stop`), i3 autostart config, engine CLI options, examples, and X11/NVIDIA notes.

---

## ⚡ Quick Start

```bash
# Build from source & launch GUI
git clone --recurse-submodules https://github.com/weizijun2004/linux-wallpaperengine.git
cd linux-wallpaperengine
./packaging/build-rpm.sh   # or cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
./run-gui.sh
```

For i3 autostart (restores your last GUI layout on login, just like `nitrogen --restore`):

```text
exec --no-startup-id linux-wallpaperengine-gui --restore
```

---

## 📄 Upstream & License

- **Upstream**: [Almamu/linux-wallpaperengine](https://github.com/Almamu/linux-wallpaperengine)
- **License**: [GPL-3.0-or-later](LICENSE)
