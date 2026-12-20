#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the brand rename tool.

Run:  python -m unittest discover -s tools/rebrand -v
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

sys.path.insert(0, str(Path(__file__).resolve().parent))

import rebrand as rb  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
REAL_BRAND = REPO_ROOT / "brand" / "brand.json"


def make_brand(tmp: Path) -> rb.Brand:
    """Copy the real brand file into a temp root so tests never touch the repo."""
    target = tmp / "brand" / "brand.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(REAL_BRAND.read_text())
    return rb.Brand.load(target)


class TestRuleEngine(unittest.TestCase):
    _tmp: ClassVar[tempfile.TemporaryDirectory[str]]
    brand: ClassVar[rb.Brand]

    @classmethod
    def setUpClass(cls) -> None:
        cls._tmp = tempfile.TemporaryDirectory()
        cls.brand = make_brand(Path(cls._tmp.name))

    @classmethod
    def tearDownClass(cls) -> None:
        cls._tmp.cleanup()

    def rewrite(self, text: str) -> str:
        return self.brand.rewrite(text)[0]

    def test_product_name(self) -> None:
        self.assertEqual(self.rewrite("Fuser3D ist schnell."), "Sculper ist schnell.")

    def test_slug_and_paths(self) -> None:
        self.assertEqual(self.rewrite("fuser3d.exe"), "sculper.exe")
        self.assertEqual(self.rewrite("build/bin/fuser3d"), "build/bin/sculper")
        self.assertEqual(self.rewrite("%APPDATA%\\Fuser3D"), "%APPDATA%\\Sculper")
        self.assertEqual(self.rewrite("https://fuser3d.dev/x"), "https://sculper.dev/x")

    def test_rule_order_longest_first(self) -> None:
        # "fuser3d" must not be handled by the generic "fuser" rule (would leave "sculper3d")
        self.assertNotIn("sculper3d", self.rewrite("fuser3d"))

    def test_subsystem_compounds(self) -> None:
        self.assertEqual(self.rewrite("Fuse RHI"), "Sculper RHI")
        self.assertEqual(self.rewrite("Fuse Graph"), "Sculper Graph")
        self.assertEqual(self.rewrite("Fuse-Schichten"), "Sculper-Schichten")
        self.assertEqual(self.rewrite("Fuser Shell"), "Sculper Shell")
        self.assertEqual(self.rewrite("Fuser-Dark"), "Sculper-Dark")

    def test_identifiers(self) -> None:
        self.assertEqual(self.rewrite("fuse_rhi.h"), "sculper_rhi.h")
        self.assertEqual(self.rewrite("FUSER_EEVEE"), "SCULPER_EEVEE")
        self.assertEqual(self.rewrite("bpy.app.fuser_version"), "bpy.app.sculper_version")
        self.assertEqual(self.rewrite("import fuser"), "import sculper")
        self.assertEqual(self.rewrite("fuser/perf/governor"), "sculper/perf/governor")

    def test_plain_english_words_survive(self) -> None:
        # The most common failure mode of naive search/replace.
        for word in ("confused", "refuse", "fused", "diffuse", "fuse box"):
            self.assertEqual(self.rewrite(word), word, word)

    def test_idempotent(self) -> None:
        once = self.rewrite("Fuser3D Fuse RHI fuser_version")
        self.assertEqual(self.rewrite(once), once)

    def test_no_legacy_left_after_rewrite(self) -> None:
        text = (
            "Fuser3D nutzt Fuse RHI and Fuse Graph. fuser3d.exe, %APPDATA%\\Fuser3D, "
            "fuse_rhi.h, FUSER_EEVEE, bpy.app.fuser_version, fuser.manifest, Fuser Shell."
        )
        new = self.rewrite(text)
        self.assertEqual(self.brand.leftovers(new), [], new)


