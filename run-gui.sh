#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

export XDG_SESSION_TYPE="${XDG_SESSION_TYPE:-x11}"
export GDK_DEBUG="${GDK_DEBUG:-no-portals}"
export __GL_THREADED_OPTIMIZATIONS=0

exec python3 "${SCRIPT_DIR}/gui/cli.py" "$@"
