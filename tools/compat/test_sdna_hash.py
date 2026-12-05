#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for sdna_hash.py using synthetic SDNA blobs.

Run:  python -m unittest discover -s tools/compat -v
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import sdna_hash as sh  # noqa: E402


# --------------------------------------------------------------------------- #
# Fixture builder
# --------------------------------------------------------------------------- #

def _pad4(buf: bytearray) -> None:
    while len(buf) % 4:
        buf.append(0)


_PREFIX = {"little": "<", "big": ">"}


def _pfx(endian: str) -> str:
    return _PREFIX[endian]


def build_sdna(
    names: list[str],
    types: list[str],
    type_sizes: list[int],
    structs: list[tuple[int, list[tuple[int, int]]]],
    endian: str = "little",
) -> bytes:
    """Build a syntactically valid SDNA blob, mirroring Blender's writer."""
    out = bytearray(b"SDNA")

    out += b"NAME" + struct.pack(_pfx(endian) + "I", len(names))
    for name in names:
        out += name.encode("ascii") + b"\0"
    _pad4(out)

    out += b"TYPE" + struct.pack(_pfx(endian) + "I", len(types))
    for type_name in types:
        out += type_name.encode("ascii") + b"\0"
    _pad4(out)

    out += b"TLEN"
    out += struct.pack(_pfx(endian) + f"{len(type_sizes)}H", *type_sizes)
    _pad4(out)

    out += b"STRC" + struct.pack(_pfx(endian) + "I", len(structs))
    for type_index, fields in structs:
        out += struct.pack(_pfx(endian) + "HH", type_index, len(fields))
        for field_type, field_name in fields:
            out += struct.pack(_pfx(endian) + "HH", field_type, field_name)
    return bytes(out)


# A tiny but realistic schema:
#   names : 0 id, 1 next, 2 prev, 3 name, 4 obmat, 5 totcol
#   types : 0 char, 1 int, 2 float, 3 *, 4 ID, 5 Object
#   sizes : 1, 4, 4, 8, 24, 40
BASE_NAMES = ["id", "next", "prev", "name", "obmat", "totcol"]
BASE_TYPES = ["char", "int", "float", "*", "ID", "Object"]
BASE_SIZES = [1, 4, 4, 8, 24, 40]
BASE_STRUCTS = [
    (4, [(0, 3), (1, 0)]),                                  # ID  {char name[..]; int id;}
    (5, [(3, 1), (3, 2), (4, 0), (1, 5), (2, 4)]),          # Object {*next; *prev; ID id; int totcol; float obmat}
]


def make_blend(sdna_blob: bytes, *, endian: str = "little", pointer_size: int = 8,
               version: bytes = b"502", format_version: int = 0) -> bytes:
    """Wrap an SDNA blob in a .blend container, in either format Blender writes.

    format_version 0  -> 12-byte header, BHead4/SmallBHead8 (Blender <= 4.x, and 5.x with the
                         legacy flag)
    format_version 1  -> 17-byte header, LargeBHead8 with 64-bit lengths (Blender >= 5.0,
                         the default since then)
    """
    if format_version == 1:
        header = b"BLENDER" + b"17" + b"-" + b"01" + b"v" + version
        # The v1 header has no endianness marker: it is little-endian by definition, and
        # `block()` below packs with the same format, so no struct object is needed here.
    else:
        endian_char = b"v" if endian == "little" else b"V"
        pointer_char = b"-" if pointer_size == 8 else b"_"
        header = b"BLENDER" + pointer_char + endian_char + version
        # `block()` packs with the same format below; the header alone needs no struct object.

    out = bytearray(header)

    def block(code: bytes, payload: bytes, *, nr: int = 1, sdna_nr: int = 0) -> None:
        if format_version == 1:
            out.extend(struct.pack("<4siQqq", code, sdna_nr, 0, len(payload), nr))
        elif pointer_size == 8:
            out.extend(struct.pack(
                _pfx(endian) + "4siQii", code, len(payload), 0, sdna_nr, nr
            ))
        else:
            out.extend(struct.pack(
                _pfx(endian) + "4siIii", code, len(payload), 0, sdna_nr, nr
            ))
        out.extend(payload)

    block(b"DATA", b"\x01\x02\x03")
    block(b"DNA1", sdna_blob)
    block(b"ENDB", b"")
    return bytes(out)


# --------------------------------------------------------------------------- #
# Tests
# --------------------------------------------------------------------------- #

