# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/branding/woff2_to_ttf.py.

The converted font is a committed byte, so its correctness is a code property: the conversion is a
function of the vendored woff2 (same input, same output, twice), the committed file is exactly what
the tool produces today, and the manifest pins the hash that is actually on disk. The last one is the
interesting failure - a regenerated font with a stale `FONT.json` is a licence gate that says "ok"
about a file nobody checked.
"""

from __future__ import annotations

import json
import unittest
from pathlib import Path

import woff2_to_ttf as w2t

ROOT = Path(__file__).resolve().parents[2]


def _have_deps() -> bool:
    try:
        import brotli  # noqa: F401
        import fontTools  # noqa: F401
    except ImportError:
        return False
    return True


HAVE_DEPS = _have_deps()


class ConversionTest(unittest.TestCase):
    @unittest.skipUnless(HAVE_DEPS, "fontTools and brotli are what a woff2 needs")
    def test_the_same_input_converts_to_the_same_bytes(self) -> None:
        manifest = json.loads((w2t.FONTS / "FONT.json").read_text(encoding="utf-8"))
        source = w2t.FONTS / manifest["file"]
        first = w2t.convert(source)
        second = w2t.convert(source)
        self.assertEqual(first, second, "the conversion must not depend on the clock")
        # An sfnt starts with one of the two accepted magic numbers, and it is not a woff2 any more.
        self.assertIn(first[:4], (b"\x00\x01\x00\x00", b"OTTO", b"true"))

    @unittest.skipUnless(HAVE_DEPS, "fontTools and brotli are what a woff2 needs")
    def test_the_committed_file_is_what_the_tool_produces(self) -> None:
        self.assertEqual(w2t.main(["--check"]), 0)

    def test_the_manifest_pins_the_committed_bytes(self) -> None:
        manifest = json.loads((w2t.FONTS / "FONT.json").read_text(encoding="utf-8"))
        derived = manifest.get("derived") or []
        self.assertEqual(len(derived), 1, "FONT.json must pin exactly one derived font")
        target = w2t.FONTS / derived[0]["file"]
        self.assertTrue(target.is_file(), f"missing {target}")
        data = target.read_bytes()
        self.assertEqual(derived[0]["bytes"], len(data))
        self.assertEqual(derived[0]["sha256"], w2t.digest(data))
        self.assertEqual(derived[0]["from"], manifest["file"])


if __name__ == "__main__":
    unittest.main()
