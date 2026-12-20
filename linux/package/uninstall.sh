#!/bin/sh
# Removes ECM Controller for the current user.  ./uninstall.sh
DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
DEST="$DATA/ECMController"
"$DEST/ecm-sensor-service" --uninstall >/dev/null 2>&1 || true
rm -f "$DATA/applications/ecm-controller.desktop"
printf "Also delete settings and sensor logs in %s? [y/N] " "$DEST"
read -r answer
case "$answer" in
    y|Y) rm -rf "$DEST" ;;
    *) rm -rf "$DEST/ECMController" "$DEST/ecm-sensor-service" "$DEST/ecm-probe" "$DEST/ecm-check.sh" "$DEST/lib" \
              "$DEST/sounds" "$DEST/icon.png" "$DEST/README.txt" "$DEST/TESTING.txt" "$DEST/uninstall.sh"
       echo "Settings and logs kept in $DEST" ;;
esac
echo "ECM Controller removed."
