"""Validate the shipped ICNS layout and exercise native decoding on macOS."""

import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def check_argb(image: bytes, size: int) -> None:
    """Check all four channels of the renderer's literal-run ARGB subset."""
    runs = size * size // 128
    if image[:4] != b"ARGB" or len(image) != 4 + 4 * runs * 129:
        raise ValueError("Invalid ARGB payload")
    if image[4::129] != bytes([127]) * (4 * runs):
        raise ValueError("Invalid ARGB run length")
    planes = b"".join(image[i + 1 : i + 129] for i in range(4, len(image), 129))
    if planes[0] != 0:
        raise ValueError("Expected a transparent corner")
    # Sample opaque interiors away from antialiased edges, in 16-point coordinates.
    scale = size // 16
    for x, y, color in ((2, 8, "ff17283c"), (8, 8, "ff55b5eb"), (10, 4, "ffb5f2d5")):
        pixel = (y * size + x) * scale
        if planes[pixel :: size * size].hex() != color:
            raise ValueError("Unexpected ARGB mark color")


def check_png(image: bytes, size: int) -> None:
    """Verify RGBA dimensions, permitted chunks, checksums and scanline framing."""
    if not image.startswith(b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR"):
        raise ValueError("Missing PNG signature")
    cursor = 8
    compressed = bytearray()
    while cursor + 12 <= len(image):
        length, kind = struct.unpack_from(">I4s", image, cursor)
        end = cursor + 8 + length
        if end + 4 > len(image):
            raise ValueError("Truncated PNG chunk")
        (checksum,) = struct.unpack_from(">I", image, end)
        if checksum != zlib.crc32(image[cursor + 4 : end]):
            raise ValueError("Invalid PNG checksum")
        payload = image[cursor + 8 : end]
        cursor = end + 4
        if kind == b"IHDR" and cursor == 33:
            if payload != struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0):
                raise ValueError("Unexpected PNG dimensions or encoding")
        elif kind == b"bKGD" and length == 6 and not compressed:
            continue
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND" and not length and cursor == len(image):
            break
        else:
            raise ValueError("Unexpected PNG chunk")
    else:
        raise ValueError("Incomplete PNG")
    stride = 4 * size + 1
    decoder = zlib.decompressobj()
    rows = decoder.decompress(compressed, stride * size + 1)
    if (
        not decoder.eof
        or decoder.unused_data
        or len(rows) != stride * size
        or max(rows[::stride]) > 4
    ):
        raise ValueError("Invalid PNG scanlines")


def validate(path: Path) -> None:
    """Require each standard and Retina slot exactly once without extra metadata."""
    data = path.read_bytes()
    if data[:8] != struct.pack(">4sI", b"icns", len(data)):
        raise ValueError("Invalid ICNS header")
    slots = {
        b"ic04": 16,
        b"ic05": 32,
        b"ic07": 128,
        b"ic08": 256,
        b"ic09": 512,
        b"ic10": 1024,
        b"ic11": 32,
        b"ic12": 64,
        b"ic13": 256,
        b"ic14": 512,
    }
    offset = 8
    while offset < len(data):
        slot, length = struct.unpack_from(">4sI", data, offset)
        if slot not in slots or length < 16 or offset + length > len(data):
            raise ValueError("Invalid ICNS entry")
        size = slots.pop(slot)
        image = data[offset + 8 : offset + length]
        offset += length
        if slot in (b"ic04", b"ic05"):
            check_argb(image, size)
        else:
            check_png(image, size)
    if slots:
        raise ValueError("Missing icon sizes")
    if sys.platform == "darwin":
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "statwell.iconset"
            subprocess.run(["iconutil", "-c", "iconset", path, "-o", output], check=True)
            for points in (16, 32, 128, 256, 512):
                for scale in ("", "@2x"):
                    png = output / f"icon_{points}x{points}{scale}.png"
                    size = points * (2 if scale else 1)
                    if struct.unpack_from(">II", png.read_bytes(), 16) != (size, size):
                        raise ValueError("Native icon resolution mismatch")


if __name__ == "__main__":
    validate(Path(sys.argv[1]))
