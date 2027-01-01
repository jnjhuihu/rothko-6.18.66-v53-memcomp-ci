#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
mode=overlay
case "$1" in
    --patch) mode=patch; shift ;;
    --check) mode=check; shift ;;
    --verify) mode=verify; shift ;;
esac
python3 "$HERE/manage.py" "$mode" "$1"
