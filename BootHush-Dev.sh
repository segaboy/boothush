#!/bin/sh
# Run with sh ./BootHush-Dev.sh from the checkout, or use an absolute path.
set -eu
exec "${BOOTHUSH_PYTHON:-python3}" -I -B "$(dirname -- "$0")/scripts/dev_launcher.py" "$@"
