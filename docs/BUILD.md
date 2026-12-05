# Download, Build & RPM Packaging Guide

Back to [README](../README.md) · See also [GUI & CLI Reference](CLI.md)

---

## 1. Prerequisites

### Steam Wallpaper Engine Assets
You **must own and install Wallpaper Engine** via Steam to provide the shared `assets` directory. The engine and GUI automatically detect Steam installations in:

```text
~/.steam/steam/steamapps/common/wallpaper_engine/assets
~/.local/share/Steam/steamapps/common/wallpaper_engine/assets
~/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/wallpaper_engine/assets
~/snap/steam/common/.local/share/Steam/steamapps/common/wallpaper_engine/assets
```

You can also specify a custom path with `--assets-dir <path>` or via the GUI's **Settings → Paths** tab.

---

### System Dependencies

#### openSUSE Tumbleweed (Engine + GTK4 GUI + RPM Build)
```bash
sudo zypper install \
  gcc-c++ cmake make git rpm-build \
  libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel libXxf86vm-devel \
  Mesa-libGL-devel glew-devel freeglut-devel glm-devel glfw-devel \
  libSDL2-devel liblz4-devel zlib-devel freetype2-devel \
  ffmpeg-7-libavcodec-devel ffmpeg-7-libavformat-devel ffmpeg-7-libavutil-devel \
  ffmpeg-7-libswscale-devel ffmpeg-7-libswresample-devel \
  mpv-devel libpulse-devel dbus-1-devel \
  python3 python3-gobject python3-pycairo \
  typelib-1_0-Gtk-4_0 typelib-1_0-Adw-1 typelib-1_0-Pango-1_0 typelib-1_0-GdkPixbuf-2_0 \
  xrandr
```

#### Ubuntu 24.04 (Engine + GTK4 GUI)
```bash
sudo apt-get update
sudo apt-get install \
  build-essential cmake git \
  libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev libglew-dev \
  freeglut3-dev libsdl2-dev liblz4-dev libavcodec-dev libavformat-dev libavutil-dev \
  libswscale-dev libxxf86vm-dev libglm-dev libglfw3-dev libmpv-dev mpv libmpv2 \
  libpulse-dev libpulse0 libfftw3-dev libfreetype-dev libdbus-1-dev \
  python3-gi python3-gi-cairo gir1.2-gtk-4.0 gir1.2-adw-1 x11-xserver-utils
```

#### Fedora (Engine + GTK4 GUI)
```bash
sudo dnf install \
  gcc g++ cmake git \
  libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel \
  mesa-libGL-devel glew-devel freeglut-devel SDL2-devel lz4-devel \
  ffmpeg ffmpeg-free-devel libXxf86vm-devel glm-devel glfw-devel \
  mpv mpv-devel pulseaudio-libs-devel fftw-devel freetype-devel dbus-devel \
  python3-gobject python3-cairo gtk4 libadwaita xrandr
```

---

## 2. Clone & Build from Source

```bash
git clone --recurse-submodules https://github.com/weizijun2004/linux-wallpaperengine.git
cd linux-wallpaperengine

cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target linux-wallpaperengine -j"$(nproc)"
```

> CMake automatically downloads the matching CEF (Chromium Embedded Framework) runtime into `build/cef/` during configure.

Launch the GTK4 frontend directly from the build tree:

```bash
./run-gui.sh
```

---

## 3. Build & Install RPM on openSUSE (`zypper`)

Build a self-contained RPM (bundles the stripped engine, private CEF runtime with `$ORIGIN` RPATH, GTK4 GUI, `--restore` CLI, desktop entry, and icon):

```bash
./packaging/build-rpm.sh
```

Optional custom version / release:

```bash
./packaging/build-rpm.sh 1.0.0 2
```

Install or upgrade via `zypper`:

```bash
sudo zypper --no-refresh install --allow-unsigned-rpm ./dist/linux-wallpaperengine-1.0.0-2.x86_64.rpm
```

Query or uninstall later:

```bash
zypper info linux-wallpaperengine
sudo zypper remove linux-wallpaperengine
```

### Installed Package Layout
- `/usr/bin/linux-wallpaperengine-gui` — GTK4 frontend & headless `--restore` CLI
- `/usr/bin/linux-wallpaperengine` — Engine CLI wrapper
- `/usr/lib64/linux-wallpaperengine/` — Engine binary & private CEF runtime
- `/usr/share/linux-wallpaperengine-gui/` — Python GTK4 frontend modules
- `/usr/share/applications/io.github.linux_wallpaperengine.gui.desktop` — App launcher entry
- `/usr/share/icons/hicolor/scalable/apps/io.github.linux_wallpaperengine.gui.svg` — Application icon