class TestParsing(unittest.TestCase):
    def test_parse_structure(self) -> None:
        sdna = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        self.assertEqual([s.name for s in sdna.structs], ["ID", "Object"])
        self.assertEqual(len(sdna.structs[1].fields), 5)
        self.assertEqual(sdna.structs[1].fields[0].type_name, "*")
        self.assertEqual(sdna.structs[1].fields[0].name, "next")
        self.assertEqual(sdna.structs[0].size, 24)
        self.assertTrue(sdna.is_pointer_type(3))
        self.assertFalse(sdna.is_pointer_type(1))

    def test_odd_name_lengths_need_alignment(self) -> None:
        # "ab" + \0 -> odd total; the writer pads to 4 bytes before TYPE.
        sdna = build_sdna(["ab", "cd"], ["int"], [4], [(0, [(0, 0), (0, 1)])])
        parsed = sh.parse_sdna(sdna)
        self.assertEqual(parsed.names, ["ab", "cd"])
        self.assertEqual(parsed.types, ["int"])

    def test_big_endian_block(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS, endian="big")
        sdna = sh.parse_sdna(blob, endian="big")
        self.assertEqual(len(sdna.structs), 2)
        self.assertEqual(sdna.structs[1].size, 40)

    def test_current_container_format_is_read(self) -> None:
        # Blender >= 5.0 writes this by default: 17-byte header, LargeBHead8 with int64 lengths.
        # A reader that only knew the historic header would reject every file from the pinned
        # upstream version - which is exactly what this test prevents from coming back.
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "current.blend"
            path.write_bytes(make_blend(blob, format_version=1, version=b"0500"))
            sdna, meta = sh.read_blend(path)
        self.assertEqual(meta["kind"], "blend")
        self.assertEqual(meta["file_format_version"], 1)
        self.assertEqual(meta["blend_version"], "0500")
        self.assertEqual(meta["pointer_size"], 8)
        self.assertEqual([s.name for s in sdna.structs], ["ID", "Object"])

    def test_both_formats_produce_the_same_fingerprints(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        legacy = sh.parse_sdna(blob)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "current.blend"
            path.write_bytes(make_blend(blob, format_version=1, version=b"0500"))
            current, _ = sh.read_blend(path)
        self.assertEqual(legacy.structure_hash(), current.structure_hash())
        self.assertEqual(legacy.layout_hash(), current.layout_hash())

    def test_legacy_32bit_container_is_read(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "legacy32.blend"
            path.write_bytes(make_blend(blob, pointer_size=4))
            sdna, meta = sh.read_blend(path)
        self.assertEqual(meta["pointer_size"], 4)
        self.assertEqual(meta["file_format_version"], 0)
        self.assertEqual(len(sdna.structs), 2)

    def test_legacy_big_endian_container_is_read(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS, endian="big")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "bigendian.blend"
            path.write_bytes(make_blend(blob, endian="big"))
            sdna, meta = sh.read_blend(path)
        self.assertEqual(meta["endian"], "big")
        self.assertEqual(len(sdna.structs), 2)

    def test_blend_container_is_read(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fixture.blend"
            path.write_bytes(make_blend(blob))
            sdna, meta = sh.read_blend(path)
        self.assertEqual(meta["kind"], "blend")
        self.assertEqual(meta["blend_version"], "502")
        self.assertEqual(meta["pointer_size"], 8)
        self.assertEqual(len(sdna.structs), 2)

    def test_missing_magic_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "nope.blend"
            path.write_bytes(b"NOTBLEND" + b"\0" * 32)
            with self.assertRaises(sh.SdnaError):
                sh.read_blend(path)

    def test_truncated_blob_is_rejected(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        with self.assertRaises(sh.SdnaError):
            sh.parse_sdna(blob[: len(blob) // 2])

    def test_missing_dna_block_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "nodna.blend"
            pointer_size = 8
            out = bytearray(b"BLENDER-" + b"v" + b"502")
            out += b"DATA" + struct.pack("<I", 3) + b"\0" * pointer_size
            out += struct.pack("<i", 0) + struct.pack("<i", 0) + b"abc"
            out += b"ENDB" + struct.pack("<I", 0) + b"\0" * pointer_size
            out += struct.pack("<i", 0) + struct.pack("<i", 0)
            path.write_bytes(bytes(out))
            with self.assertRaises(sh.SdnaError):
                sh.read_blend(path)


class TestFingerprints(unittest.TestCase):
    def test_identical_schema_same_hashes(self) -> None:
        a = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        b = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        self.assertEqual(a.structure_hash(), b.structure_hash())
        self.assertEqual(a.layout_hash(), b.layout_hash())

    def test_pointer_size_is_normalized(self) -> None:
        # A 32-bit build (4-byte pointers) must not fail conformance against a 64-bit
        # reference: pointer fields are encoded as "P", not by byte size.
        sizes_32 = list(BASE_SIZES)
        sizes_32[3] = 4
        a = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        b = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, sizes_32, BASE_STRUCTS))
        self.assertEqual(a.structure_hash(), b.structure_hash())
        self.assertEqual(a.layout_hash(), b.layout_hash())

    def test_layout_hash_detects_value_type_size(self) -> None:
        # "float" becoming 8 bytes while names stay identical is exactly the silent
        # ABI break this tool exists to catch.
        widened = list(BASE_SIZES)
        widened[2] = 8
        a = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        b = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, widened, BASE_STRUCTS))
        self.assertEqual(a.structure_hash(), b.structure_hash())
        self.assertNotEqual(a.layout_hash(), b.layout_hash())

    def test_reordering_changes_structure_hash(self) -> None:
        reordered = [
            (4, [(0, 3), (1, 0)]),
            (5, [(3, 2), (3, 1), (4, 0), (1, 5), (2, 4)]),  # prev/next swapped
        ]
        a = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        b = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, reordered))
        self.assertNotEqual(a.structure_hash(), b.structure_hash())

    def test_hash_is_stable_against_volatile_metadata(self) -> None:
        sdna = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        one = sdna.to_json({"source": "a.blend", "kind": "blend"})
        two = sdna.to_json({"source": "elsewhere.blend", "kind": "blend"})
        self.assertEqual(one["structure_hash"], two["structure_hash"])
        self.assertEqual(one["layout_hash"], two["layout_hash"])