class TestTreeOperations(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.brand = make_brand(self.root)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write(self, rel: str, text: str) -> Path:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def test_apply_rewrites_and_reports(self) -> None:
        self.write("README.md", "# Fuser3D\n\nFuse RHI startet.\n")
        self.assertEqual(rb.main(["--apply", "--root", str(self.root)]), 0)
        text = (self.root / "README.md").read_text()
        self.assertIn("# Sculper", text)
        self.assertIn("Sculper RHI", text)

        report = json.loads((self.root / "brand" / "rebrand-report.json").read_text())
        self.assertEqual(report["brand"], "Sculper")
        self.assertEqual(report["files_changed"], 1)
        self.assertEqual(report["replacements"], 2)

    def test_check_fails_then_passes(self) -> None:
        self.write("doc.md", "Fuser3D\n")
        self.assertEqual(rb.main(["--check", "--root", str(self.root)]), 1)
        rb.main(["--apply", "--root", str(self.root)])
        self.assertEqual(rb.main(["--check", "--root", str(self.root)]), 0)

    def test_extensionless_license_is_scanned(self) -> None:
        # Regression: LICENSE/NOTICE were skipped because they have no suffix, so the gate
        # stayed green while the repository's most visible file still said the old name.
        self.write("LICENSE", "Fuser3D\n\nCopyright (C) 2026 the Fuser3D contributors\n")
        self.assertEqual(rb.main(["--check", "--root", str(self.root)]), 1)
        self.assertEqual(rb.main(["--apply", "--root", str(self.root)]), 0)
        text = (self.root / "LICENSE").read_text()
        self.assertIn("Sculper", text)
        self.assertNotIn("Fuser3D", text)

    def test_excluded_directories_are_untouched(self) -> None:
        self.write("vendor/blender/README.md", "Blender, unverändert. Fuser3D bleibt hier.\n")
        self.assertEqual(rb.main(["--apply", "--root", str(self.root)]), 0)
        self.assertIn("Fuser3D", (self.root / "vendor/blender/README.md").read_text())

    def test_binaries_are_not_rewritten(self) -> None:
        png = self.root / "art" / "logo.png"
        png.parent.mkdir(parents=True)
        payload = b"\x89PNG\r\n\x1a\nFuser3D\x00\x01"
        png.write_bytes(payload)
        self.assertEqual(rb.main(["--apply", "--root", str(self.root)]), 0)
        self.assertEqual(png.read_bytes(), payload)

    def test_strict_binary_check_detects_legacy_tokens(self) -> None:
        png = self.root / "art" / "logo.png"
        png.parent.mkdir(parents=True)
        png.write_bytes(b"\x89PNG\r\n\x1a\nFuser3D")
        self.assertEqual(rb.main(["--check", "--root", str(self.root)]), 0)
        self.assertEqual(rb.main(["--check", "--strict-binary", "--root", str(self.root)]), 1)

    def test_strict_binary_ignores_new_brand_in_binary(self) -> None:
        png = self.root / "art" / "logo.png"
        png.parent.mkdir(parents=True)
        png.write_bytes(b"\x89PNG\r\n\x1a\nSculper")
        self.assertEqual(rb.main(["--check", "--strict-binary", "--root", str(self.root)]), 0)

    def test_diff_changes_nothing(self) -> None:
        path = self.write("x.md", "Fuser3D\n")
        self.assertEqual(rb.main(["--diff", "--root", str(self.root)]), 0)
        self.assertEqual(path.read_text(), "Fuser3D\n")

    def test_list_rules(self) -> None:
        self.assertEqual(rb.main(["--list-rules", "--root", str(self.root)]), 0)

    def test_bad_brand_file_exits_2(self) -> None:
        bad = self.root / "brand" / "brand.json"
        bad.write_text("{ not json")
        self.assertEqual(rb.main(["--check", "--root", str(self.root)]), 2)

    def test_no_mode_exits_2(self) -> None:
        self.assertEqual(rb.main(["--root", str(self.root)]), 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
