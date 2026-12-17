%define debug_package %{nil}
%global _build_id_links none
%global _binary_payload w6T0.zstdio

# Keep bundled CEF & internal engine libraries private so zypper never sees
# false Provides (like ANGLE libEGL.so) or unresolved internal Requires.
%global __provides_exclude_from ^%{_libdir}/linux-wallpaperengine/.*$
%global __requires_exclude ^(libcef[.]so|liblinux-wallpaperengine-lib[.]so|libkissfft-float[.]so|libEGL[.]so[(]|libGLESv2[.]so[(]|libvk_swiftshader[.]so).*$

Name:           linux-wallpaperengine
Version:        %{?pkg_version}%{!?pkg_version:1.0.0}
Release:        %{?pkg_release}%{!?pkg_release:10}
Summary:        Steam Wallpaper Engine renderer and GTK4 multi-monitor manager for Linux
License:        GPL-3.0-or-later
URL:            https://github.com/Almamu/linux-wallpaperengine
ExclusiveArch:  x86_64

Provides:       linux-wallpaperengine-gui = %{version}-%{release}

Requires:       python3
Requires:       python3-gobject
Requires:       python3-pycairo
Requires:       typelib(Adw) = 1
Requires:       typelib(Gtk) = 4.0
Requires:       typelib(PangoCairo) = 1.0
Requires:       typelib(GdkPixbuf) = 2.0
Recommends:     xrandr
Recommends:     wlr-randr

%description
Linux Wallpaper Engine with enhanced SceneScript, Puppet, CText, Web (CEF),
native Wayland (wlr-layer-shell) and X11 desktop-window support, bundled with a
native GTK4/Libadwaita multi-monitor frontend and a nitrogen-style headless
restore command (linux-wallpaperengine-gui --restore) for session autostart.

%prep
# Built from pre-compiled local workspace passed via --define "workspace_dir ..."

%build
# Engine already compiled via CMake in %{?build_dir}%{!?build_dir:%{workspace_dir}/build}

%install
rm -rf %{buildroot}

ENGINE_DIR="%{buildroot}%{_libdir}/linux-wallpaperengine"
GUI_DIR="%{buildroot}%{_datadir}/linux-wallpaperengine-gui"

install -d "${ENGINE_DIR}"
install -d "${GUI_DIR}/widgets"
install -d "%{buildroot}%{_bindir}"
install -d "%{buildroot}%{_datadir}/applications"
install -d "%{buildroot}%{_datadir}/icons/hicolor/scalable/apps"

# 1. Install engine binary, internal libs, kissfft, and CEF runtime via CMake install
#    (CMake automatically rewrites RUNPATH to $ORIGIN:$ORIGIN/lib:$ORIGIN/lib64)
BUILD_DIR="%{?build_dir}%{!?build_dir:%{workspace_dir}/build}"
cmake -DCMAKE_INSTALL_LOCAL_ONLY=1 -DCMAKE_INSTALL_PREFIX="${ENGINE_DIR}" \
    -P "${BUILD_DIR}/cmake_install.cmake"
cmake -DCMAKE_INSTALL_LOCAL_ONLY=1 -DCMAKE_INSTALL_PREFIX="${ENGINE_DIR}" \
    -P "${BUILD_DIR}/kissfft/cmake_install.cmake"

# Remove unused build-time dev/static artifacts installed by subprojects
rm -rf \
    "${ENGINE_DIR}/include" \
    "${ENGINE_DIR}/share" \
    "${ENGINE_DIR}/extensions" \
    "${ENGINE_DIR}/lib64/cmake" \
    "${ENGINE_DIR}/lib64/pkgconfig" \
    "${ENGINE_DIR}/lib/cmake" \
    "${ENGINE_DIR}/lib/pkgconfig" \
    "${ENGINE_DIR}/bin"
find "${ENGINE_DIR}" -maxdepth 3 -name "*.a" -delete
find "${ENGINE_DIR}" -maxdepth 3 -name "*.h" -delete
find "${ENGINE_DIR}" -maxdepth 3 -name "*.hpp" -delete

# Ensure no setuid bit on chrome-sandbox (forbidden by openSUSE brp checks)
if [ -f "${ENGINE_DIR}/chrome-sandbox" ]; then
    chmod 0755 "${ENGINE_DIR}/chrome-sandbox"
fi

# Strip debug info to keep RPM lean (~250 MB instead of ~1.4 GB)
strip --strip-all "${ENGINE_DIR}/linux-wallpaperengine" || true
for sofile in \
    "${ENGINE_DIR}/liblinux-wallpaperengine-lib.so" \
    "${ENGINE_DIR}/libcef.so" \
    "${ENGINE_DIR}/libEGL.so" \
    "${ENGINE_DIR}/libGLESv2.so" \
    "${ENGINE_DIR}/libvk_swiftshader.so" \
    "${ENGINE_DIR}"/lib64/libkissfft-float.so.*.*; do
    if [ -f "${sofile}" ]; then
        strip --strip-unneeded "${sofile}" || true
    fi
done

# 2. Install GTK4 GUI + headless --restore CLI
install -m 0644 "%{workspace_dir}"/gui/*.py "${GUI_DIR}/"
install -m 0644 "%{workspace_dir}"/gui/widgets/*.py "${GUI_DIR}/widgets/"
chmod 0755 "${GUI_DIR}/cli.py" "${GUI_DIR}/main.py"
python3 -m compileall -q -f -d "%{_datadir}/linux-wallpaperengine-gui" "${GUI_DIR}"

# 3. Install /usr/bin wrappers (expand %%{_libdir}/%%{_datadir} instead of hardcoding /usr/lib64)
cat > "%{buildroot}%{_bindir}/linux-wallpaperengine" << EOF
#!/usr/bin/env bash
if [[ -z "\${XDG_SESSION_TYPE:-}" ]]; then
    if [[ -n "\${WAYLAND_DISPLAY:-}" || -n "\${NIRI_SOCKET:-}" || -n "\${HYPRLAND_INSTANCE_SIGNATURE:-}" || -n "\${SWAYSOCK:-}" ]]; then
        export XDG_SESSION_TYPE="wayland"
    else
        export XDG_SESSION_TYPE="x11"
    fi
fi
export __GL_THREADED_OPTIMIZATIONS="\${__GL_THREADED_OPTIMIZATIONS:-0}"
exec %{_libdir}/linux-wallpaperengine/linux-wallpaperengine "\$@"
EOF
chmod 0755 "%{buildroot}%{_bindir}/linux-wallpaperengine"

cat > "%{buildroot}%{_bindir}/linux-wallpaperengine-gui" << EOF
#!/usr/bin/env bash
if [[ -z "\${XDG_SESSION_TYPE:-}" ]]; then
    if [[ -n "\${WAYLAND_DISPLAY:-}" || -n "\${NIRI_SOCKET:-}" || -n "\${HYPRLAND_INSTANCE_SIGNATURE:-}" || -n "\${SWAYSOCK:-}" ]]; then
        export XDG_SESSION_TYPE="wayland"
    fi
fi
export __GL_THREADED_OPTIMIZATIONS="\${__GL_THREADED_OPTIMIZATIONS:-0}"
exec python3 %{_datadir}/linux-wallpaperengine-gui/cli.py "\$@"
EOF
chmod 0755 "%{buildroot}%{_bindir}/linux-wallpaperengine-gui"

# 4. Install desktop launcher & icon
install -m 0644 "%{workspace_dir}/packaging/rpm/io.github.linux_wallpaperengine.gui.desktop" \
    "%{buildroot}%{_datadir}/applications/io.github.linux_wallpaperengine.gui.desktop"
install -m 0644 "%{workspace_dir}/packaging/rpm/io.github.linux_wallpaperengine.gui.svg" \
    "%{buildroot}%{_datadir}/icons/hicolor/scalable/apps/io.github.linux_wallpaperengine.gui.svg"

%files
%{_bindir}/linux-wallpaperengine
%{_bindir}/linux-wallpaperengine-gui
%{_libdir}/linux-wallpaperengine
%{_datadir}/linux-wallpaperengine-gui
%{_datadir}/applications/io.github.linux_wallpaperengine.gui.desktop
%{_datadir}/icons/hicolor/scalable/apps/io.github.linux_wallpaperengine.gui.svg

%changelog
* Thu Dec 17 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-10
- Architecture & stability overhaul (Stages 1-4):
  - Unified poll() + signalfd event loop, pause-aware SimClock, and shared-wl_display
    Wayland fullscreen detector with proper EGL/buffer-scale commit order.
  - Event-driven PipeWire/PulseAudio automute & visualizer, thread-safe SDL audio,
    safe D-Bus MPRIS2 disconnect handling, and hardened JSON/binary/texture parsers.
  - Real _rt_FullDepthBuffer, RAII CPass/ShaderUnit/ScriptEngine safety, MPV zero-copy
    Wayland/X11 hwdec + mpv_render_context_update(), CEF WasHidden & dirty-rect uploads,
    dual-layer shader transpile cache, lazy CImage FBOs, and Wayland/X11 mouse Y fix.
  - Async GTK4 GUI (non-blocking apply/stop/scan/preview/MonitorMap), GDK4 monitor
    hotplug, flock atomic config/PID state with PID start-time verification, EDID-first
    monitor matching, Pango escaping, and native xdg-desktop-portal support.

* Thu Dec 17 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-9
- Fix Wayland output hotplug and DPMS sleep/wake recovery: handle
  wl_registry.global_remove and newly advertised wl_output globals by
  cleanly detaching/recreating wlr-layer-shell EGL surfaces and restarting
  frame callbacks when a monitor disconnects during idle standby and wakes up.
- Prevent wl_output.mode from overwriting rotated logical sizes after
  layer-surface configure and clean up cursor theme/surface/callback resources
  on layer close or driver teardown.

* Wed Dec 16 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-8
- Native Wayland (wlroots / Niri / Hyprland / Sway) support across GUI,
  --restore CLI, and wrappers: detect Wayland outputs via compositor IPC,
  wlr-randr, GDK4, or DRM sysfs without calling XWayland xrandr.
- Cross-session monitor identity matching via EDID serial/model and connector
  aliases (seamlessly maps e.g. X11 HDMI-1 <-> Wayland HDMI-A-2 in config.json).
- Expose Wayland --layer (default: background), --fullscreen-pause-only-active,
  --fullscreen-pause-ignore-appid, and --hwdec in GUI settings and EngineManager;
  avoid X11-only flags and root-pixmap branches under Wayland.
- Harden Wayland C++ backend: per-monitor fullscreen pause via wl_output +
  output_enter/output_leave, safe wl_output/toplevel protocol version clamping,
  graceful XCURSOR fallback, and WAYLAND_DISPLAY session auto-detection.

* Sat Dec 12 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-7
- Make X11 fullscreen detection per-monitor aware (via XTranslateCoordinates)
  and cache EWMH atoms so fullscreen on one monitor does not pause other monitors.
- Fix paused loop busy-wait (250 us -> 50 ms), keep polling GLFW events while
  paused, and re-blit the last rendered frame on window refresh/Expose so
  compositor unredirect -> re-redirect never leaves black/ghosted backgrounds.
- Preserve #if/#ifdef guards for conditional #include directives in ShaderUnit
  (fixes SOFTBLEND_DEPTH_SAMPLER undeclared errors in particle shaders).

* Sat Dec 05 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-6
- Support MDLV0021/MDLV0023 puppet models (submesh/extra tables before MDLS)
  and MDLA0005/MDLA0006 multi-animation trailers in CImage.
- Fix ColorBuilder treating normalized integer colors like "1 1 1" as 0-255
  RGB (turning default white borders and text black).
- Instantiate empty scene transform-group objects as ScriptableObject so
  group origin/scale scripts run cleanly.

* Sat Dec 05 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-5
- Fix MPRIS2 media integration and SceneScript album art dispatch: detect
  paused players on startup, dispatch initial media properties and
  $mediaThumbnail to scripts after init, separate metadata/thumbnail
  notifications to avoid 2-second transition flicker, handle player
  switch/exit via NameOwnerChanged, and support data: base64 covers.

* Sat Dec 05 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-4
- Add 3D perspective scene camera support (orthogonalprojection: null,
  default camera object framing, back-to-front depth sorting, and
  perspective-aware CImage/CText/CParticle rendering).

* Sat Dec 05 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-3
- Display wallpaper native resolution, aspect ratio, and per-monitor
  compatibility hints in the GTK4 GUI cards and inspector (plus search
  support for resolution/orientation keywords).
- Automatically pass --clamp border when scaling mode is fit to render clean
  letterbox bars instead of edge pixel smearing.

* Sat Dec 05 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-2
- Always keep active wallpapers running in background after closing the GUI
  window (ignore legacy keep_running_on_close=false config values).

* Sat Dec 05 2026 Linux Wallpaper Engine Fork <noreply@github.com> - 1.0.0-1
- Initial openSUSE Tumbleweed RPM bundle with upgraded linux-wallpaperengine,
  GTK4/Libadwaita multi-monitor GUI, and headless --restore CLI.
