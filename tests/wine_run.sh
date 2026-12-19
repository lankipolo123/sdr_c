#!/bin/bash
# TEST-ONLY: build the app + the fake Transit.dll into OUTDIR and start it
# under Wine on a virtual display, so it can be screenshotted and clicked
# (xdotool) without Windows or real hardware. Nothing here is shipped.
#
#   tests/wine_run.sh OUTDIR [present=1] [send_code=0] [password=secret] [nopw]
#
# Then e.g.:  DISPLAY=:99 import -window root shot.png
# The fake rack is re-scripted by editing OUTDIR/fake_transit.ini (see
# tests/fake_transit.c); what the app sent lands in OUTDIR/fake_transit_sent.log.
#
# Wine is started with a scrubbed environment (env -i): in the Claude
# sandbox some inherited variable makes wine abort with
# "free(): invalid pointer" before it even starts.
set -e
OUT=${1:?usage: tests/wine_run.sh OUTDIR [present] [send_code] [password] [nopw]}
PRESENT=${2:-1}
SEND_CODE=${3:-0}
PASSWORD=${4:-secret}
NOPW=${5:-}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$OUT/dll"

x86_64-w64-mingw32-windres "$ROOT/src/app.rc" -O coff -o "$OUT/app_res.o"
x86_64-w64-mingw32-gcc -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type -mwindows -Os -s \
  -fno-ident -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -o "$OUT/app.exe" "$ROOT"/src/main.c "$ROOT"/src/connection.c "$ROOT"/src/channels.c "$ROOT"/src/protocol.c \
  "$ROOT"/src/serial_port.c "$ROOT"/src/modbus.c "$ROOT"/src/sensor.c "$ROOT"/src/sensor_log.c \
  "$ROOT"/src/sensor_shared.c "$ROOT"/src/transit_dll.c "$OUT/app_res.o" \
  -ladvapi32 -lgdi32 -luser32 -lmsimg32 -lgdiplus -lsetupapi -lwinmm

FAKE_FLAGS=""
[ "$NOPW" = "nopw" ] && FAKE_FLAGS="-DFAKE_NO_PASSWORD_EXPORT"
x86_64-w64-mingw32-gcc -shared -O2 $FAKE_FLAGS -o "$OUT/dll/Transit.dll" "$ROOT/tests/fake_transit.c"

printf '[fake]\r\npresent=%s\r\nsend_code=%s\r\npassword=%s\r\n' "$PRESENT" "$SEND_CODE" "$PASSWORD" > "$OUT/fake_transit.ini"
rm -f "$OUT/fake_transit_sent.log"

if ! DISPLAY=:99 xdpyinfo >/dev/null 2>&1; then
  (Xvfb :99 -screen 0 1920x1200x24 >/dev/null 2>&1 &)
  sleep 2
fi
WINE_ENV="HOME=/root PATH=/usr/bin:/bin DISPLAY=:99 WINEPREFIX=${WINEPREFIX:-/root/.wine} WINEDEBUG=-all"
if [ ! -d "${WINEPREFIX:-/root/.wine}/drive_c" ]; then
  env -i $WINE_ENV /usr/lib/wine/wine64 wineboot --init >/dev/null 2>&1
fi
cd "$OUT"
(env -i $WINE_ENV /usr/lib/wine/wine64 app.exe >/dev/null 2>&1 &)
echo "started app.exe from $OUT"
