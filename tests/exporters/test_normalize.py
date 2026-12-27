#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the canonicalisers - the part of a golden-file gate that decides what "same" means.

Each test here is a rule somebody would otherwise have to guess from a diff: which bytes are
allowed to differ between two runs of the same exporter, and which bytes are the export.
"""

from __future__ import annotations

import json
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import normalize  # noqa: E402


def glb(document: dict, binary: bytes = b"") -> bytes:
    text = json.dumps(document).encode("utf-8")
    text += b" " * ((4 - len(text) % 4) % 4)
    body = binary + b"\0" * ((4 - len(binary) % 4) % 4)
    total = 12 + 8 + len(text) + (8 + len(body) if body else 0)
    out = struct.pack("<III", 0x46546C67, 2, total)
    out += struct.pack("<II", len(text), 0x4E4F534A) + text
    if body:
        out += struct.pack("<II", len(body), 0x004E4942) + body
    return out


class FloatTest(unittest.TestCase):
    def test_trailing_zeroes_go_away(self):
        self.assertEqual(normalize.canon_float("0.100000"), "0.1")

    def test_negative_zero_is_zero(self):
        self.assertEqual(normalize.canon_float("-0"), "0")

    def test_integers_stay_integers(self):
        self.assertEqual(normalize.canon_float("1"), "1")

    def test_words_are_not_numbers(self):
        self.assertEqual(normalize.canon_token("usemtl"), "usemtl")

    def test_six_significant_digits(self):
        self.assertEqual(normalize.canon_float("0.123456789"), "0.123457")


class ObjTest(unittest.TestCase):
    SOURCE = (b"\r\n# Blender 5.2.5\r\no Cube\r\nv -0.500000 0.000000 1.000000\r\n"
              b"vn 0.000000 0.000000 1.000000\r\nf 1//1 2//1 3//1\r\n\r\n")

    def test_comments_are_removed_and_counted(self):
        canonical = normalize.canonical_obj(self.SOURCE)
        body = canonical.files["scene.obj"]
        self.assertNotIn(b"#", body)
        self.assertIn("comment lines removed", canonical.notes)

    def test_crlf_is_folded(self):
        canonical = normalize.canonical_obj(self.SOURCE)
        self.assertNotIn(b"\r", canonical.files["scene.obj"])
        self.assertIn("CRLF line endings folded to LF", canonical.notes)

    def test_coordinates_are_canonicalised(self):
        body = normalize.canonical_obj(self.SOURCE).files["scene.obj"].decode()
        self.assertIn("v -0.5 0 1", body)

    def test_face_indices_survive_exactly(self):
        body = normalize.canonical_obj(self.SOURCE).files["scene.obj"].decode()
        self.assertIn("f 1//1 2//1 3//1", body)

    def test_counts_are_reported(self):
        counts = normalize.canonical_obj(self.SOURCE).counts
        self.assertEqual(counts["vertices"], 1)
        self.assertEqual(counts["faces"], 1)

    def test_two_spellings_of_the_same_mesh_agree(self):
        other = self.SOURCE.replace(b"-0.500000", b"-0.5").replace(b"# Blender 5.2.5", b"# Blender 9.9")
        self.assertEqual(normalize.canonical_obj(self.SOURCE).files,
                         normalize.canonical_obj(other).files)


class StlTest(unittest.TestCase):
    def triangle(self) -> bytes:
        return struct.pack("<12fH", 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0)

    def test_the_header_is_zeroed(self):
        data = b"Exported from Blender-5.2.5" .ljust(80, b" ") + struct.pack("<I", 1) + self.triangle()
        canonical = normalize.canonical_stl(data)
        self.assertEqual(canonical.files["scene.stl"][:80], b"\0" * 80)
        self.assertIn("80-byte header zeroed (exporter name and version live there)",
                      canonical.notes)

    def test_the_triangle_count_is_kept(self):
        data = b"\0" * 80 + struct.pack("<I", 2) + self.triangle() * 2
        self.assertEqual(normalize.canonical_stl(data).counts["triangles"], 2)

    def test_an_already_zero_header_is_still_explained(self):
        data = b"\0" * 80 + struct.pack("<I", 1) + self.triangle()
        self.assertIn("header already zero", normalize.canonical_stl(data).notes)

    def test_a_short_file_is_refused(self):
        with self.assertRaises(ValueError):
            normalize.canonical_stl(b"\0" * 40)

    def test_a_wrong_length_is_refused(self):
        data = b"\0" * 80 + struct.pack("<I", 5) + self.triangle()
        with self.assertRaises(ValueError):
            normalize.canonical_stl(data)

    def test_ascii_solid_name_is_dropped(self):
        data = (b"solid Blender-5.2.5\nfacet normal 0 0 1\nouter loop\n"
                b"vertex 0.000000 0.000000 0.000000\nendloop\nendfacet\nendsolid Blender-5.2.5\n")
        canonical = normalize.canonical_stl_ascii(data)
        self.assertTrue(canonical.files["scene.stl"].startswith(b"solid\n"))
        self.assertIn("solid name replaced", canonical.notes)
        self.assertEqual(canonical.counts["triangles"], 1)


class PlyTest(unittest.TestCase):
    HEADER = (b"ply\nformat binary_little_endian 1.0\ncomment Created by Blender 5.2.5\n"
              b"element vertex 3\nproperty float x\nelement face 1\nproperty list uchar int "
              b"vertex_indices\nend_header\n")

    def test_comments_are_removed_from_the_header(self):
        canonical = normalize.canonical_ply(self.HEADER + b"\x00" * 12)
        self.assertNotIn(b"comment", canonical.files["scene.ply"])

    def test_the_binary_body_is_untouched(self):
        body = bytes(range(24))
        canonical = normalize.canonical_ply(self.HEADER + body)
        self.assertTrue(canonical.files["scene.ply"].endswith(body))

    def test_the_counts_come_from_the_header(self):
        counts = normalize.canonical_ply(self.HEADER + b"\x00" * 12).counts
        self.assertEqual(counts, {"vertices": 3, "faces": 1})

    def test_ascii_bodies_are_canonicalised(self):
        header = self.HEADER.replace(b"binary_little_endian", b"ascii")
        canonical = normalize.canonical_ply(header + b"0.500000 0.500000 0.500000\n")
        self.assertIn(b"0.5 0.5 0.5", canonical.files["scene.ply"])

    def test_a_missing_header_end_is_refused(self):
        with self.assertRaises(ValueError):
            normalize.canonical_ply(b"ply\nformat ascii 1.0\n")


class GltfTest(unittest.TestCase):
    DOCUMENT = {
        "asset": {"generator": "Khronos glTF Blender I/O v4.5.40", "version": "2.0"},
        "buffers": [{"byteLength": 4, "uri": "scene.bin"}],
        "images": [{"uri": "/tmp/build/scene/texture.png"}],
        "nodes": [{"name": "Käse", "translation": [0.100000001490116, 0.0, 0.0]}],
    }

    def test_the_generator_is_replaced(self):
        canonical = normalize.canonical_gltf(self.DOCUMENT, b"\0" * 4)
        document = json.loads(canonical.files["scene.gltf"])
        self.assertEqual(document["asset"]["generator"], "<generator>")

    def test_buffer_uris_are_replaced_by_their_index(self):
        canonical = normalize.canonical_gltf(self.DOCUMENT, b"\0" * 4)
        document = json.loads(canonical.files["scene.gltf"])
        self.assertEqual(document["buffers"][0]["uri"], "buffer0.bin")

    def test_image_uris_lose_their_path(self):
        canonical = normalize.canonical_gltf(self.DOCUMENT, b"\0" * 4)
        document = json.loads(canonical.files["scene.gltf"])
        self.assertEqual(document["images"][0]["uri"], "texture.png")

    def test_floats_are_rounded(self):
        canonical = normalize.canonical_gltf(self.DOCUMENT, b"\0" * 4)
        document = json.loads(canonical.files["scene.gltf"])
        self.assertEqual(document["nodes"][0]["translation"][0], 0.1)

    def test_key_order_does_not_decide_the_hash(self):
        reordered = {key: self.DOCUMENT[key] for key in reversed(list(self.DOCUMENT))}
        first = normalize.canonical_gltf(self.DOCUMENT, b"\0" * 4).files
        second = normalize.canonical_gltf(reordered, b"\0" * 4).files
        self.assertEqual(first, second)

    def test_the_binary_buffer_is_kept(self):
        canonical = normalize.canonical_gltf(self.DOCUMENT, b"\1\2\3\4")
        self.assertEqual(canonical.files["buffer0.bin"], b"\1\2\3\4")

    def test_unicode_survives(self):
        canonical = normalize.canonical_gltf(self.DOCUMENT, b"")
        self.assertIn("Käse", canonical.files["scene.gltf"].decode("utf-8"))


class GlbTest(unittest.TestCase):
    DOCUMENT = {"asset": {"generator": "Blender 5.2.5", "version": "2.0"}, "meshes": []}

    def test_round_trip(self):
        canonical = normalize.canonical_glb(glb(self.DOCUMENT, b"\1\2\3\4"))
        document, binary, _ = normalize.split_glb(canonical.files["scene.glb"])
        self.assertEqual(document["asset"]["generator"], "<generator>")
        self.assertEqual(binary, b"\1\2\3\4")

    def test_the_length_field_matches_the_file(self):
        canonical = normalize.canonical_glb(glb(self.DOCUMENT, b"\1\2\3\4"))
        _, _, length = struct.unpack("<III", canonical.files["scene.glb"][:12])
        self.assertEqual(length, len(canonical.files["scene.glb"]))

    def test_chunks_stay_four_byte_aligned(self):
        canonical = normalize.canonical_glb(glb({"asset": {"version": "2.0", "x": "y"}}, b"\1"))
        data = canonical.files["scene.glb"]
        offset = 12
        while offset < len(data):
            length, _ = struct.unpack("<II", data[offset: offset + 8])
            self.assertEqual(length % 4, 0)
            offset += 8 + length

    def test_a_bad_magic_is_refused(self):
        data = bytearray(glb(self.DOCUMENT))
        data[0:4] = b"XXXX"
        with self.assertRaises(ValueError):
            normalize.split_glb(bytes(data))

    def test_a_version_other_than_two_is_refused(self):
        data = bytearray(glb(self.DOCUMENT))
        data[4:8] = struct.pack("<I", 1)
        with self.assertRaises(ValueError):
            normalize.split_glb(bytes(data))

    def test_an_unknown_chunk_is_refused(self):
        text = b"{}" + b" " * 2
        out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(text) + 8)
        out += struct.pack("<II", len(text), 0x4E4F534A) + text
        out += struct.pack("<II", 0, 0xDEADBEEF)
        with self.assertRaises(ValueError):
            normalize.split_glb(out)


class DispatchTest(unittest.TestCase):
    def test_an_unknown_format_is_a_programming_error(self):
        with self.assertRaises(ValueError):
            normalize.canonical("usd", {"scene.usd": b""})

    def test_a_payload_without_a_main_file_is_refused(self):
        with self.assertRaises(ValueError):
            normalize.canonical("gltf", {"buffer0.bin": b""})


if __name__ == "__main__":
    unittest.main()
