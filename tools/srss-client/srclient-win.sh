#!/bin/sh
# srclient-win.sh — srclient for Windows (7 and newer, x64): cross-build with MinGW-w64
# (Debian: apt install gcc-mingw-w64-x86-64 gettext) and a folder to copy as it is:
#   OUT/srclient.exe                         the program (static, no DLLs needed)
#   OUT/srusb.exe                            USB drives and folders to the session (the window starts it)
#   OUT/locale/LANG/LC_MESSAGES/srclient.mo  translations (po/LANG.po)
#   OUT/doc/dtu-codes.LANG.html              the DTU codes (the status bar code opens it)
# Usage: srclient-win.sh [OUT]   (default build/srss-client-win)
set -e
SRC_DIR=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$SRC_DIR/../../build/srss-client-win}
CC=${CC:-x86_64-w64-mingw32-gcc}
command -v "$CC" >/dev/null || { echo "$CC not found (apt install gcc-mingw-w64-x86-64)" >&2; exit 1; }
mkdir -p "$OUT/doc"
RES=$(mktemp --suffix=.o)                  # the icon (srclient.rc: icons/srclient.ico, mkicon.py)
(cd "$SRC_DIR" && ${CC%gcc}windres srclient.rc -O coff -o "$RES")
$CC -O2 -Wall -Wno-format-truncation -static -mwindows -o "$OUT/srclient.exe" "$SRC_DIR/srclient.c" "$RES" \
    -lws2_32 -liphlpapi -lwinmm -lcomctl32 -lgdi32 -luser32 -lshell32 -lole32 -ladvapi32 -lsetupapi
$CC -O2 -Wall -Wno-format-truncation -static -o "$OUT/srusb.exe" "$SRC_DIR/srusb.c" -lws2_32 -lsetupapi -lcfgmgr32
rm -f "$RES"
for po in "$SRC_DIR"/po/*.po; do
    [ -f "$po" ] || continue
    mo=$OUT/locale/$(basename "$po" .po)/LC_MESSAGES/srclient.mo
    mkdir -p "$(dirname "$mo")"
    msgfmt -c -o "$mo" "$po" || echo "msgfmt $po failed, the window stays in English" >&2
done
cp "$SRC_DIR"/doc/dtu-codes.*.html "$OUT/doc/"
echo "$OUT"
