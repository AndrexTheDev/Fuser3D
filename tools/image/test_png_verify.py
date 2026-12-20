#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the independent PNG reader.

The fixtures are built here with `zlib` and struct, not by running Sculper: if the fixtures came from
the writer, the reader and the writer could agree on a mistake. Each filter type gets its own fixture,
because a reader that undoes only "none" reads every file correctly until the day a writer filters.
"""

from __future__ import annotations

import json
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import png_verify  # noqa: E402

HERE = Path(__file__).resolve().parent
TOOL = HERE / "png_verify.py"


def chunk(kind: bytes, payload: bytes) -> bytes:
    return (struct.pack(">I", len(payload)) + kind + payload
            + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))


def build_png(width: int, height: int, rows: list[tuple[int, bytes]], filter_kind: int = 0) -> bytes:
    """A PNG whose rows are given as pixels; `filter_kind` picks the row filter to encode with."""
    raw = bytearray()
    previous = bytes(width * 3)
    for _, line in rows:
        filtered = bytearray(len(line))
        for i, value in enumerate(line):
            left = line[i - 3] if i >= 3 else 0
            up = previous[i]
            upper_left = previous[i - 3] if i >= 3 else 0
            if filter_kind == 0:
                filtered[i] = value
            elif filter_kind == 1:
                filtered[i] = (value - left) & 0xFF
            elif filter_kind == 2:
                filtered[i] = (value - up) & 0xFF
            elif filter_kind == 3:
                filtered[i] = (value - ((left + up) >> 1)) & 0xFF
            else:
                p = left + up - upper_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upper_left)
                predictor = left if (pa <= pb and pa <= pc) else (up if pb <= pc else upper_left)
                filtered[i] = (value - predictor) & 0xFF
        raw.append(filter_kind)
        raw += filtered
        previous = line
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return (png_verify.PNG_SIGNATURE + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b""))


def ppm_of(width: int, height: int, pixels: bytes) -> bytes:
    return b"P6\n%d %d\n255\n" % (width, height) + pixels


class ReaderTest(unittest.TestCase):
    def test_every_filter_is_undone(self) -> None:
        width, height = 7, 5
        rows = []
        for y in range(height):
            line = bytes((x * 31 + y * 17) & 0xFF for x in range(width * 3))
            rows.append((y, line))
        pixels = b"".join(line for _, line in rows)
        for kind in range(5):
            with self.subTest(filter=kind), tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / f"f{kind}.png"
                path.write_bytes(build_png(width, height, rows, kind))
                png = png_verify.read_png(path)
                self.assertEqual((png.width, png.height), (width, height))
                self.assertEqual(png.pixels, pixels)
                self.assertEqual(png.chunks, ["IHDR", "IDAT", "IEND"])
                self.assertEqual(png.raw_bytes, (width * 3 + 1) * height)

    def test_a_wrong_reference_names_the_first_pixel(self) -> None:
        rows = [(0, bytes(6)), (1, bytes(6))]
        with tempfile.TemporaryDirectory() as tmp:
            png_path = Path(tmp) / "a.png"
            ppm_path = Path(tmp) / "a.ppm"
            png_path.write_bytes(build_png(2, 2, rows))
            wrong = bytearray(bytes(12))
            wrong[3 * 3] = 200  # pixel (1, 1)
            ppm_path.write_bytes(ppm_of(2, 2, bytes(wrong)))
            self.assertEqual(png_verify.main(["--png", str(png_path), "--ppm", str(ppm_path)]), 1)

    def test_a_matching_reference_passes(self) -> None:
        rows = [(0, b"\x01\x02\x03\x04\x05\x06"), (1, b"\x07\x08\x09\x0a\x0b\x0c")]
        with tempfile.TemporaryDirectory() as tmp:
            png_path = Path(tmp) / "a.png"
            ppm_path = Path(tmp) / "a.ppm"
            png_path.write_bytes(build_png(2, 2, rows))
            ppm_path.write_bytes(ppm_of(2, 2, b"".join(line for _, line in rows)))
            self.assertEqual(png_verify.main(["--png", str(png_path), "--ppm", str(ppm_path)]), 0)

    def test_a_broken_crc_is_a_problem_and_not_a_crash(self) -> None:
        rows = [(0, bytes(3))]
        data = bytearray(build_png(1, 1, rows))
        data[-5] ^= 0xFF  # inside the IEND CRC
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "crc.png"
            path.write_bytes(bytes(data))
            with self.assertRaises(png_verify.PngError):
                png_verify.read_png(path)

    def test_a_truncated_file_is_refused(self) -> None:
        rows = [(0, bytes(30)), (1, bytes(30))]
        data = build_png(10, 2, rows)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "short.png"
            path.write_bytes(data[: len(data) // 2])
            with self.assertRaises(png_verify.PngError):
                png_verify.read_png(path)

    def test_wrong_signature_and_missing_chunks_are_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "x.png"
            path.write_bytes(b"not a png at all")
            with self.assertRaises(png_verify.PngError):
                png_verify.read_png(path)
            path.write_bytes(png_verify.PNG_SIGNATURE + chunk(b"IEND", b""))
            with self.assertRaises(png_verify.PngError):
                png_verify.read_png(path)

    def test_the_report_is_json_and_counts_bytes(self) -> None:
        rows = [(0, bytes(9))]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "one.png"
            path.write_bytes(build_png(3, 1, rows))
            finished = subprocess.run([sys.executable, str(TOOL), "--png", str(path), "--json"],
                                      capture_output=True, text=True, check=True)
            report = json.loads(finished.stdout)
            self.assertEqual(report["width"], 3)
            self.assertEqual(report["raw_bytes"], 10)
            self.assertGreater(report["bytes"], report["compressed_bytes"])
            self.assertEqual(report["problems"], [])

    def test_the_pixels_hash_is_stable(self) -> None:
        rows = [(0, bytes(range(9)))]
        with tempfile.TemporaryDirectory() as tmp:
            first = Path(tmp) / "a.png"
            second = Path(tmp) / "b.png"
            first.write_bytes(build_png(3, 1, rows, 0))
            second.write_bytes(build_png(3, 1, rows, 2))
            # Same pixels, different filters, different bytes on disk - the hash is of the picture.
            self.assertNotEqual(first.read_bytes(), second.read_bytes())
            self.assertEqual(png_verify.read_png(first).sha256(),
                             png_verify.read_png(second).sha256())


if __name__ == "__main__":
    unittest.main()
