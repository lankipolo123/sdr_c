#!/usr/bin/env python3
"""TEST-ONLY fake rack on the far end of a virtual serial cable.

Answers Transit's hello frame (7E 7E BF FF 00 0A 0D) with the same bytes,
like the real rack does, and logs everything else it receives. Each hello
starts a new line in the log, so one probe run (connect -> command) is one
line: the bytes the library actually wrote for that command.

    fake_rack.py <tty> <logfile> [--silent]     (--silent: never answer)
"""
import os, sys, termios, tty, time

HELLO = bytes.fromhex("7E7EBFFF000A0D")
path, log = sys.argv[1], sys.argv[2]
silent = "--silent" in sys.argv
fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
tty.setraw(fd)
buf = b""
with open(log, "a") as f:
    while True:
        try:
            chunk = os.read(fd, 256)
        except OSError:
            time.sleep(0.05)
            continue
        if not chunk:
            time.sleep(0.01)
            continue
        buf += chunk
        while HELLO in buf:
            before, _, buf = buf.partition(HELLO)
            if before:
                f.write(before.hex(" ").upper() + "\n")
            f.write("HELLO ")
            f.flush()
            if not silent:
                os.write(fd, HELLO)
        if buf and not buf.startswith(HELLO[: len(buf)]):
            f.write(buf.hex(" ").upper() + " ")
            f.flush()
            buf = b""
