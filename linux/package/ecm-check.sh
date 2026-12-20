#!/bin/sh
# ecm-check: collects everything needed to sort out a problem on a Linux
# PC into one file - send ~/ecm-check-report.txt back.
# Close ECM Controller first (it keeps the serial ports open).
# Sends no channel commands: only the rack "hello" and the sensors' read.
HERE=$(cd "$(dirname "$0")" && pwd)
OUT="$HOME/ecm-check-report.txt"
section() { printf '\n===== %s\n' "$1"; }
{
    echo "ECM Controller check - $(date '+%Y-%m-%d %H:%M:%S')"
    section "system"
    grep -E '^(PRETTY_NAME|VERSION_ID)=' /etc/os-release 2>/dev/null
    uname -srm
    ldd --version 2>/dev/null | head -1
    echo "desktop: ${XDG_SESSION_TYPE:-?} ${XDG_CURRENT_DESKTOP:-}"
    section "program"
    ls -l "$HERE/ECMController" "$HERE/lib/libtransit.so" 2>&1
    missing=$(ldd "$HERE/ECMController" 2>&1 | grep "not found")
    [ -n "$missing" ] && echo "MISSING LIBRARIES: $missing" || echo "libraries: all found (GTK 3 OK)"
    pgrep -x ECMController >/dev/null && echo "WARNING: ECM Controller is running - close it and run this again"
    section "user / serial permissions"
    echo "user: $(id -un)  groups: $(id -nG)"
    id -nG | tr ' ' '\n' | grep -qx dialout || echo "NOT in the dialout group: sudo usermod -aG dialout $(id -un)  (then log out/in)"
    ls -l /dev/ttyUSB* /dev/ttyACM* 2>/dev/null || echo "no /dev/ttyUSB* or /dev/ttyACM* devices"
    section "USB serial adapters"
    if command -v lsusb >/dev/null; then
        lsusb | grep -iE '1a86|ch34|0403|ftdi|067b|prolific|10c4|cp210|serial' || echo "no known USB-serial adapter in lsusb"
    else
        echo "lsusb not installed"
    fi
    for d in /sys/bus/usb-serial/devices/*; do [ -e "$d" ] && echo "usb-serial: $(basename "$d") driver=$(basename "$(readlink "$d/driver")")"; done
    section "things that can steal the port"
    if command -v brltty >/dev/null || [ -e /usr/lib/udev/rules.d/85-brltty.rules ] || [ -e /lib/udev/rules.d/85-brltty.rules ]; then
        echo "brltty IS INSTALLED - on Ubuntu it grabs CH340 adapters and /dev/ttyUSB* disappears."
        echo "  fix (if nobody here uses a Braille display): sudo apt remove brltty   then re-plug the adapter"
    else
        echo "brltty: not installed (good)"
    fi
    systemctl is-active ModemManager >/dev/null 2>&1 && echo "ModemManager is running (can probe /dev/ttyACM* devices)" || echo "ModemManager: not running"
    (journalctl -k -n 400 --no-pager 2>/dev/null || dmesg 2>/dev/null) | grep -iE 'ch34|ttyUSB|ttyACM|brltty|usbfs' | tail -15
    section "serial ports (ecm-probe ports)"
    "$HERE/ecm-probe" ports 2>&1
    section "rack (ecm-probe rack)"
    (cd "$HERE" && ./ecm-probe rack 2>&1)
    section "temperature sensors"
    INI="${ECM_DATA_DIR:-$HERE}/ECMController.ini"
    SPORT=$(grep -A5 '^\[Sensor\]' "$INI" 2>/dev/null | grep -m1 '^Port=' | cut -d= -f2 | tr -d '\r')
    if [ -n "$SPORT" ]; then
        "$HERE/ecm-probe" sensor "$SPORT" 2>&1
    else
        echo "no sensor port saved yet (pick it in the app's Ambient Temperature box and press Connect)"
    fi
    section "sound"
    for p in paplay pw-play aplay; do command -v $p >/dev/null && echo "player: $p"; done
    section "settings and logs"
    ls -l "${ECM_DATA_DIR:-$HERE}" 2>&1
    cat "$INI" 2>/dev/null | head -80
    systemctl --user is-active ecm-controller-sensor.service 2>/dev/null | sed 's/^/sensor service: /'
} > "$OUT" 2>&1
echo "Report written to $OUT - please send that file."
