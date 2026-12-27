# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the MSIX asset check.

The rule under test is the one that made the CI gate red: when the machine cannot re-render the
tiles (no ImageMagick), the gate must verify what it can - real PNG, required size - say what it
did not verify, and pass. Crashing there teaches people to ignore the gate; passing silently
teaches them to trust a check that never ran.
"""

from __future__ import annotations

import contextlib
import io
import json
import unittest

import render_assets


class CheckWithoutRendererTest(unittest.TestCase):
    def run_check(self) -> tuple[int, str]:
        out = io.StringIO()
        saved = render_assets.renderer
        render_assets.renderer = lambda: None
        try:
            with contextlib.redirect_stdout(out):
                code = render_assets.check()
        finally:
            render_assets.renderer = saved
        return code, out.getvalue()

    def test_a_machine_without_imagemagick_passes_and_says_what_it_did_not_verify(self) -> None:
        code, output = self.run_check()
        self.assertEqual(code, 0, output)
        self.assertIn("ImageMagick not found", output)
        self.assertIn("not verified", output)
        self.assertIn("real PNGs at the required sizes", output)

    def test_the_sizes_are_verified_even_without_a_renderer(self) -> None:
        config = json.loads(render_assets.IDENTITY_JSON.read_text(encoding="utf-8"))
        self.assertEqual(render_assets.check_sizes(config), [])
        for name, filename in config["assets"]["files"].items():
            size = render_assets.png_size(render_assets.ASSETS_DIR / filename)
            self.assertEqual(size, render_assets.ASSET_SIZES[name], filename)


class RendererTest(unittest.TestCase):
    def test_the_renderer_is_either_a_real_program_or_none(self) -> None:
        found = render_assets.renderer()
        if found is not None:
            self.assertTrue(found.endswith("convert") or found.endswith("magick"), found)


if __name__ == "__main__":
    unittest.main()