class TestComparison(unittest.TestCase):
    def setUp(self) -> None:
        self.sdna = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS))
        self.reference = self.sdna.to_json({"kind": "blend", "pointer_size": 8})

    def test_identical_is_clean(self) -> None:
        self.assertEqual(sh.compare(self.reference, self.reference), [])

    def test_added_field_is_detected(self) -> None:
        names = BASE_NAMES + ["flag"]
        types = BASE_TYPES + ["short"]
        sizes = BASE_SIZES + [2]
        structs = [
            (4, [(0, 3), (1, 0)]),
            (5, [(3, 1), (3, 2), (4, 0), (1, 5), (2, 4), (6, 6)]),
        ]
        changed = sh.parse_sdna(build_sdna(names, types, sizes, structs))
        problems = sh.compare(self.reference, changed.to_json({"kind": "blend"}))
        self.assertTrue(any("layout_hash differs" in p for p in problems))
        self.assertTrue(any("Object" in p and "added" in p for p in problems))

    def test_size_change_is_detected(self) -> None:
        sizes = list(BASE_SIZES)
        sizes[5] = 48  # Object grows by 8 bytes
        changed = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, sizes, BASE_STRUCTS))
        problems = sh.compare(self.reference, changed.to_json({"kind": "blend"}))
        self.assertTrue(any("size 40 -> 48" in p for p in problems), problems)

    def test_missing_struct_is_detected(self) -> None:
        reduced = sh.parse_sdna(build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS[:1]))
        problems = sh.compare(self.reference, reduced.to_json({"kind": "blend"}))
        self.assertTrue(any("missing" in p for p in problems), problems)


