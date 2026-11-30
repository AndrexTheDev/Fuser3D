# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the MSIX identity and manifest checks."""

from __future__ import annotations

import copy
import json
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

import msix

HAVE_IMAGEMAGICK = bool(shutil.which("convert") or shutil.which("magick"))


def make_png(path: Path, width: int, height: int) -> None:
    subprocess.run(
        ["convert", "-size", f"{width}x{height}", "xc:#0B0F0E", str(path)],
        check=True, capture_output=True,
    )


class PackageFamilyNameTest(unittest.TestCase):
    def test_matches_the_microsoft_reference(self) -> None:
        # The Calculator app ships as Microsoft.WindowsCalculator_8wekyb3d8bbwe; if this
        # vector ever stops matching, the algorithm is wrong and every PFN we print is wrong.
        publisher = (
            "CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, "
            "S=Washington, C=US"
        )
        self.assertEqual(msix.package_hash(publisher), "8wekyb3d8bbwe")
        self.assertEqual(
            msix.package_family_name("Microsoft.WindowsCalculator", publisher),
            "Microsoft.WindowsCalculator_8wekyb3d8bbwe",
        )

    def test_uses_the_unambiguous_alphabet(self) -> None:
        for publisher in ("CN=Sculper", "CN=Someone Else, C=DE", "CN=Ünïcode, C=DE"):
            text = msix.package_hash(publisher)
            self.assertEqual(len(text), msix.PFN_LENGTH)
            self.assertTrue(set(text) <= set(msix.PFN_ALPHABET), text)
            for ambiguous in "ilou":
                self.assertNotIn(ambiguous, text)

    def test_is_sensitive_to_the_publisher(self) -> None:
        a = msix.package_hash("CN=Sculper Contributors, O=Sculper, C=DE")
        b = msix.package_hash("CN=Sculper Contributor, O=Sculper, C=DE")
        self.assertNotEqual(a, b, "a one-character publisher change must change the PFN")

    def test_identity_in_repository(self) -> None:
        config, ident = msix.load_identity()
        self.assertEqual(ident.family_name, f"{ident.name}_{msix.package_hash(ident.publisher)}")
        self.assertNotIn(" ", ident.name)
        self.assertEqual(config["identity"]["name"], ident.name)


class ManifestTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.config, cls.ident = msix.load_identity()
        cls.tree = msix.load_manifest()

    def test_repository_manifest_is_coherent(self) -> None:
        self.assertEqual(msix.validate(self.config, self.ident, self.tree), [])

    def test_mismatched_name_is_reported(self) -> None:
        tree = msix.load_manifest()
        tree.getroot().find("f:Identity", msix.NS).set("Name", "Sculper.Other")
        problems = msix.validate(self.config, self.ident, tree)
        self.assertTrue(any("Identity Name" in p for p in problems), problems)

    def test_mismatched_publisher_is_reported(self) -> None:
        tree = msix.load_manifest()
        tree.getroot().find("f:Identity", msix.NS).set("Publisher", "CN=Someone, C=DE")
        problems = msix.validate(self.config, self.ident, tree)
        self.assertTrue(any("Publisher" in p for p in problems), problems)

    def test_store_revision_must_be_zero(self) -> None:
        tree = msix.load_manifest()
        tree.getroot().find("f:Identity", msix.NS).set("Version", "0.1.0.7")
        problems = msix.validate(self.config, self.ident, tree)
        self.assertTrue(any("revision" in p for p in problems), problems)

    def test_reserved_version_is_refused(self) -> None:
        ident = copy.copy(self.ident)
        ident = msix.Identity(ident.name, ident.publisher, "0.0.0.0", ident.architecture)
        tree = msix.load_manifest()
        tree.getroot().find("f:Identity", msix.NS).set("Version", "0.0.0.0")
        problems = msix.validate(self.config, ident, tree)
        self.assertTrue(any("0.0.0.0" in p for p in problems), problems)

    def test_blend_association_is_required(self) -> None:
        tree = msix.load_manifest()
        file_type = tree.getroot().find(
            "f:Applications/f:Application/f:Extensions/uap:Extension/"
            "uap:FileTypeAssociation/uap:SupportedFileTypes/uap:FileType",
            msix.NS,
        )
        file_type.text = ".sculper"
        problems = msix.validate(self.config, self.ident, tree)
        self.assertTrue(any(".blend" in p for p in problems), problems)
        self.assertTrue(any(".sculper" in p for p in problems), problems)

    def test_file_type_keeps_the_blender_extension(self) -> None:
        extensions = {
            ext for assoc in self.config["file_associations"] for ext in assoc["extensions"]
        }
        self.assertEqual(extensions, {".blend"})

    def test_missing_full_trust_capability_is_reported(self) -> None:
        tree = msix.load_manifest()
        for parent in tree.iter():
            for child in list(parent):
                if child.tag.endswith("Capability"):
                    parent.remove(child)
        problems = msix.validate(self.config, self.ident, tree)
        self.assertTrue(any("runFullTrust" in p for p in problems), problems)

    def test_wrong_executable_is_reported(self) -> None:
        tree = msix.load_manifest()
        app = tree.getroot().find("f:Applications/f:Application", msix.NS)
        app.set("Executable", "blender.exe")
        problems = msix.validate(self.config, self.ident, tree)
        self.assertTrue(any("Executable" in p for p in problems), problems)

    def test_minimum_windows_version_is_pinned(self) -> None:
        family = self.tree.getroot().find("f:Dependencies/f:TargetDeviceFamily", msix.NS)
        self.assertEqual(family.get("MinVersion"), "10.0.19041.0")


class AssetTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.config, cls.ident = msix.load_identity()

    def test_committed_assets_exist_with_required_sizes(self) -> None:
        asset_dir = msix.ROOT / self.config["assets"]["directory"]
        for name, filename in self.config["assets"]["files"].items():
            path = asset_dir / filename
            self.assertTrue(path.is_file(), path)
            self.assertEqual(msix._png_size(path), msix.ASSET_SIZES[name], name)

    def test_every_asset_size_is_covered(self) -> None:
        self.assertEqual(set(self.config["assets"]["files"]), set(msix.ASSET_SIZES))

    @unittest.skipUnless(HAVE_IMAGEMAGICK, "ImageMagick not installed")
    def test_missing_and_wrongly_sized_assets_are_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            config = copy.deepcopy(self.config)
            config["assets"]["directory"] = tmp
            # Write everything correctly except one.
            for name, filename in config["assets"]["files"].items():
                width, height = msix.ASSET_SIZES[name]
                if name == "Square150x150Logo":
                    width, height = 149, 149
                make_png(Path(tmp) / filename, width, height)
            (Path(tmp) / config["assets"]["files"]["StoreLogo"]).unlink()

            problems = msix.validate(config, self.ident, msix.load_manifest())
            self.assertTrue(any("StoreLogo" in p and "missing" in p for p in problems), problems)
            self.assertTrue(any("Square150x150Logo" in p and "149x149" in p for p in problems), problems)
            self.assertTrue(all("Wide310x150Logo" not in p for p in problems), problems)


class GateTest(unittest.TestCase):
    def test_check_mode_on_the_repository(self) -> None:
        self.assertEqual(msix.main(["--check"]), 0)

    def test_publisher_mode_prints_a_hash(self) -> None:
        self.assertEqual(msix.main(["--publisher", "CN=Sculper Contributors, O=Sculper, C=DE"]), 0)


if __name__ == "__main__":
    unittest.main()
