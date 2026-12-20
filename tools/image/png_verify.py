#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decode a PNG with Python's own zlib and check it against the pixels it should hold.

Why this exists next to the C++ tests: the writer compresses with the vendored miniz, and a test that
inflated with the same library would be a test of a round trip inside one implementation. This tool
is the second opinion. It reads the file with `zlib` - an implementation that has never seen miniz -
recomputes every CRC, undoes the row filters, and compares the result with a PPM of the same picture.

It is also the reason the channel in docs/13-agent-bilder.md is believable: a PNG that this decodes
is a PNG that a previewer, a browser and `pngcheck` decode, and the numbers it prints (bytes on disk,
raw pixels) are the two halves of every compression claim in that document.

Usage:
  python3 tools/image/png_verify.py --png shot.png --ppm shot.ppm   # compare pixels
  python3 tools/image/png_verify.py --png shot.png                  # structure only
  python3 tools/image/png_verify.py --png shot.png --json           # for a script

Exit: 0 ok, 1 the picture is wrong, 2 usage error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import zlib
from dataclasses import dataclass, field
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


@dataclass
class Png:
    width: int = 0
    height: int = 0
    bit_depth: int = 0
    colour_type: int = 0
    interlace: int = 0
    chunks: list[str] = field(default_factory=list)
    compressed: int = 0
    pixels: bytes = b""

    @property
    def raw_bytes(self) -> int:
        """The pixels as the stream holds them: three bytes per pixel, one filter byte per row."""
        return (self.width * 3 + 1) * self.height

    def sha256(self) -> str:
        return hashlib.sha256(self.pixels).hexdigest()


class PngError(Exception):
    """A file that is not a PNG we can read, with the reason in the message."""


def _chunks(data: bytes) -> list[tuple[str, bytes]]:
    if not data.startswith(PNG_SIGNATURE):
        raise PngError("not a PNG: the signature is missing")
    out: list[tuple[str, bytes]] = []
    at = len(PNG_SIGNATURE)
    while at < len(data):
        if at + 12 > len(data):
            raise PngError(f"the file ends inside a chunk header at {at}")
        (length,) = struct.unpack(">I", data[at : at + 4])
        kind = data[at + 4 : at + 8]
        payload = data[at + 8 : at + 8 + length]
        if len(payload) != length:
            raise PngError(f"chunk {kind!r} at {at} claims {length} bytes and holds {len(payload)}")
        (stored,) = struct.unpack(">I", data[at + 8 + length : at + 12 + length])
        computed = zlib.crc32(kind + payload) & 0xFFFFFFFF
        if stored != computed:
            raise PngError(f"chunk {kind.decode('ascii', 'replace')} at {at} has CRC {stored:08x}, "
                           f"computed {computed:08x}")
        out.append((kind.decode("ascii", "replace"), payload))
        at += 12 + length
        if kind == b"IEND":
            if at != len(data):
                raise PngError(f"{len(data) - at} bytes after IEND")
            break
    return out


def _unfilter(raw: bytes, width: int, height: int, bpp: int = 3) -> bytes:
    """Undo the per-row filters (PNG spec 9.2). The writer emits 0, but a reader that only knows one
    filter is a reader that lies about files it did not write."""
    stride = width * bpp
    out = bytearray()
    previous = bytearray(stride)
    at = 0
    for row in range(height):
        if at >= len(raw):
            raise PngError(f"the pixel stream ends at row {row} of {height}")
        kind = raw[at]
        at += 1
        line = bytearray(raw[at : at + stride])
        if len(line) != stride:
            raise PngError(f"row {row} is {len(line)} bytes, expected {stride}")
        at += stride
        if kind == 0:
            pass
        elif kind == 1:  # Sub
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 0xFF
        elif kind == 2:  # Up
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif kind == 3:  # Average
            for i in range(stride):
                left = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif kind == 4:  # Paeth
            for i in range(stride):
                left = line[i - bpp] if i >= bpp else 0
                up = previous[i]
                upper_left = previous[i - bpp] if i >= bpp else 0
                p = left + up - upper_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upper_left)
                predictor = left if (pa <= pb and pa <= pc) else (up if pb <= pc else upper_left)
                line[i] = (line[i] + predictor) & 0xFF
        else:
            raise PngError(f"row {row} uses filter {kind}, which PNG does not define")
        out += line
        previous = line
    return bytes(out)


