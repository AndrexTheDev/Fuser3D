#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the reference generator's container comparison.

`make_reference.py` needs `bpy` to run, but the part that decides whether two `.blend` containers
agree is pure data handling - and it was wrong: it compared the fingerprint JSON (which has no
`file_format_version` key) against the metadata (which does), so every real run reported one
problem and exited 1. These tests pin the halves apart.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import make_reference  # noqa: E402


def have_zstandard() -> bool:
    try:
        import zstandard  # noqa: F401
    except ImportError:
        return False
    return True


def fingerprint_json(**overrides) -> dict:
    base = {
        "structure_hash": "b6a57c27" * 8,
        "layout_hash": "5dae3051" * 8,
        "structs": {},
    }
    base.update(overrides)
    return base


def metadata(**overrides) -> dict:
    base = {
        "source": "x.blend",
        "kind": "blend",
        "blend_version": "0502",
        "file_format_version": 1,
        "endian": "little",
        "pointer_size": 8,
    }
    base.update(overrides)
    return base


class CompareVariantsTest(unittest.TestCase):
    def test_identical_containers_report_nothing(self) -> None:
        self.assertEqual(
            make_reference.compare_variants(
                fingerprint_json(), metadata(), fingerprint_json(), metadata(compression="zstd")
            ),
            [],
        )

    def test_the_json_has_no_format_version_and_that_is_not_a_problem(self) -> None:
        # The regression: the JSON side of the comparison never carries `file_format_version`.
        one = fingerprint_json()
        two = fingerprint_json()
        self.assertNotIn("file_format_version", two)
        self.assertEqual(
            make_reference.compare_variants(one, metadata(), two, metadata(compression="zstd")),
            [],
        )

    def test_a_different_structure_is_reported(self) -> None:
        problems = make_reference.compare_variants(
            fingerprint_json(), metadata(), fingerprint_json(structure_hash="0000"), metadata()
        )
        self.assertEqual(len(problems), 1)
        self.assertIn("structure_hash", problems[0])

    def test_a_different_layout_is_reported(self) -> None:
        problems = make_reference.compare_variants(
            fingerprint_json(), metadata(), fingerprint_json(layout_hash="ff"), metadata()
        )
        self.assertEqual(len(problems), 1)
        self.assertIn("layout_hash", problems[0])

    def test_a_different_format_is_reported_with_both_numbers(self) -> None:
        problems = make_reference.compare_variants(
            fingerprint_json(), metadata(), fingerprint_json(), metadata(file_format_version=2)
        )
        self.assertEqual(len(problems), 1)
        self.assertIn("format", problems[0])
        self.assertIn("1 vs 2", problems[0])

    def test_a_missing_format_version_counts_as_zero_on_both_sides(self) -> None:
        problems = make_reference.compare_variants(
            fingerprint_json(),
            {k: v for k, v in metadata().items() if k != "file_format_version"},
            fingerprint_json(),
            {k: v for k, v in metadata().items() if k != "file_format_version"},
        )
        self.assertEqual(problems, [])

    @unittest.skipUnless(have_zstandard(), "zstandard not installed (pinned in the toolchain)")
    def test_the_true_reference_pair_matches(self) -> None:
        # The committed fixture: uncompressed and zstd variant share the SDNA.
        root = Path(__file__).resolve().parents[2]
        plain = root / "sdna" / "ref-5.2.blend"
        compressed = root / "sdna" / "ref-5.2-compressed.blend"
        if not (plain.is_file() and compressed.is_file()):
            self.skipTest("reference fixtures are not in the checkout")
        first, first_meta = make_reference.fingerprint(plain)
        second, second_meta = make_reference.fingerprint(compressed)
        self.assertEqual(
            make_reference.compare_variants(first, first_meta, second, second_meta), []
        )
        self.assertEqual(second_meta["compression"], "zstd")


if __name__ == "__main__":
    unittest.main()
