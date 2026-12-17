#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ -z "${XDG_SESSION_TYPE:-}" ]]; then
    if [[ -n "${WAYLAND_DISPLAY:-}" ]]; then
        export XDG_SESSION_TYPE="wayland"
    else
        export XDG_SESSION_TYPE="x11"
    fi
fi
export GDK_DEBUG="${GDK_DEBUG:-no-portals}"
export __GL_THREADED_OPTIMIZATIONS="${__GL_THREADED_OPTIMIZATIONS:-0}"

exec python3 "${SCRIPT_DIR}/gui/cli.py" "$@"
