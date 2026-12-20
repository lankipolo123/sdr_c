#!/bin/bash
# TEST-ONLY (Linux): starts the real app on a virtual screen (Xvfb) with a
# fake rack and fake temperature sensors on virtual serial cables, clicks
# it like a person would (xdotool) and checks the bytes the rack receives.
#   1. startup: connects through libtransit.so, Reset to Default = all 16 units ON
#   2. Unit 1 OFF button, Unit 5 Uplink button (must equal ECM's X#UL5 frame)
#   3. the fake sensors' readings reach the screen (heat map read back)
#   4. window close -> "Turn Off and Close" -> all 16 OFF frames, then exit
# Needs: Xvfb, xdotool, socat, python3, ImageMagick (import), gcc + libX11.
# Run from linux/ after make:  ./app/tests/gui_test.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
LINUX=$(cd "$HERE/../.." && pwd)
WORK=$(mktemp -d)
DISP=:97
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; rm -rf "$WORK"; }
trap cleanup EXIT
fail=0
ok()  { echo "PASS $1"; }
bad() { echo "FAIL $1"; fail=1; }
rack_bytes() { tr -s ' \n' ' ' < "$WORK/rack.log" 2>/dev/null | sed 's/ $//'; }

gcc -o "$WORK/xclose" "$HERE/xclose.c" -lX11 || exit 2
Xvfb $DISP -screen 0 1920x1200x24 >/dev/null 2>&1 & PIDS+=($!)
socat pty,raw,echo=0,link="$WORK/rack_app" pty,raw,echo=0,link="$WORK/rack_dev" 2>/dev/null & PIDS+=($!)
socat pty,raw,echo=0,link="$WORK/sen_app" pty,raw,echo=0,link="$WORK/sen_dev" 2>/dev/null & PIDS+=($!)
sleep 1
python3 "$LINUX/core/tests/fake_devices.py" rack "$WORK/rack_dev" "$WORK/rack.log" & PIDS+=($!)
python3 "$LINUX/core/tests/fake_devices.py" sensor "$WORK/sen_dev" & PIDS+=($!)
SPORT=$(readlink -f "$WORK/sen_app")
mkdir -p "$WORK/data"
printf '[Sensor]\nPort=%s\n' "$SPORT" > "$WORK/data/ECMController.ini"
DISPLAY=$DISP ECM_DATA_DIR="$WORK/data" TRANSIT_PORTS="$WORK/rack_app" ECM_EXTRA_PORTS="$SPORT" \
    "$LINUX/build/ECMController" > "$WORK/app.out" 2>&1 & APP=$!
PIDS+=($APP)
sleep 3
WID=$(DISPLAY=$DISP xdotool search --name "^ECM Controller$" | head -1)
DISPLAY=$DISP xdotool windowsize "$WID" 1920 1200 windowmove "$WID" 0 0

# 1 (32 frames, one per 0.3 s)
for _ in $(seq 60); do
    n=$(rack_bytes | grep -o "7E 7E 01 .. 01 01 0A 0D" | wc -l)
    [ "$n" -ge 16 ] && break
    sleep 0.5
done
sleep 1
[ "$n" = 16 ] && ok "startup: connected, Reset to Default turned all 16 units ON" || bad "startup ON frames ($n/16)"
: > "$WORK/rack.log"

# 2 (positions at 1920x1200: cards 346x140 from x=489, y=194)
click() { DISPLAY=$DISP xdotool mousemove "$1" "$2" click 1; sleep 1.5; }
click 619 267
[ "$(rack_bytes)" = "7E 7E 01 01 01 00 0A 0D" ] && ok "Unit 1 OFF button" || bad "Unit 1 OFF ($(rack_bytes))"
: > "$WORK/rack.log"
click 812 421
[ "$(rack_bytes)" = "7E 7E 02 05 05 00 06 D3 03 00 0A 0D" ] && ok "Unit 5 Uplink = ECM's X#UL5 frame" || bad "Unit 5 UL ($(rack_bytes))"
: > "$WORK/rack.log"

# 3: the heat map shows BAY 1 23.4C (white text near the top-left of the map)
DISPLAY=$DISP import -window root "$WORK/shot.png"
if python3 - "$WORK/shot.png" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert('RGB')
# reading text is drawn white; count white pixels in the BAY 1 number box
box = im.crop((793, 40, 860, 62))
white = sum(1 for x in range(box.width) for y in range(box.height) if min(box.getpixel((x, y))) > 230)
sys.exit(0 if white > 20 else 1)
PY
then ok "sensor readings shown on the heat map"; else bad "heat map readings"; fi

# 4
DISPLAY=$DISP "$WORK/xclose" "$WID"
sleep 1.5
DISPLAY=$DISP xdotool key Return
for _ in $(seq 40); do kill -0 $APP 2>/dev/null || break; sleep 0.5; done
n=$(rack_bytes | grep -o "7E 7E 01 .. 01 00 0A 0D" | wc -l)
kill -0 $APP 2>/dev/null && bad "app did not exit" || ok "close -> Turn Off and Close exits"
[ "$n" = 15 ] && ok "every unit still on commanded OFF before exit (15 frames; Unit 1 was already off)" || bad "OFF frames on close ($n)"
grep -q "^Output=" "$WORK/data/ECMController.ini" && ok "last state saved to ECMController.ini" || bad "state not saved"

[ $fail = 0 ] && echo "ALL PASS" || { echo "SOME TESTS FAILED"; cat "$WORK/app.out"; }
exit $fail
