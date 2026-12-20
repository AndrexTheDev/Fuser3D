# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/branding/render_logo.py.

The logo is generated, so its correctness is a code property: geometry inside the canvas,
painter order, colours that come from the token file instead of from a hex literal in a
drawing tool, a well-formed SVG, and a `--check` mode that actually detects drift.
"""

from __future__ import annotations

import json
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

import render_logo as rl


class GeometryTest(unittest.TestCase):
    def test_faces_are_valid_polygons(self) -> None:
        faces = rl.model_faces()
        self.assertGreaterEqual(len(faces), 4)
        names = [f.name for f in faces]
        self.assertEqual(len(names), len(set(names)), "face names must be unique")
        for face in faces:
            self.assertGreaterEqual(len(face.points), 3, face.name)
            for point in face.points:
                self.assertEqual(len(point), 3, face.name)
                for coord in point:
                    self.assertGreaterEqual(coord, 0.0, face.name)
                    self.assertLessEqual(coord, 1.0, face.name)

    def test_projection_fills_the_unit_square(self) -> None:
        shapes = rl.project_all(rl.model_faces())
        xs = [x for _, pts in shapes for x, _ in pts]
        ys = [y for _, pts in shapes for _, y in pts]
        for value in xs + ys:
            self.assertGreaterEqual(value, -1e-9)
            self.assertLessEqual(value, 1.0 + 1e-9)
        # The mark must actually use the canvas; a tiny mark in a big box looks broken.
        self.assertGreater(max(xs) - min(xs), 0.8)
        self.assertGreater(max(ys) - min(ys), 0.8)

    def test_painter_order_is_back_to_front(self) -> None:
        depths = [face.depth for face, _ in rl.project_all(rl.model_faces())]
        self.assertEqual(depths, sorted(depths))

    def test_silhouette_encloses_every_face(self) -> None:
        faces = rl.model_faces()
        hull = rl.silhouette(faces)

        def inside(px: float, py: float) -> bool:
            # Convex, counter-clockwise: the point must be left of every edge.
            for i in range(len(hull)):
                ax, ay = hull[i]
                bx, by = hull[(i + 1) % len(hull)]
                cross = (bx - ax) * (py - ay) - (by - ay) * (px - ax)
                if cross < -1e-6:
                    return False
            return True

        for _, pts in rl.project_all(faces):
            for px, py in pts:
                self.assertTrue(inside(px, py), f"point {(px, py)} outside silhouette")

    def test_vertices_of_the_chamfered_solid(self) -> None:
        verts = rl.solid_vertices()
        self.assertEqual(len(verts), len(set(verts)))
        a = rl.CUT_PLANE - 1.0
        # The two removed corners must be gone, the four replacement vertices present.
        self.assertNotIn((1.0, 0.0, 1.0), verts)
        self.assertNotIn((1.0, 1.0, 1.0), verts)
        self.assertIn((a, 0.0, 1.0), verts)
        self.assertIn((1.0, 1.0, a), verts)


class PaletteTest(unittest.TestCase):
    def test_colours_come_from_tokens(self) -> None:
        palette = rl.load_palette()
        tokens = json.loads(rl.TOKENS.read_text(encoding="utf-8"))["color"]
        allowed = {
            str(value).lower()
            for group in tokens.values()
            if isinstance(group, dict)
            for value in group.values()
        }
        for role, value in palette.items():
            self.assertIn(value.lower(), allowed, f"{role} is not a token colour: {value}")

    def test_every_face_role_has_a_colour(self) -> None:
        for variant in ("color", "mono"):
            palette = rl.load_palette(variant)
            for face in rl.model_faces():
                self.assertIn(face.role, palette, f"{variant}: {face.name}")

    def test_unknown_variant_is_refused(self) -> None:
        with self.assertRaises(ValueError):
            rl.load_palette("sepia")


class MonoVariantTest(unittest.TestCase):
    """One ink, one tint of that ink - nothing that a single-colour print cannot do."""

    def setUp(self) -> None:
        self.palette = rl.load_palette("mono")
        self.tokens = json.loads(rl.TOKENS.read_text(encoding="utf-8"))["color"]

    def test_ink_is_the_darkest_token_colour(self) -> None:
        ink = self.tokens["bg"]["base"]
        for role in ("stone_light", "stone", "stone_dark", "point"):
            self.assertEqual(self.palette[role], ink, role)

    def test_cut_face_is_a_tint_of_the_ink(self) -> None:
        tint = self.palette["cut_face"]
        self.assertRegex(tint, r"^rgba\(\d+,\d+,\d+,[0-9.]+\)$")
        raw_ink = self.tokens["bg"]["base"].lstrip("#")
        self.assertIn(f"rgba({int(raw_ink[0:2], 16)},{int(raw_ink[2:4], 16)},", tint)
        alpha = float(tint.rstrip(")").split(",")[-1])
        self.assertAlmostEqual(alpha, rl.MONO_INK_TINT, places=3)

    def test_tint_has_no_whitespace(self) -> None:
        # ImageMagick's draw parser splits on whitespace; a space silently produces a solid
        # second colour instead of a tint.
        self.assertNotIn(" ", self.palette["cut_face"])

    def test_svg_carries_exactly_two_fills(self) -> None:
        svg = rl.build_svg("mono")
        fills = set()
        for chunk in svg.split('fill="')[1:]:
            fills.add(chunk.split('"', 1)[0])
        self.assertEqual(len(fills), 2, fills)
        self.assertIn(self.tokens["bg"]["base"], fills)

    def test_geometry_is_identical_to_the_colour_variant(self) -> None:
        def polygons(svg: str) -> list[str]:
            root = ET.fromstring(svg)
            ns = "{http://www.w3.org/2000/svg}"
            return [
                points
                for element in root.findall(f".//{ns}polygon")
                if (points := element.get("points")) is not None
            ]

        self.assertEqual(polygons(rl.build_svg("color")), polygons(rl.build_svg("mono")))

    def test_variant_is_marked_in_the_svg(self) -> None:
        self.assertIn('data-variant="mono"', rl.build_svg("mono"))
        self.assertIn('data-variant="color"', rl.build_svg("color"))


def _linear(channel: int) -> float:
    value = channel / 255.0
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def _luminance(hex_colour: str) -> float:
    raw = hex_colour.lstrip("#")
    r, g, b = (int(raw[i : i + 2], 16) for i in (0, 2, 4))
    return 0.2126 * _linear(r) + 0.7152 * _linear(g) + 0.0722 * _linear(b)


def contrast(a: str, b: str) -> float:
    la, lb = _luminance(a), _luminance(b)
    high, low = max(la, lb), min(la, lb)
    return (high + 0.05) / (low + 0.05)


class ContrastTest(unittest.TestCase):
    """The informational parts of the mark must be readable, not merely pretty.

    The stone faces are decorative and deliberately low-contrast (a dark block on a dark
    background is the identity), but the cut face, the contact point and the small-size
    block carry meaning and must clear 3:1 against the canvas.
    """

    def test_informational_elements_clear_three_to_one(self) -> None:
        palette = rl.load_palette()
        background = palette["bg"]
        for role in ("cut_face", "cut_face_tiny", "point", "cut_shelf"):
            self.assertGreaterEqual(
                contrast(palette[role], background), 3.0, f"{role} is too close to the background"
            )

    def test_stone_faces_are_intentionally_quiet(self) -> None:
        palette = rl.load_palette()
        for role in ("stone_light", "stone", "stone_dark"):
            self.assertLess(contrast(palette[role], palette["bg"]), 3.0)

    def test_cut_face_is_the_brightest_green(self) -> None:
        palette = rl.load_palette()
        self.assertGreater(contrast(palette["cut_face"], palette["bg"]),
                           contrast(palette["cut_shelf"], palette["bg"]))


class SvgTest(unittest.TestCase):
    def test_svg_is_well_formed_and_complete(self) -> None:
        root = ET.fromstring(rl.build_svg())
        ns = "{http://www.w3.org/2000/svg}"
        self.assertEqual(root.tag, f"{ns}svg")
        self.assertEqual(root.get("viewBox"), "0 0 512 512")
        polygons = root.findall(f".//{ns}polygon")
        self.assertEqual(len(polygons), len(rl.model_faces()))
        circles = root.findall(f".//{ns}circle")
        self.assertEqual(len(circles), 1)
        self.assertIsNotNone(root.find(f".//{ns}title"))
        self.assertIsNotNone(root.find(f".//{ns}desc"))

    def test_svg_stays_rasteriser_friendly(self) -> None:
        svg = rl.build_svg()
        for forbidden in ("<text", "Gradient", "<filter", "opacity=", "blur"):
            self.assertNotIn(forbidden, svg)

    def test_svg_uses_only_palette_colours(self) -> None:
        for variant in ("color", "mono"):
            svg = rl.build_svg(variant)
            palette = {v.lower() for v in rl.load_palette(variant).values()}
            for chunk in svg.split('fill="')[1:]:
                colour = chunk.split('"', 1)[0].lower()
                self.assertIn(colour, palette, variant)

    def test_output_is_deterministic(self) -> None:
        self.assertEqual(rl.build_svg(), rl.build_svg())

    def test_svg_mentions_the_generator(self) -> None:
        # A generated file must say so, otherwise the next person edits it by hand.
        self.assertIn("render_logo.py", rl.build_svg())


class RasterTest(unittest.TestCase):
    def test_full_size_draws_every_face(self) -> None:
        commands = rl.draw_commands(256, background=False)
        polygons = [c for c in commands if "polygon" in c]
        self.assertEqual(len(polygons), len(rl.model_faces()))
        self.assertTrue(any("circle" in c for c in commands))

    def test_tiny_size_is_simplified(self) -> None:
        commands = rl.draw_commands(16, background=True)
        polygons = [c for c in commands if "polygon" in c]
        # silhouette + the single cut face; the three stone faces are dropped
        self.assertEqual(len(polygons), 2)
        self.assertTrue(any("roundrectangle" in c for c in commands))
        self.assertTrue(any("circle" in c for c in commands))

    def test_icon_sizes_are_sane(self) -> None:
        sizes = list(rl.ICO_SIZES)
        self.assertEqual(sizes, sorted(sizes))
        self.assertEqual(sizes[0], 16)
        self.assertEqual(sizes[-1], 256)

    def test_draw_commands_are_non_empty_for_all_sizes(self) -> None:
        for size in rl.ICO_SIZES:
            for background in (False, True):
                self.assertTrue(rl.draw_commands(size, background=background))


@unittest.skipUnless(rl.shutil.which("convert") or rl.shutil.which("magick"),
                     "ImageMagick not installed")
class RasterDriftTest(unittest.TestCase):
    """The drift gate must be quiet for a re-render and loud for a design change."""

    def test_rerender_is_within_tolerance(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            first, second = tmp / "a.png", tmp / "b.png"
            rl.render_png(first, 128, background=False)
            rl.render_png(second, 128, background=False)
            self.assertLess(rl.raster_drift(first, second), rl.RASTER_DRIFT_LIMIT)

    def test_design_change_exceeds_tolerance(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            baseline, changed = tmp / "a.png", tmp / "b.png"
            rl.render_png(baseline, 128, background=False)

            saved = rl.CUT_PLANE
            try:
                rl.CUT_PLANE = 1.45   # a visibly wider chamfer
                rl.render_png(changed, 128, background=False)
            finally:
                rl.CUT_PLANE = saved

            self.assertGreater(rl.raster_drift(baseline, changed), rl.RASTER_DRIFT_LIMIT)


class CheckModeTest(unittest.TestCase):
    def _patch_paths(self, tmp: Path) -> None:
        self._saved = (rl.SVG_OUT, rl.PNG_OUT, rl.ICO_OUT, rl.MONO_SVG_OUT, rl.MONO_PNG_OUT)
        rl.SVG_OUT = tmp / "mark.svg"
        rl.PNG_OUT = tmp / "mark.png"
        rl.ICO_OUT = tmp / "app.ico"
        rl.MONO_SVG_OUT = tmp / "mark-mono.svg"
        rl.MONO_PNG_OUT = tmp / "mark-mono.png"

    def _restore(self) -> None:
        (rl.SVG_OUT, rl.PNG_OUT, rl.ICO_OUT, rl.MONO_SVG_OUT, rl.MONO_PNG_OUT) = self._saved

    def test_check_detects_stale_and_missing_artifacts(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            self._patch_paths(tmp)
            tmp.mkdir(exist_ok=True)
            try:
                self.assertEqual(rl.main(["--check"]), 1, "missing artifacts must fail")

                rl.SVG_OUT.write_text("<!doctype html>", encoding="utf-8")
                rl.PNG_OUT.write_bytes(b"x")
                rl.ICO_OUT.write_bytes(b"x")
                rl.MONO_SVG_OUT.write_text("<svg/>", encoding="utf-8")
                rl.MONO_PNG_OUT.write_bytes(b"x")
                self.assertEqual(rl.main(["--check"]), 1, "stale svg must fail")

                rl.SVG_OUT.write_text(rl.build_svg("color"), encoding="utf-8")
                rl.MONO_SVG_OUT.write_text(rl.build_svg("mono"), encoding="utf-8")
                if rl.shutil.which("convert") or rl.shutil.which("magick"):
                    # Real artifacts, so the raster-drift stage has something to compare.
                    rl.render_png(rl.PNG_OUT, 512, background=False)
                    rl.render_png(rl.MONO_PNG_OUT, 512, background=False, variant="mono")
                    rl.write_ico(tmp)
                self.assertEqual(rl.main(["--check"]), 0)
            finally:
                self._restore()


if __name__ == "__main__":
    unittest.main()