def read_png(path: Path) -> Png:
    data = path.read_bytes()
    png = Png()
    compressed = bytearray()
    seen_header = False
    for kind, payload in _chunks(data):
        png.chunks.append(kind)
        if kind == "IHDR":
            if len(payload) != 13:
                raise PngError(f"IHDR is {len(payload)} bytes, not 13")
            png.width, png.height = struct.unpack(">II", payload[:8])
            png.bit_depth = payload[8]
            png.colour_type = payload[9]
            if payload[10] != 0:
                raise PngError(f"compression method {payload[10]}, only 0 (deflate) exists")
            png.interlace = payload[12]
            seen_header = True
            if png.bit_depth != 8 or png.colour_type != 2:
                raise PngError(f"this reader wants 8-bit truecolour RGB, got depth "
                               f"{png.bit_depth} type {png.colour_type}")
            if png.interlace != 0:
                raise PngError("interlaced PNGs are not produced here")
        elif kind == "IDAT":
            compressed += payload
        elif kind == "IEND":
            break
    if not seen_header:
        raise PngError("no IHDR chunk")
    if not compressed:
        raise PngError("no IDAT chunk")
    png.compressed = len(compressed)
    try:
        raw = zlib.decompress(bytes(compressed))
    except zlib.error as error:
        raise PngError(f"the IDAT stream does not inflate: {error}") from error
    png.pixels = _unfilter(raw, png.width, png.height)
    return png


def read_ppm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    if not data.startswith(b"P6"):
        raise PngError("the reference is not a binary PPM (P6)")
    fields: list[bytes] = []
    at = 2
    while len(fields) < 3:
        while at < len(data) and data[at : at + 1].isspace():
            at += 1
        start = at
        while at < len(data) and not data[at : at + 1].isspace():
            at += 1
        fields.append(data[start:at])
    at += 1  # the single whitespace byte after maxval
    width, height, maxval = (int(field) for field in fields)
    if maxval != 255:
        raise PngError(f"the reference has maxval {maxval}, not 255")
    pixels = data[at : at + width * height * 3]
    if len(pixels) != width * height * 3:
        raise PngError(f"the reference holds {len(pixels)} bytes, expected {width * height * 3}")
    return width, height, pixels


def compare(png: Png, reference: tuple[int, int, bytes]) -> str | None:
    width, height, pixels = reference
    if (width, height) != (png.width, png.height):
        return f"size differs: the PNG is {png.width}x{png.height}, the reference {width}x{height}"
    if pixels == png.pixels:
        return None
    for index in range(0, len(pixels), 3):
        if pixels[index : index + 3] != png.pixels[index : index + 3]:
            offset = index // 3
            x, y = offset % png.width, offset // png.width
            got = png.pixels[index : index + 3].hex()
            want = pixels[index : index + 3].hex()
            return f"the first different pixel is ({x}, {y}): PNG {got}, reference {want}"
    return "the pictures differ and no pixel explains it"


def check(png_path: Path, ppm_path: Path | None, as_json: bool) -> int:
    try:
        png = read_png(png_path)
    except PngError as error:
        print(f"not a readable PNG: {error}", file=sys.stderr)
        return 1
    problems: list[str] = []
    if ppm_path is not None:
        try:
            difference = compare(png, read_ppm(ppm_path))
        except PngError as error:
            print(f"not a readable reference: {error}", file=sys.stderr)
            return 1
        if difference is not None:
            problems.append(difference)
    report = {
        "png": str(png_path),
        "width": png.width,
        "height": png.height,
        "bytes": png_path.stat().st_size,
        "raw_bytes": png.raw_bytes,
        "compressed_bytes": png.compressed,
        "ratio": round(png.raw_bytes / max(1, png_path.stat().st_size), 1),
        "chunks": png.chunks,
        "pixels_sha256": png.sha256(),
        "problems": problems,
    }
    if as_json:
        print(json.dumps(report, indent=2))
    elif problems:
        for problem in problems:
            print(f"problem: {problem}", file=sys.stderr)
    else:
        print(f"ok: {report['width']}x{report['height']}, {report['bytes']} bytes on disk, "
              f"{report['raw_bytes']} raw, ratio {report['ratio']}, chunks {' '.join(png.chunks)}")
    return 0 if not problems else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="png_verify", description=__doc__.splitlines()[0])
    parser.add_argument("--png", type=Path, required=True)
    parser.add_argument("--ppm", type=Path, default=None, help="the same picture, as P6")
    parser.add_argument("--json", action="store_true", help="machine-readable report")
    args = parser.parse_args(argv)
    return check(args.png, args.ppm, args.json)


if __name__ == "__main__":
    sys.exit(main())
