"""Render the StatWell mark to a deterministic macOS ICNS container."""

import argparse
import struct
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path


def chunk(kind, data):
    """Wrap one ICNS payload with its type and inclusive byte length."""
    return struct.pack(">4sI", kind, len(data) + 8) + data


def small_icon(png, size):
    """Encode the 16 and 32 pixel standard representations as planar ARGB."""
    rgba = subprocess.run(
        ["magick", "png:-", "-depth", "8", "rgba:-"],
        input=png,
        stdout=subprocess.PIPE,
        check=True,
    ).stdout
    if len(rgba) != 4 * size * size:
        raise ValueError("Unexpected RGBA raster size")
    # These small planes divide evenly into 128-byte literal runs (length minus one).
    data = bytearray(b"ARGB")
    for channel in (3, 0, 1, 2):
        plane = rgba[channel::4]
        for offset in range(0, len(plane), 128):
            data.append(127)
            data.extend(plane[offset : offset + 128])
    return bytes(data)


def main():
    """Render the mark alone at each required scale and assemble the icon."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.output.exists() and args.source.samefile(args.output):
        parser.error("Choose an output path distinct from the SVG source")
    namespace = "http://www.w3.org/2000/svg"
    ET.register_namespace("", namespace)
    source = ET.parse(args.source).getroot()
    mark = source.find(f"{{{namespace}}}g[@id='mark']")
    if mark is None:
        parser.error("SVG source must contain the mark group")
    icon = ET.Element(f"{{{namespace}}}svg", {"viewBox": "0 0 64 64"})
    icon.append(mark)
    vector = ET.tostring(icon, encoding="utf-8")
    slots = [
        (b"ic04", 16),
        (b"ic05", 32),
        (b"ic07", 128),
        (b"ic08", 256),
        (b"ic09", 512),
        (b"ic10", 1024),
        (b"ic11", 32),
        (b"ic12", 64),
        (b"ic13", 256),
        (b"ic14", 512),
    ]
    images = {}
    for size in sorted({size for _, size in slots}):
        images[size] = subprocess.run(
            ["rsvg-convert", "--width", str(size), "--height", str(size)],
            input=vector,
            stdout=subprocess.PIPE,
            check=True,
        ).stdout
    entries = []
    for tag, size in slots:
        png = images[size]
        payload = small_icon(png, size) if tag in (b"ic04", b"ic05") else png
        entries.append(chunk(tag, payload))
    args.output.write_bytes(chunk(b"icns", b"".join(entries)))


if __name__ == "__main__":
    main()
