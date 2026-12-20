# ECM Controller on Linux (native, no Wine)

Status: Transit library + all non-screen code run on Linux. The screens
(GTK) are the next step.

    make          build/lib/libtransit.so   Transit for Linux (see libtransit/)
                  build/libecmcore.a        channels, connection, protocol, Modbus,
                                            sensors, sensor log, shared memory
                  build/ecm-sensor-service  the background sensor logger
    make check    every Linux test (needs gcc, socat, python3)

How it's built: the code in `../src` is shared with Windows. On Linux it
compiles through `src/platform.h` -> `core/win32_shim.h`, which supplies
the few Windows names it uses (DWORD, GetTickCount, INI files, ...). Only
three pieces have their own Linux file: the serial port
(`core/serial_port_posix.c`), the sensor shared memory
(`core/sensor_shared_posix.c`) and the sensor service
(`core/sensor_service_posix.c`). The Windows build is unchanged
(byte-identical exe).

Linux specifics:
- Serial ports are `/dev/ttyUSB0`-style names. The user must be in the
  `dialout` group.
- Settings, the sensor CSV log and its state sit next to the program, or
  in `$ECM_DATA_DIR` if set (use that when the program folder isn't
  writable).
- Sensor service: `ecm-sensor-service --install` makes it a systemd user
  service (`--uninstall` removes it). With no sensor port saved it waits
  instead of trying a port (on Linux a guess could grab the rack's adapter).