class TestCli(unittest.TestCase):
    def test_dump_then_expect_ok(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "t.blend"
            target.write_bytes(make_blend(blob))
            ref = Path(tmp) / "ref.json"
            self.assertEqual(sh.main([str(target), "--dump", str(ref)]), 0)
            self.assertTrue(ref.exists())
            self.assertEqual(sh.main([str(target), "--expect", str(ref)]), 0)

    def test_expect_fails_on_mismatch(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "t.blend"
            target.write_bytes(make_blend(blob))
            ref = Path(tmp) / "ref.json"
            sh.main([str(target), "--dump", str(ref)])
            data = json.loads(ref.read_text())
            data["structs"]["Object"]["size"] += 8
            data["layout_hash"] = "0" * 64
            ref.write_text(json.dumps(data))
            self.assertEqual(sh.main([str(target), "--expect", str(ref)]), 1)

    def test_bad_file_exit_code(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "broken.blend"
            path.write_bytes(b"garbage")
            self.assertEqual(sh.main([str(path)]), 2)


class TestContainerFormat(unittest.TestCase):
    """Header and block-header parsing for both .blend container formats.

    The layout constants are cross-checked against Blender's own pure-Python reader
    (`scripts/modules/_blendfile_header.py`): BHead4 is 20 bytes, SmallBHead8 is 24,
    LargeBHead8 is 32.
    """

    def test_block_header_sizes_match_blender(self) -> None:
        cases = [
            (sh.parse_blend_header(b"BLENDER-v502" + b"\0" * 64), 24),          # SmallBHead8
            (sh.parse_blend_header(b"BLENDER_v502" + b"\0" * 64), 20),          # BHead4
            (sh.parse_blend_header(b"BLENDER17-01v0500" + b"\0" * 64), 32),     # LargeBHead8
        ]
        for header, expected in cases:
            self.assertEqual(header.block_header.size, expected, header)

    def test_legacy_header_fields(self) -> None:
        header = sh.parse_blend_header(b"BLENDER_v503" + b"\0" * 64)
        self.assertEqual(header.format_version, 0)
        self.assertEqual(header.pointer_size, 4)
        self.assertEqual(header.endian, "little")
        self.assertEqual(header.version, "503")
        self.assertEqual(header.size, 12)

    def test_current_header_fields(self) -> None:
        header = sh.parse_blend_header(b"BLENDER17-01v0500" + b"\0" * 64)
        self.assertEqual(header.format_version, 1)
        self.assertEqual(header.pointer_size, 8)
        self.assertEqual(header.endian, "little")
        self.assertEqual(header.version, "0500")
        self.assertEqual(header.size, 17)

    def test_header_variants_are_validated(self) -> None:
        cases = {
            b"BLENDER16-01v0500": "header size",
            b"BLENDER17-02v0500": "format version 2",
            b"BLENDER17x01v0500": "separator",
            b"BLENDER17-01x0500": "endianness",
            b"BLENDER1x-01v0500": "header size",
            b"BLENDER-x502": "endianness",
        }
        for header, needle in cases.items():
            with self.subTest(header=header):
                with self.assertRaises(sh.SdnaError) as caught:
                    sh.parse_blend_header(header + b"\0" * 32)
                self.assertIn(needle.lower(), str(caught.exception).lower())

    def test_negative_block_length_is_rejected(self) -> None:
        header_bytes = b"BLENDER17-01v0500"
        block = struct.pack("<4siQqq", b"DNA1", 0, 0, -8, 1)
        header = sh.parse_blend_header(header_bytes + block)
        with self.assertRaises(sh.SdnaError) as caught:
            list(sh.iter_blocks(header_bytes + block, header))
        self.assertIn("negative", str(caught.exception))

    def test_missing_dna1_is_reported(self) -> None:
        header_bytes = b"BLENDER17-01v0500"
        endb = struct.pack("<4siQqq", b"ENDB", 0, 0, 0, 1)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "nodna.blend"
            path.write_bytes(header_bytes + endb)
            with self.assertRaises(sh.SdnaError) as caught:
                sh.read_blend(path)
        self.assertIn("DNA1", str(caught.exception))

    def test_short_legacy_endb_is_tolerated(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        container = make_blend(blob)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "shortendb.blend"
            path.write_bytes(container[:-8])  # ENDB truncated to code+len
            sdna, meta = sh.read_blend(path)
        self.assertEqual(meta["kind"], "blend")
        self.assertEqual(len(sdna.structs), 2)

    def test_truncated_block_header_is_rejected(self) -> None:
        blob = build_sdna(BASE_NAMES, BASE_TYPES, BASE_SIZES, BASE_STRUCTS)
        container = make_blend(blob, format_version=1, version=b"0500")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "truncated.blend"
            path.write_bytes(container[:40])
            with self.assertRaises(sh.SdnaError) as caught:
                sh.read_blend(path)
        self.assertIn("truncated", str(caught.exception))

    def test_unknown_container_version_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "future.blend"
            path.write_bytes(b"BLENDER17-03v0700" + b"\0" * 64)
            with self.assertRaises(sh.SdnaError) as caught:
                sh.read_blend(path)
        self.assertIn("version 3", str(caught.exception))


if __name__ == "__main__":
    unittest.main(verbosity=2)
