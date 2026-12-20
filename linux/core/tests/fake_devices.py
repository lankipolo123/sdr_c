#!/usr/bin/env python3
"""TEST-ONLY fake hardware on the far end of a virtual serial cable.

  fake_devices.py rack <tty> <logfile>
      Answers Transit's hello (7E 7E BF FF 00 0A 0D) like the rack does and
      appends every other byte it receives to <logfile> as hex. While
      <logfile>.silent exists it stops answering (= rack switched off).

  fake_devices.py sensor <tty>
      XY-MD02 temperature sensors on Modbus RTU (9600 8N1, function 04,
      register 1, count 2, values x10): unit 1 = 23.4 C / 55.6 %,
      unit 2 = 24.0 C / 50.0 %, unit 4 = 31.0 C / 47.9 %; unit 3 never
      answers (offline).
"""
import os, sys, time, tty

HELLO = bytes.fromhex("7E7EBFFF000A0D")
SENSORS = {1: (234, 556), 2: (240, 500), 4: (310, 479)}


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def open_tty(path):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    return fd


def rack(path, log):
    fd = open_tty(path)
    buf = b""
    while True:
        try:
            chunk = os.read(fd, 256)
        except OSError:
            time.sleep(0.05)
            continue
        buf += chunk
        while True:
            i = buf.find(HELLO)
            if i < 0:
                break
            with open(log, "a") as f:
                f.write(buf[:i].hex(" ").upper() + (" " if i else ""))
            buf = buf[i + len(HELLO):]
            if not os.path.exists(log + ".silent"):
                os.write(fd, HELLO)
        # keep a possible half hello, log the rest
        keep = 0
        for k in range(min(len(buf), len(HELLO) - 1), 0, -1):
            if HELLO.startswith(buf[-k:]):
                keep = k
                break
        if len(buf) > keep:
            with open(log, "a") as f:
                f.write(buf[: len(buf) - keep].hex(" ").upper() + " ")
            buf = buf[len(buf) - keep:]


def sensor(path):
    fd = open_tty(path)
    buf = b""
    while True:
        try:
            buf += os.read(fd, 64)
        except OSError:
            time.sleep(0.05)
            continue
        while len(buf) >= 8:
            req, buf = buf[:8], buf[8:]
            if crc16(req[:6]) != req[6] | (req[7] << 8) or req[1] != 4:
                buf = b""
                break
            unit = req[0]
            if unit not in SENSORS:
                continue
            t, h = SENSORS[unit]
            body = bytes([unit, 4, 4, t >> 8, t & 255, h >> 8, h & 255])
            c = crc16(body)
            time.sleep(0.02)
            os.write(fd, body + bytes([c & 255, c >> 8]))


if __name__ == "__main__":
    if sys.argv[1] == "rack":
        rack(sys.argv[2], sys.argv[3])
    else:
        sensor(sys.argv[2])
