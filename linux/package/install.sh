#!/bin/sh
# Installs ECM Controller for the current user (no root needed, except
# once for serial-port access). Run from the unpacked folder:  ./install.sh
# Re-running it updates the program and keeps your settings and logs.
set -e
SRC=$(cd "$(dirname "$0")" && pwd)
DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
DEST="$DATA/ECMController"

missing=$(ldd "$SRC/ECMController" 2>/dev/null | grep "not found" || true)
if [ -n "$missing" ]; then
    echo "ECM Controller needs GTK 3, which isn't installed:"
    echo "$missing"
    echo "Install it, e.g.  sudo apt install libgtk-3-0   (Fedora: sudo dnf install gtk3)"
    exit 1
fi

mkdir -p "$DEST/lib" "$DEST/sounds" "$DATA/applications"
cp "$SRC/ECMController" "$SRC/ecm-sensor-service" "$SRC/ecm-probe" "$SRC/ecm-check.sh" "$SRC/icon.png" \
   "$SRC/uninstall.sh" "$SRC/README.txt" "$SRC/TESTING.txt" "$DEST/"
cp "$SRC/lib/libtransit.so" "$DEST/lib/"
cp "$SRC"/sounds/*.wav "$DEST/sounds/"
chmod +x "$DEST/ECMController" "$DEST/ecm-sensor-service" "$DEST/ecm-probe" "$DEST/ecm-check.sh" "$DEST/uninstall.sh"

cat > "$DATA/applications/ecm-controller.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=ECM Controller
Comment=Control the ECM rack
Exec="$DEST/ECMController"
Icon=$DEST/icon.png
Terminal=false
Categories=Utility;
DESKTOP
echo "Installed to $DEST (menu entry: ECM Controller)."

# The rack and the sensors are serial ports: the user must be in the group
# that owns them ("dialout" on Ubuntu/Debian/Fedora, "uucp" on Arch).
GROUP=dialout
for dev in /dev/ttyUSB0 /dev/ttyACM0; do
    [ -e "$dev" ] && GROUP=$(stat -c %G "$dev") && break
done
if ! getent group "$GROUP" >/dev/null 2>&1 && getent group uucp >/dev/null 2>&1; then GROUP=uucp; fi
if ! id -nG "$USER" 2>/dev/null | tr ' ' '\n' | grep -qx "$GROUP"; then
    echo
    echo "Serial-port access: adding $USER to the '$GROUP' group (asks for your password)."
    if sudo usermod -aG "$GROUP" "$USER"; then
        echo "Done - log out and back in once before connecting to the rack."
    else
        echo "Could not - run later:  sudo usermod -aG $GROUP $USER"
    fi
fi

# Ubuntu's Braille-display service grabs CH340 USB-serial adapters (the
# kind the rack uses) and /dev/ttyUSB* disappears.
if command -v brltty >/dev/null 2>&1 || [ -e /usr/lib/udev/rules.d/85-brltty.rules ] || [ -e /lib/udev/rules.d/85-brltty.rules ]; then
    echo
    echo "WARNING: 'brltty' (Braille display support) is installed. It takes over CH340"
    echo "USB-serial adapters, so the rack's port disappears."
    printf "Remove brltty now? Only say no if someone here uses a Braille display. [Y/n] "
    read -r answer || answer=n
    case "$answer" in
        n|N) echo "Kept. If the rack's port is missing: sudo apt remove brltty, then re-plug the adapter." ;;
        *) if sudo apt-get remove -y brltty >/dev/null 2>&1 || sudo dnf remove -y brltty >/dev/null 2>&1; then
               echo "brltty removed - unplug and re-plug the USB adapter."
           else
               echo "Could not remove it - run:  sudo apt remove brltty"
           fi ;;
    esac
fi
echo
echo "Optional - keep logging the temperature sensors while the app is closed:"
echo "  $DEST/ecm-sensor-service --install"
echo
echo "Something not working? Close the app and run:  $DEST/ecm-check.sh"
echo "(writes ~/ecm-check-report.txt - send that file)"
