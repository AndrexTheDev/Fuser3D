# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests against a real .blend written by the pinned Blender.

For most of this project's life the parity gate had no reference: Blender's own test files are in
Git LFS, and a file written by our own code would only prove that our reader matches our writer.
`sdna/ref-5.2.blend` closes that: Blender 5.2.5 itself wrote it (tools/compat/make_reference.py),
and these tests read it without Blender being installed.

Two things are being defended here:

* the reader survives a real file - not a fixture that follows our own idea of the format;
* the layout we measured with a C compiler over the vendored DNA headers is the layout Blender
  actually serialises. If those two ever disagree, one of them is wrong, and the theme writer
  would be writing into the wrong offsets.
"""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path
from typing import ClassVar
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "compat"))

import sdna_hash  # noqa: E402

BLEND = ROOT / "sdna" / "ref-5.2.blend"
COMPRESSED = ROOT / "sdna" / "ref-5.2-compressed.blend"
REFERENCE = ROOT / "sdna" / "ref-5.2.json"
LAYOUT = ROOT / "sdna" / "layout-theme-5.2.5-lp64.json"


def have_zstandard() -> bool:
    try:
        import zstandard  # noqa: F401
    except ImportError:
        return False
    return True


class ReferenceFileTest(unittest.TestCase):
    sdna: ClassVar[sdna_hash.Sdna]
    meta: ClassVar[dict]
    dump: ClassVar[dict]
    reference: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.sdna, cls.meta = sdna_hash.read_blend(BLEND)
        cls.dump = cls.sdna.to_json(cls.meta)
        cls.reference = json.loads(REFERENCE.read_text(encoding="utf-8"))

    def test_fixture_is_a_real_blend(self) -> None:
        self.assertTrue(BLEND.is_file())
        self.assertGreater(BLEND.stat().st_size, 100_000, "a real save is not a stub")
        self.assertEqual(self.meta["kind"], "blend")
        self.assertEqual(self.meta["file_format_version"], 1)
        self.assertEqual(self.meta["pointer_size"], 8)
        self.assertEqual(self.meta["endian"], "little")
        self.assertNotIn("compression", self.meta)

    def test_matches_the_committed_fingerprint(self) -> None:
        self.assertEqual(sdna_hash.compare(self.reference, self.dump), [])

    def test_reference_records_its_producer(self) -> None:
        meta = self.reference["meta"]
        self.assertIn("5.2.5", meta["producer"])
        self.assertEqual(meta["source"], "sdna/ref-5.2.blend")
        self.assertIn("not reproducible", meta["note"])

    def test_structure_counts(self) -> None:
        self.assertEqual(self.dump["counts"]["structs"], 993)
        self.assertGreater(self.dump["counts"]["names"], 5000)
        self.assertGreater(self.dump["counts"]["types"], 1000)

    def test_theme_structs_have_the_measured_sizes(self) -> None:
        expected = {
            "bTheme": 15576,
            "ThemeUI": 1064,
            "ThemeSpace": 712,
            "uiStyle": 232,
            "ThemeCommon": 152,
            "uiWidgetColors": 40,
        }
        sizes = {name: entry["size"] for name, entry in self.dump["structs"].items()}
        for name, size in expected.items():
            with self.subTest(struct=name):
                self.assertEqual(sizes.get(name), size)

    def test_every_measured_struct_matches_blender(self) -> None:
        # The whole point: the C probe over the vendored headers and Blender's own SDNA agree.
        layout = json.loads(LAYOUT.read_text(encoding="utf-8"))["structs"]
        sizes = {name: entry["size"] for name, entry in self.dump["structs"].items()}
        for name, entry in layout.items():
            with self.subTest(struct=name):
                if entry.get("serialized", True):
                    self.assertIn(name, sizes, f"{name} is missing from Blender's SDNA")
                    self.assertEqual(sizes[name], entry["size"])
                else:
                    self.assertNotIn(name, sizes, f"{name} is marked as not serialised")

    def test_btheme_fields_are_serialised(self) -> None:
        theme = next(struct for struct in self.sdna.structs if struct.name == "bTheme")
        self.assertEqual(len(theme.fields), 29)
        field_names = {field.name for field in theme.fields}
        # Arrays appear with their extent in the SDNA field name, which is how the offsets in
        # btheme_offsets.h are derived: name is 64 bytes, filepath 1024.
        for expected in ("tui", "common", "name[64]", "filepath[1024]"):
            self.assertIn(expected, field_names)


@unittest.skipUnless(have_zstandard(), "zstandard not installed (pinned in the toolchain)")
class CompressedReferenceTest(unittest.TestCase):
    def test_zstd_variant_is_the_default_save(self) -> None:
        # Blender's default is compressed; a reader that cannot unwrap this reads no ordinary file.
        sdna, meta = sdna_hash.read_blend(COMPRESSED)
        self.assertEqual(meta["compression"], "zstd")
        self.assertEqual(meta["file_format_version"], 1)

    def test_compressed_and_plain_agree(self) -> None:
        plain, _ = sdna_hash.read_blend(BLEND)
        compressed, _ = sdna_hash.read_blend(COMPRESSED)
        self.assertEqual(plain.structure_hash(), compressed.structure_hash())
        self.assertEqual(plain.layout_hash(), compressed.layout_hash())

    def test_frame_seams_do_not_truncate(self) -> None:
        # Blender writes several concatenated frames; a single-frame decompressor stops at the
        # first seam and the DNA1 block goes missing.
        raw = COMPRESSED.read_bytes()
        import zstandard

        single = zstandard.ZstdDecompressor().decompressobj().decompress(raw)
        self.assertLess(len(single), len(sdna_hash.decompress_zstd(raw)))
        self.assertEqual(len(sdna_hash.decompress_zstd(raw)), BLEND.stat().st_size)

    def test_zstd_bytes_without_a_blend_inside_are_refused(self) -> None:
        import zstandard

        payload = zstandard.ZstdCompressor().compress(b"not a blend file at all")
        with mock.patch.object(Path, "read_bytes", return_value=payload):
            with self.assertRaises(sdna_hash.SdnaError) as caught:
                sdna_hash.read_blend(Path("whatever.blend"))
        self.assertIn("not a .blend", str(caught.exception))


class MissingDependencyTest(unittest.TestCase):
    def test_helpful_error_without_zstandard(self) -> None:
        with mock.patch.dict(sys.modules, {"zstandard": None}):
            with self.assertRaises(sdna_hash.SdnaError) as caught:
                sdna_hash.decompress_zstd(sdna_hash.ZSTD_MAGIC + b"\x00" * 16)
        message = str(caught.exception)
        self.assertIn("zstandard", message)
        self.assertIn("requirements.txt", message)


class CorruptStreamTest(unittest.TestCase):
    @unittest.skipUnless(have_zstandard(), "zstandard not installed")
    def test_corrupt_frame_is_reported(self) -> None:
        with self.assertRaises(sdna_hash.SdnaError) as caught:
            sdna_hash.decompress_zstd(sdna_hash.ZSTD_MAGIC + b"\xde\xad\xbe\xef" * 8)
        self.assertIn("corrupt", str(caught.exception))


if __name__ == "__main__":
    unittest.main()
