#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ -z "${XDG_SESSION_TYPE:-}" ]]; then
    if [[ -n "${WAYLAND_DISPLAY:-}" || -n "${NIRI_SOCKET:-}" || -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" || -n "${SWAYSOCK:-}" ]]; then
        export XDG_SESSION_TYPE="wayland"
    fi
fi
export __GL_THREADED_OPTIMIZATIONS="${__GL_THREADED_OPTIMIZATIONS:-0}"

exec python3 "${SCRIPT_DIR}/gui/cli.py" "$@"
