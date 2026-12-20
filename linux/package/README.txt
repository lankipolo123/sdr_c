ECM Controller for Linux
========================

Install:    ./install.sh      (then start "ECM Controller" from the app menu)
Uninstall:  ~/.local/share/ECMController/uninstall.sh

Needs: a 64-bit Linux with GTK 3 - Ubuntu 22.04 or newer, Debian 12+,
Fedora 35+, RHEL 9+ or similar. The install script checks.

Serial ports: the rack and the temperature sensors are USB serial adapters
(/dev/ttyUSB0, /dev/ttyACM0, ...). Your user must be in the "dialout" group;
install.sh offers to add you (log out and back in once afterwards).

Everything goes through the Transit library (lib/libtransit.so) - the app
never sends raw bytes itself.

Settings (ECMController.ini), the weekly sensor log (sensor_log.csv) and a
custom logo (branding.png) are kept in ~/.local/share/ECMController.

Background sensor logging (optional, like the Windows service):
  ~/.local/share/ECMController/ecm-sensor-service --install
