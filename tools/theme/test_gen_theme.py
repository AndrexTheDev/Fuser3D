#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the theme generator.

Run:  python -m unittest discover -s tools/theme -v
"""

from __future__ import annotations

import copy
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import gen_theme as gt  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
TOKENS = json.loads((REPO_ROOT / "branding" / "theme" / "tokens.json").read_text())
BRAND = json.loads((REPO_ROOT / "brand" / "brand.json").read_text())


class TestColour(unittest.TestCase):
    def test_hex(self) -> None:
        c = gt.Rgba.parse("#8FE04C")
        self.assertAlmostEqual(c.r, 0x8F / 255)
        self.assertAlmostEqual(c.g, 0xE0 / 255)
        self.assertAlmostEqual(c.b, 0x4C / 255)
        self.assertEqual(c.a, 1.0)

    def test_rgba(self) -> None:
        c = gt.Rgba.parse("rgba(11,15,14,0.80)")
        self.assertAlmostEqual(c.r, 11 / 255)
        self.assertAlmostEqual(c.a, 0.80)

    def test_rgb_without_alpha(self) -> None:
        self.assertEqual(gt.Rgba.parse("rgb(255,0,0)").a, 1.0)

    def test_roundtrip_hex8(self) -> None:
        self.assertEqual(gt.Rgba.parse("#FFD447").hex8(), "#FFD447FF")
        self.assertEqual(gt.Rgba.parse("rgba(11,15,14,0.8)").hex8(), "#0B0F0ECC")

    def test_invalid_formats_rejected(self) -> None:
        for bad in ("#GGGGGG", "red", "#FFF", "rgb(300,0,0)", "rgba(1,2,3,2.0)", ""):
            with self.assertRaises(gt.ThemeError, msg=bad):
                gt.Rgba.parse(bad)

    def test_cpp_literal(self) -> None:
        self.assertEqual(gt.Rgba.parse("#000000").cpp(), "{0.000000f, 0.000000f, 0.000000f, 1.000000f}")


class TestIdentifiers(unittest.TestCase):
    def test_role_to_ident(self) -> None:
        self.assertEqual(gt.role_to_ident("panel.header.background"), "kPanelHeaderBackground")
        self.assertEqual(gt.role_to_ident("viewport.axis_x"), "kViewportAxisX")
        self.assertEqual(gt.role_to_ident("status.info"), "kStatusInfo")


class TestGenerate(unittest.TestCase):
    header: ClassVar[str]
    document: ClassVar[str]

    @classmethod
    def setUpClass(cls) -> None:
        cls.header, cls.document = gt.generate(copy.deepcopy(TOKENS), BRAND)

    def test_header_core(self) -> None:
        self.assertIn("namespace sculper::theme", self.header)
        self.assertIn('kThemeName = "Sculper Dark"', self.header)
        self.assertIn('kProductName = "Sculper"', self.header)
        self.assertIn("kViewportAxisX", self.header)
        self.assertIn("kRadiusPanel = 6", self.header)
        self.assertIn("kDensityCompactRow = 20", self.header)
        self.assertIn("GENERATED FILE", self.header)

    def test_json_audit_is_complete(self) -> None:
        doc = json.loads(self.document)
        self.assertEqual(doc["product"], "Sculper")
        self.assertEqual(doc["audit"]["tokens_unused"], [])
        self.assertEqual(doc["audit"]["roles"], len(gt.ROLE_MAP))
        self.assertEqual(doc["audit"]["colour_tokens"], doc["audit"]["tokens_used"])

    def test_every_role_is_hex8(self) -> None:
        for role, value in json.loads(self.document)["roles"].items():
            self.assertRegex(value, r"^#[0-9A-F]{8}$", role)

    def test_green_and_yellow_semantics(self) -> None:
        roles = json.loads(self.document)["roles"]
        self.assertTrue(roles["button.primary.background"].startswith("#8FE04C"))
        self.assertTrue(roles["keyframe.marker"].startswith("#FFD447"))
        self.assertTrue(roles["status.error"].startswith("#FF5F56"))

    def test_unused_token_is_an_error(self) -> None:
        tokens = copy.deepcopy(TOKENS)
        tokens["color"]["bg"]["forgotten"] = "#123456"
        with self.assertRaises(gt.ThemeError):
            gt.generate(tokens, BRAND)

    def test_unknown_role_token_is_an_error(self) -> None:
        with mock.patch.dict(gt.ROLE_MAP, {"bogus.role": "color.does.not.exist"}):
            with self.assertRaises(gt.ThemeError):
                gt.generate(copy.deepcopy(TOKENS), BRAND)

    def test_deterministic(self) -> None:
        again_header, again_doc = gt.generate(copy.deepcopy(TOKENS), BRAND)
        self.assertEqual(again_header, self.header)
        self.assertEqual(again_doc, self.document)


class TestCli(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)
        self.tokens = self.tmp / "tokens.json"
        self.tokens.write_text(json.dumps(TOKENS))
        self.brand = self.tmp / "brand.json"
        self.brand.write_text(json.dumps(BRAND))
        self.header = self.tmp / "out" / "theme_tokens.h"
        self.doc = self.tmp / "out" / "theme.json"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def run_cli(self, *extra: str) -> int:
        return gt.main([
            "--tokens", str(self.tokens), "--brand", str(self.brand),
            "--out-header", str(self.header), "--out-json", str(self.doc), *extra,
        ])

    def test_write_then_check_passes(self) -> None:
        self.assertEqual(self.run_cli(), 0)
        self.assertTrue(self.header.exists() and self.doc.exists())
        self.assertEqual(self.run_cli("--check"), 0)

    def test_check_fails_when_missing(self) -> None:
        self.assertEqual(self.run_cli("--check"), 1)

    def test_check_detects_token_drift(self) -> None:
        self.assertEqual(self.run_cli(), 0)
        changed = copy.deepcopy(TOKENS)
        changed["color"]["accent"]["green"] = "#00FF00"
        self.tokens.write_text(json.dumps(changed))
        self.assertEqual(self.run_cli("--check"), 1)

    def test_invalid_tokens_exit_2(self) -> None:
        self.tokens.write_text("{ broken")
        self.assertEqual(self.run_cli(), 2)

    def test_stdout_mode_writes_nothing(self) -> None:
        self.assertEqual(self.run_cli("--stdout"), 0)
        self.assertFalse(self.header.exists())


class TestCommittedArtifacts(unittest.TestCase):
    """The committed artifacts must match the committed tokens (CI gate in code)."""

    def test_repo_artifacts_are_up_to_date(self) -> None:
        rc = gt.main(["--check"])
        self.assertEqual(rc, 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
