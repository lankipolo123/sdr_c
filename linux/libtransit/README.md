# libtransit.so (Linux Transit)

The Linux version of Transit.dll. The app sends every rack command through
it; it only accepts known words and blocks a unit being sent another
unit's frequency (returns -3, sends nothing). Same functions and same
answers as the Windows DLL - checked command by command
(`tests/transit_compat/`).

Build (needs gcc):

    printf '%s' 'YOUR-PASSWORD' | sha256sum      # copy the 64-character hash
    make PASSWORD_SHA256=<that hash>

Only the hash goes into the library. Built without one, every password is
refused (PRN Mode 2/3 and CW stay locked).

Test (needs gcc, socat, python3): `make check`

Ports: tries `/dev/ttyUSB*`, then `/dev/ttyACM*`. To use other ports:
`TRANSIT_PORTS=/dev/ttyS0:/dev/ttyUSB3`. The user must be in the
`dialout` group (`sudo usermod -aG dialout $USER`, then log in again).
