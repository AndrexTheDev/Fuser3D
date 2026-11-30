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
               version: bytes = b"502") -> bytes:
    """Wrap an SDNA blob in a minimal .blend container with a dummy block first."""
    endian_char = b"v" if endian == "little" else b"V"
    pointer_char = b"-" if pointer_size == 8 else b"_"
    out = bytearray(b"BLENDER" + pointer_char + endian_char + version)

    def block(code: bytes, payload: bytes) -> None:
        out.extend(code)
        out.extend(struct.pack(_pfx(endian) + "I", len(payload)))
        out.extend(b"\0" * pointer_size)          # old memory address
        out.extend(struct.pack(_pfx(endian) + "i", 0))  # sdna index
        out.extend(struct.pack(_pfx(endian) + "i", 0))  # count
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
            endian, pointer_size = "little", 8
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


if __name__ == "__main__":
    unittest.main(verbosity=2)
