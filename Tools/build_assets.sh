#!/usr/bin/env sh
# Rebuild ROG_ANIMATION.ROGPAK from an MP4 using the Python pipeline.
# Usage: Tools/build_assets.sh [--input /path/to/video.mp4] [--output Assets/ROG_ANIMATION.ROGPAK] [pipeline options]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 "$SCRIPT_DIR/build_assets.py" "$@"
