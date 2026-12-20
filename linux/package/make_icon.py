#!/usr/bin/env python3
"""Draws the app icon (the same logo the app draws) as a PNG: make_icon.py OUT.png [size]"""
import sys
from PIL import Image, ImageDraw

out, size = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 256
im = Image.new("RGBA", (size, size), (0, 0, 0, 0))
d = ImageDraw.Draw(im)
cx = cy = size / 2
LEFT = [(-16, -32), (-32, 0), (-16, 32), (0, 0)]
BEAM = [(0, 0), (-16, 32), (16, 32)]


def pts(base, scale, mirror=False):
    return [(cx + (-x if mirror else x) * scale, cy + y * scale) for x, y in base]


s = size / 72.0
for base, mirror in ((LEFT, False), (LEFT, True), (BEAM, False)):
    d.polygon(pts(base, s * 1.06, mirror), fill=(255, 255, 255, 255))
d.polygon(pts(LEFT, s), fill=(66, 66, 66, 255))
d.polygon(pts(LEFT, s, True), fill=(66, 66, 66, 255))
d.polygon(pts(BEAM, s), fill=(26, 133, 184, 255))
im.save(out)
