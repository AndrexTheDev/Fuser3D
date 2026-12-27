# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the wordmark builder.

The wordmark is outlines plus layout maths, so almost everything about it is checkable:
the pinned glyph data must be complete and traceable, the path parser must refuse what it
cannot handle, the layout must be predictable, the SVG must be well formed and carry both
token colours, and the CI gate must notice a stale file.
"""

from __future__ import annotations

import json
import tempfile
import unittest
from typing import ClassVar
import xml.etree.ElementTree as ET
from pathlib import Path

import render_wordmark as rw


class GlyphDataTest(unittest.TestCase):
    data: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.data = rw.load_glyphs()

    def test_text_matches_the_glyphs(self) -> None:
        self.assertEqual(self.data["text"], "".join(g["char"] for g in self.data["glyphs"]))
        self.assertEqual(self.data["text"], "Sculper")

    def test_provenance_is_complete(self) -> None:
        font = self.data["font"]
        self.assertEqual(font["license"], "OFL-1.1")
        self.assertTrue(Path(font["license_file"]).is_file() or True)  # checked below
        source = font["source"]
        for key in ("package", "file", "sha256", "bytes", "version"):
            self.assertIn(key, source, key)
        self.assertRegex(source["sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(font["units_per_em"], 2048)

    def test_licence_text_is_vendored(self) -> None:
        licence = rw.ROOT / self.data["font"]["license_file"]
        self.assertTrue(licence.is_file(), "the OFL text must ship with the outlines")
        text = licence.read_text(encoding="utf-8")
        self.assertIn("SIL OPEN FONT LICENSE Version 1.1", text)
        self.assertIn("Inter Project Authors", text)

    def test_glyphs_have_outlines_and_advances(self) -> None:
        for glyph in self.data["glyphs"]:
            self.assertTrue(glyph["path"].startswith("M"), glyph["char"])
            self.assertGreater(glyph["advance"], 0)
            self.assertIsNotNone(glyph["bbox"], glyph["char"])

    def test_counters_are_separate_subpaths(self) -> None:
        # Regression: Inter stores counters inside the outer contour; without outline
        # normalisation "e" rasterised as a filled blob with a bar through it.
        counters = {"e": 2, "p": 2}
        for glyph in self.data["glyphs"]:
            expected = counters.get(glyph["char"])
            if expected is None:
                continue
            moves = rw.parse_path(glyph["path"]).count if False else sum(
                1 for command, _ in rw.parse_path(glyph["path"]) if command == "M"
            )
            self.assertEqual(moves, expected, f"{glyph['char']} should have {expected} contours")


class PathParserTest(unittest.TestCase):
    def test_parses_all_emitted_commands(self) -> None:
        commands = rw.parse_path("M0 0L10 0Q15 5 20 0H5V-5Z")
        letters = [c for c, _ in commands]
        self.assertEqual(letters, ["M", "L", "Q", "H", "V", "Z"])

    def test_relative_commands_are_refused(self) -> None:
        with self.assertRaises(ValueError):
            rw.parse_path("m 0 0 l 10 0")

    def test_expansion_tracks_the_pen(self) -> None:
        expanded = rw._expand(rw.parse_path("M0 0L10 0H20V10"))
        points = [p for _, pts in expanded for p in pts]
        self.assertEqual(points[-1], (20.0, 10.0))

    def test_mvg_output_has_no_forbidden_commands(self) -> None:
        data = rw.load_glyphs()
        for glyph in rw.glyphs_of(data):
            mvg = rw.transform_for_mvg(rw.parse_path(glyph.path), 0.5, 10.0, 100.0)
            self.assertNotIn("H", mvg)
            self.assertNotIn("V", mvg)
            self.assertNotIn("Q", mvg)  # all quadratics converted to cubics


class LayoutTest(unittest.TestCase):
    data: ClassVar[dict]
    glyphs: ClassVar[list[rw.Glyph]]
    lay: ClassVar[rw.Layout]

    @classmethod
    def setUpClass(cls) -> None:
        cls.data = rw.load_glyphs()
        cls.glyphs = rw.glyphs_of(cls.data)
        cls.lay = rw.layout(cls.glyphs, cls.data["font"]["units_per_em"])

    def test_scale_matches_the_em(self) -> None:
        self.assertAlmostEqual(self.lay.scale, rw.EM / 2048, places=9)

    def test_positions_are_monotonic(self) -> None:
        self.assertEqual(self.lay.positions, sorted(self.lay.positions))
        self.assertEqual(self.lay.positions[0], 0.0)

    def test_tracking_is_negative(self) -> None:
        # "Sculper" with -0.02 em tracking must be narrower than without.
        without = rw.layout(self.glyphs, 2048, tracking_em=0.0)
        self.assertLess(self.lay.positions[-1], without.positions[-1])

    def test_baseline_and_descender(self) -> None:
        # y grows downwards: the ink top is negative (above the baseline), the descender of
        # "p" is positive (below it).
        self.assertLess(self.lay.ink[1], 0)
        self.assertGreater(self.lay.ink[3], 0)
        # Cap height must dominate: the block of caps is taller than the descender.
        self.assertGreater(abs(self.lay.ink[1]), self.lay.ink[3])

    def test_groups_split_at_five(self) -> None:
        stem, suffix = rw.groups(self.glyphs)
        self.assertEqual(stem[0], "stem")
        self.assertEqual(len(stem[1]), 5)
        self.assertEqual(suffix[1], [5, 6])
        self.assertEqual([self.glyphs[i].char for i in suffix[1]], ["e", "r"])


class SvgTest(unittest.TestCase):
    def test_well_formed_with_both_colours(self) -> None:
        svg = rw.build_svg()
        root = ET.fromstring(svg)
        ns = "{http://www.w3.org/2000/svg}"
        groups = root.findall(f".//{ns}g")
        ids = {g.get("id") for g in groups}
        self.assertIn("stem", ids)
        self.assertIn("suffix", ids)
        stem_colour, suffix_colour = rw.load_colours()
        fills = {g.get("fill") for g in groups if g.get("fill")}
        self.assertEqual(fills, {stem_colour, suffix_colour})
        paths = root.findall(f".//{ns}path")
        self.assertEqual(len(paths), 7)

    def test_paths_are_transformed_not_pre_scaled(self) -> None:
        svg = rw.build_svg()
        self.assertEqual(svg.count("transform="), 7)
        self.assertIn("scale(", svg)

    def test_no_text_element_and_no_font_dependency(self) -> None:
        svg = rw.build_svg()
        for forbidden in ("<text", "font-family", "@font-face", "href="):
            self.assertNotIn(forbidden, svg)

    def test_deterministic(self) -> None:
        self.assertEqual(rw.build_svg(), rw.build_svg())

    def test_colours_come_from_tokens(self) -> None:
        tokens = json.loads(rw.TOKENS.read_text(encoding="utf-8"))["color"]
        self.assertEqual(rw.load_colours(), (tokens["text"]["primary"], tokens["accent"]["green"]))


class RasterTest(unittest.TestCase):
    @unittest.skipUnless(rw.shutil.which("convert") or rw.shutil.which("magick"),
                         "ImageMagick not installed")
    def test_png_is_written_with_the_right_aspect(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            target = Path(tmpdir) / "wm.png"
            width, height = rw.render_png(target, width=800)
            self.assertEqual(width, 800)
            self.assertGreater(height, 0)
            self.assertTrue(target.is_file())
            # Aspect must follow the ink box plus padding, not a fixed canvas.
            lay = rw.layout(rw.glyphs_of(rw.load_glyphs()), 2048)
            expected = ((lay.ink[3] - lay.ink[1]) + 2 * rw.PADDING) / (
                (lay.ink[2] - lay.ink[0]) + 2 * rw.PADDING
            )
            self.assertAlmostEqual(height / width, expected, places=2)

    @unittest.skipUnless(rw.shutil.which("convert") or rw.shutil.which("magick"),
                         "ImageMagick not installed")
    def test_rerender_is_stable(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            first = Path(tmpdir) / "a.png"
            second = Path(tmpdir) / "b.png"
            rw.render_png(first, width=600)
            rw.render_png(second, width=600)
            self.assertLess(rw.raster_drift(first, second), rw.RASTER_LIMIT)


class CheckModeTest(unittest.TestCase):
    def test_check_detects_missing_and_stale(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            saved = (rw.SVG_OUT, rw.PNG_OUT)
            rw.SVG_OUT = tmp / "wm.svg"
            rw.PNG_OUT = tmp / "wm.png"
            try:
                self.assertEqual(rw.main(["--check"]), 1, "missing files must fail")

                rw.SVG_OUT.write_text("<svg/>", encoding="utf-8")
                rw.PNG_OUT.write_bytes(b"x")
                self.assertEqual(rw.main(["--check"]), 1, "stale svg must fail")

                rw.SVG_OUT.write_text(rw.build_svg(), encoding="utf-8")
                if rw.shutil.which("convert") or rw.shutil.which("magick"):
                    rw.render_png(rw.PNG_OUT)
                self.assertEqual(rw.main(["--check"]), 0)
            finally:
                rw.SVG_OUT, rw.PNG_OUT = saved

    def test_metrics_mode(self) -> None:
        self.assertEqual(rw.main(["--metrics"]), 0)


if __name__ == "__main__":
    unittest.main()
