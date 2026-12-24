#!/bin/sh
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SDK=${MUSE_SDK:-"$HERE/../../../esp32/components/muse_apps/sdk"}
CC=${CC:-cc}
SANITIZER_HELPER=${HOST_SANITIZERS_PY:-"$SDK/../../../tests/host_sanitizers.py"}
SAN_FLAGS=
if [ -f "$SANITIZER_HELPER" ] && command -v python3 >/dev/null 2>&1; then
  SAN_FLAGS=$(python3 "$SANITIZER_HELPER")
fi
TMP=${TMPDIR:-/tmp}
TMP=${TMP%/}
OUT=$(mktemp "$TMP/tarot_harness.XXXXXX")
trap 'rm -rf "$OUT" "$OUT.dSYM"' 0 1 2 15
# shellcheck disable=SC2086
"$CC" -std=c11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -O1 -g \
  $SAN_FLAGS -I "$SDK" "$HERE/tarot_harness.c" -o "$OUT" -lm
"$OUT"
