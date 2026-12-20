# ECM Controller on Linux (native, no Wine)

Status: the whole app runs natively on Linux - same screens, same
behaviour, same settings file as the Windows build.

    sudo apt install build-essential libgtk-3-dev     (build needs)
    make          build/ECMController       the app (GTK 3)
                  build/lib/libtransit.so   Transit for Linux (see libtransit/)
                  build/sounds/             alert sounds
                  build/ecm-sensor-service  the background sensor logger
    make check    Linux tests (needs gcc, socat, python3)
    make gui-check  clicks through the app on a virtual screen

Run it: `build/ECMController` (keep `lib/` and `sounds/` next to it).

The download: `make package` -> `build/ECMController-linux-x86_64.tar.gz`
(unpack, `./install.sh`; per-user install in ~/.local/share/ECMController,
app-menu entry, offers the dialout group). Runs on glibc 2.34+ (Ubuntu
22.04+, Debian 12+, Fedora 35+, RHEL 9+). Built without a password the
PRN Mode 2/3 and CW modes stay locked - set one with
`make package PASSWORD_SHA256=...` (see libtransit/README.md).
Sounds play with `paplay` or `aplay` if installed.

The screens (`app/`) are a port of src/main.c: same layout numbers,
colours, buttons and log lines; hand-drawn with cairo where Windows used
owner-draw, real GTK widgets only for drop-downs and the log. Differences:
the window scrolls when the screen is smaller than the app (Windows cuts
it off), the Highest Temp block no longer overlaps AVG TEMP at ~1920 px,
and "Turn Off and Close" waits until every OFF command has actually gone
out before exiting.

How it's built: the code in `../src` is shared with Windows. On Linux it
compiles through `src/platform.h` -> `core/win32_shim.h`, which supplies
the few Windows names it uses (DWORD, GetTickCount, INI files, ...). Only
three pieces have their own Linux file: the serial port
(`core/serial_port_posix.c`), the sensor shared memory
(`core/sensor_shared_posix.c`) and the sensor service
(`core/sensor_service_posix.c`). The Windows build is unchanged
(byte-identical exe).

Field test: the package has TESTING.txt (step-by-step checklist) and
ecm-check.sh (+ ecm-probe) which writes ~/ecm-check-report.txt with OS,
permissions, USB adapter, brltty/ModemManager, which port the rack
answers on and the sensor readings - ask the user for that file when a
real-hardware test fails. ecm-probe never sends channel commands.

Linux specifics:
- Transit finds the rack on ttyUSB*, ttyACM*, then real ttyS* ports.
- On first start the sensors only auto-connect to a port saved earlier
  (Windows tries the first port in the list - on Linux that may be the
  rack's adapter).
- install.sh offers to remove brltty: on Ubuntu it grabs CH340 adapters
  (the rack's kind) and /dev/ttyUSB* disappears.
- Serial ports are `/dev/ttyUSB0`-style names (odd devices can be added
  to the lists with `ECM_EXTRA_PORTS=/dev/ttyAMA0:...`). The user must be in the
  `dialout` group.
- Settings, the sensor CSV log and its state sit next to the program, or
  in `$ECM_DATA_DIR` if set (use that when the program folder isn't
  writable).
- Sensor service: `ecm-sensor-service --install` makes it a systemd user
  service (`--uninstall` removes it). With no sensor port saved it waits
  instead of trying a port (on Linux a guess could grab the rack's adapter).
