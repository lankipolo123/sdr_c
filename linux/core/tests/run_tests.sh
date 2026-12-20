#!/bin/bash
# TEST-ONLY (Linux): tests for the shared code running natively on Linux.
#   1. core_check: same output as the Windows build (expected/, recorded
#      from the Windows exe) - INI files, text helpers, Modbus, the channel
#      command queue, sensor shared memory, the weekly CSV log
#   2. rack: channel commands -> libtransit.so -> virtual cable -> fake rack
#      gets exactly the app's frames; rack switched off -> app notices
#   3. sensors: ecm-sensor-service reads fake Modbus sensors over a virtual
#      cable and the app side sees the readings through shared memory
# Run from linux/:  make check   (needs gcc, socat, python3)
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
LINUX=$(cd "$HERE/../.." && pwd)
B="$LINUX/build"
WORK=$(mktemp -d)
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; rm -rf "$WORK"; }
trap cleanup EXIT
fail=0
ok()  { echo "PASS $1"; }
bad() { echo "FAIL $1"; fail=1; }
CC="gcc -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type -Os -D_DEFAULT_SOURCE -I$LINUX/../src -I$LINUX/core"
pty_pair() { # $1 $2 = link names; waits until both exist
    socat pty,raw,echo=0,link="$1" pty,raw,echo=0,link="$2" 2>/dev/null &
    PIDS+=($!)
    for _ in $(seq 50); do [ -e "$1" ] && [ -e "$2" ] && return 0; sleep 0.1; done
    return 1
}

# 1
mkdir -p "$WORK/cc"
$CC -o "$WORK/cc/core_check" "$HERE/core_check.c" "$B/libecmcore.a" -ldl -lrt || exit 2
rm -f /dev/shm/ECMControllerSensorShared
(cd "$WORK/cc" && ./core_check | grep -v '^platform:' > out.txt)
if diff -u "$HERE/expected/core_check_windows.txt" "$WORK/cc/out.txt" > "$WORK/cc/diff.txt"; then
    ok "core code gives the same results as on Windows ($(wc -l < "$WORK/cc/out.txt") lines)"
else
    bad "core code differs from Windows:"; cat "$WORK/cc/diff.txt"
fi

# 2
mkdir -p "$WORK/rack/lib"
cp "$B/lib/libtransit.so" "$WORK/rack/lib/"
$CC -o "$WORK/rack/rack_e2e" "$HERE/rack_e2e.c" "$B/libecmcore.a" -ldl -lrt || exit 2
pty_pair "$WORK/app" "$WORK/dev" || exit 2
python3 "$HERE/fake_devices.py" rack "$WORK/dev" "$WORK/rack.log" &
PIDS+=($!)
sleep 0.3
TRANSIT_PORTS="$WORK/app" "$WORK/rack/rack_e2e" "$WORK/rack.log.silent" > "$WORK/sent.txt" 2> "$WORK/rack_err.txt"
sleep 0.3
sent=$(tr -s ' \n' ' ' < "$WORK/sent.txt" | sed 's/ $//')
got=$(tr -s ' \n' ' ' < "$WORK/rack.log" 2>/dev/null | sed 's/ $//')
if [ -n "$sent" ] && [ "$sent" = "$got" ]; then
    ok "rack received exactly the app's frames ($(echo "$sent" | wc -w) bytes)"
else
    bad "rack bytes"; echo "  app sent: $sent"; echo "  rack got: $got"
fi
grep -q "link lost" "$WORK/rack_err.txt" && grep -q "after rack off: connected=0" "$WORK/rack_err.txt" \
    && ok "rack switched off -> app sees the link lost" || { bad "rack off"; cat "$WORK/rack_err.txt"; }

# 3
mkdir -p "$WORK/svc"
$CC -o "$WORK/shared_read" "$HERE/shared_read.c" "$B/libecmcore.a" -ldl -lrt || exit 2
pty_pair "$WORK/s_app" "$WORK/s_dev" || exit 2
python3 "$HERE/fake_devices.py" sensor "$WORK/s_dev" &
PIDS+=($!)
SPORT=$(readlink -f "$WORK/s_app")
printf '[Sensor]\nPort=%s\n' "$SPORT" > "$WORK/svc/ECMController.ini"
rm -f /dev/shm/ECMControllerSensorShared
ECM_DATA_DIR="$WORK/svc" "$B/ecm-sensor-service" > "$WORK/svc.out" 2>&1 &
SVC=$!
PIDS+=($SVC)
sleep 4
want=$'BAY1 online 23.4 C 55.6 %\nBAY2 online 24.0 C 50.0 %\nBAY3 offline no reading\nBAY4 online 31.0 C 47.9 %'
got=$("$WORK/shared_read")
[ "$got" = "$want" ] && ok "sensor service readings reach the app (BAY3 offline as wired)" \
    || { bad "sensor readings"; echo "$got"; cat "$WORK/svc.out"; }
grep -q "^Connected.$" "$WORK/svc.out" && ok "service connected to the port saved in the app's settings" || bad "service connect"
[ -s "$WORK/svc/sensor_log.csv" ] && [ -s "$WORK/svc/sensor_log_state.ini" ] \
    && ok "service started the CSV log in the data folder" || bad "CSV log files"
kill -TERM $SVC; sleep 0.5
grep -q "^Stopped.$" "$WORK/svc.out" && ok "service stops cleanly on SIGTERM" || { bad "service stop"; cat "$WORK/svc.out"; }
sleep 5.2
[ "$("$WORK/shared_read")" = "stale" ] && ok "readings go stale once the service stops (app falls back)" || bad "stale after stop"
printf '[Sensor]\n' > "$WORK/svc/ECMController.ini"
ECM_DATA_DIR="$WORK/svc" timeout 2 "$B/ecm-sensor-service" > "$WORK/svc2.out" 2>&1
grep -q "No sensor port saved" "$WORK/svc2.out" && ! grep -q "Connecting" "$WORK/svc2.out" \
    && ok "no port saved -> waits, never guesses a port" || { bad "no-port case"; cat "$WORK/svc2.out"; }

[ $fail = 0 ] && echo "ALL PASS" || echo "SOME TESTS FAILED"
exit $fail
