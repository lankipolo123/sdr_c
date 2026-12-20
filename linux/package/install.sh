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
cp "$SRC/ECMController" "$SRC/ecm-sensor-service" "$SRC/icon.png" "$SRC/uninstall.sh" "$SRC/README.txt" "$DEST/"
cp "$SRC/lib/libtransit.so" "$DEST/lib/"
cp "$SRC"/sounds/*.wav "$DEST/sounds/"
chmod +x "$DEST/ECMController" "$DEST/ecm-sensor-service" "$DEST/uninstall.sh"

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

# The rack and the sensors are serial ports: the user must be in "dialout".
if ! id -nG "$USER" 2>/dev/null | tr ' ' '\n' | grep -qx dialout; then
    echo
    echo "Serial-port access: adding $USER to the 'dialout' group (asks for your password)."
    if sudo usermod -aG dialout "$USER"; then
        echo "Done - log out and back in once before connecting to the rack."
    else
        echo "Could not - run later:  sudo usermod -aG dialout $USER"
    fi
fi
echo
echo "Optional - keep logging the temperature sensors while the app is closed:"
echo "  $DEST/ecm-sensor-service --install"
