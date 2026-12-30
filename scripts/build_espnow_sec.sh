#!/bin/bash
# Build espnow_sec host selftest binary and optional aarch64 static device binary.
# Usage:
#   scripts/build_espnow_sec.sh [kernel-source-root]
# Example:
#   scripts/build_espnow_sec.sh /path/to/linux
# If kernel-source-root is omitted, the host build still works; the aarch64
# build needs include/uapi/linux/nl80211.h from the kernel header tree.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC="$ROOT/src/espnow_sec.c"
KINC="${1:-}"
EXTRA=""
if [ -n "$KINC" ]; then
    EXTRA="-I$KINC/include/uapi"
fi

gcc -O2 -Wall -Wextra -o "$ROOT/espnow_sec_host" "$SRC" $EXTRA
"$ROOT/espnow_sec_host" selftest

if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
    aarch64-linux-gnu-gcc -O2 -Wall -Wextra -static $EXTRA "$SRC" -o "$ROOT/espnow_sec"
    ls -l "$ROOT/espnow_sec"
    md5sum "$ROOT/espnow_sec"
else
    echo "aarch64-linux-gnu-gcc not found; skipped device binary" >&2
fi
