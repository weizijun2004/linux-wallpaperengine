# GUI, Autostart & CLI Reference

Back to [README](../README.md) · See also [Download, Build & RPM Guide](BUILD.md)

---

## 1. Frontend & Session Restore CLI (`linux-wallpaperengine-gui`)

After installing the RPM (or via `./run-gui.sh` when running from source):

| Command | Description |
|---------|-------------|
| `linux-wallpaperengine-gui` | Open the GTK4 / Libadwaita multi-monitor wallpaper manager |
| `linux-wallpaperengine-gui --restore` | Headlessly apply the last saved multi-monitor wallpaper layout in the background |
| `linux-wallpaperengine-gui --restore --delay 2` | Wait 2 seconds before restoring (useful if `xrandr` layout scripts run on login) |
| `linux-wallpaperengine-gui --status` | Show currently running background wallpapers and their PIDs |
| `linux-wallpaperengine-gui --stop` | Stop all background wallpapers launched by the manager |
| `linux-wallpaperengine-gui --version` | Print version |

Closing the GUI window always keeps applied wallpapers running in detached background sessions. Configuration and PID tracking live in `~/.config/linux-wallpaperengine-gui/`.

### Autostart (Wayland & X11)
`linux-wallpaperengine-gui --restore` works identically on both **Wayland** (Niri, Hyprland, Sway, wlroots) and **X11** (i3, XFCE, etc.), automatically detecting outputs and matching physical monitors via EDID/aliases across sessions:

- **Niri** (`~/.config/niri/config.kdl`):
  ```kdl
  spawn-at-startup "linux-wallpaperengine-gui" "--restore"
  ```
- **Hyprland** (`~/.config/hypr/hyprland.conf`):
  ```text
  exec-once = linux-wallpaperengine-gui --restore
  ```
- **Sway** (`~/.config/sway/config`):
  ```text
  exec linux-wallpaperengine-gui --restore
  ```
- **i3 / X11** (`~/.config/i3/config`):
  ```text
  exec --no-startup-id linux-wallpaperengine-gui --restore
  ```

---

## 2. Engine CLI (`linux-wallpaperengine`)

Basic syntax:

```bash
linux-wallpaperengine [options] <background_id_or_path>
```

You can pass either a Steam Workshop ID (e.g. `2869756943`) or a path to a wallpaper folder containing `project.json`.

### Common Options

| Option | Description |
|--------|-------------|
| `--layer <background\|bottom\|top\|overlay>` | **Wayland**: `wlr-layer-shell` layer (GUI defaults to `background`; engine CLI defaults to `bottom`) |
| `--x11-mode <desktop\|root>` | **X11**: `desktop` (default, GPU desktop window compatible with `picom`/i3) or `root` (legacy root pixmap) |
| `--mouse-passthrough` | Pass mouse clicks to interactive desktop wallpapers even when windows cover the desktop |
| `--screen-root <screen>` | Set wallpaper on a specific XRandr / Wayland output (e.g. `DP-2`, `HDMI-1`) |
| `--screen-span <s1>,<s2>,...` | Stretch a single wallpaper across multiple screens |
| `--bg <id/path>` | Assign a wallpaper to the preceding `--screen-root` / `--screen-span` |
| `--scaling <mode>` | `fill`, `fit`, `stretch`, or `default` |
| `--clamping <mode>` | `clamp`, `border`, or `repeat` |
| `--window <XxYxWxH>` | Run in a standalone preview window |
| `--fps <val>` | Limit frame rate |
| `--silent` | Mute background audio |
| `--volume <val>` | Set audio volume (`0`–`128`) |
| `--noautomute` | Keep audio playing when other applications play audio |
| `--no-audio-processing` | Disable audio-reactive FFT processing |
| `--hwdec <mode>` | `libmpv` hardware decoding: `auto`, `nvdec-copy`, or `no` |
| `--assets-dir <path>` | Custom path to Steam Wallpaper Engine `assets` directory |
| `--list-properties` | List customizable properties of a wallpaper |
| `--set-property name=value` | Override a specific wallpaper property |
| `--disable-mouse` | Disable mouse interaction |
| `--disable-parallax` | Disable camera parallax |
| `--disable-particles` | Disable particle systems |
| `--no-fullscreen-pause` | Keep rendering when fullscreen windows are active |
| `--fullscreen-pause-only-active` | Wayland only: pause only when a fullscreen window is active |
| `--fullscreen-pause-ignore-appid <val>` | Wayland only: ignore fullscreen windows whose `app_id` contains `<val>` |
| `--screenshot <file>` | Capture a screenshot (`PNG`, `JPEG`, `BMP`) |
| `--screenshot-delay <frames>` | Number of frames to render before capturing screenshot |

---

## 3. Examples

```bash
# Single monitor in X11 GPU desktop-window mode
linux-wallpaperengine --screen-root DP-2 --scaling fill --fps 30 2869756943

# Independent dual-monitor setup (landscape + portrait)
linux-wallpaperengine --screen-root DP-2 --scaling fill --bg 2370927443 &
linux-wallpaperengine --screen-root HDMI-1 --scaling fill --silent --bg 2869756943 &

# Stretch one wallpaper across multiple monitors
linux-wallpaperengine --scaling fill --screen-span DP-2,HDMI-1 --bg 2370927443

# Windowed preview
linux-wallpaperengine --window 100x100x1280x720 2370927443

# Inspect & override wallpaper properties
linux-wallpaperengine --list-properties 2370927443
linux-wallpaperengine --set-property bloom=1 2370927443

# Capture a screenshot (useful for pywal / color schemes)
linux-wallpaperengine --screenshot ~/wallpaper.png --screenshot-delay 30 2370927443
```

---

## 4. Platform Notes

- **X11 + Compositor (`picom` / `i3` / `xfce4-panel`)**: Use the default `--x11-mode desktop`, which renders into an OpenGL `_NET_WM_WINDOW_TYPE_DESKTOP` window behind normal windows and panels. Use `--x11-mode root` only if you specifically need legacy root-pixmap rendering without a compositor.
- **Wayland**: Works with compositors supporting `wlr-layer-shell-unstable-v1` and `xdg-output-unstable-v1` (Sway, Hyprland, Niri, River, LabWC, Wayfire, etc.). On Niri, pair `--layer background` with `layer-rule { match namespace="^linux-wallpaperengine$"; place-within-backdrop true; }` and `layout { background-color "transparent"; }`.
- **NVIDIA**: On X11 with proprietary NVIDIA drivers, setting `__GL_THREADED_OPTIMIZATIONS=0` prevents GLFW/OpenGL deadlocks (automatically set by the packaged `/usr/bin/linux-wallpaperengine` and `/usr/bin/linux-wallpaperengine-gui` wrappers).
