# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the delta format: what it rebuilds, what it refuses, and what it costs.

Two things are under test and they are not the same claim:

* **It works.** Every round trip compares the rebuilt bytes to the target, on inputs a real installer
  change produces: a changed window in the middle, an append, a truncation, a file made of one
  repeated byte, an empty file, and a 1 MiB package with four changed kilobytes.

* **It refuses.** A patch is remote input; the format's job is to make every malformed one say what
  is wrong instead of producing bytes that look plausible. Each refusal below is written by hand,
  byte by byte, so the test does not depend on the encoder being wrong in the same way the decoder is.
"""
from __future__ import annotations

import hashlib
import os
import random
import tempfile
import unittest
from pathlib import Path

import delta

HEADER = delta._HEADER
BLOCK = delta.BLOCK_SIZE


def build(source_size: int, target: bytes, operations: list[tuple], *, block: int = BLOCK) -> bytes:
    """Assembles a patch by hand, so a broken decoder is tested against a broken patch."""
    body = bytearray()
    for operation in operations:
        kind = operation[0]
        body.append(kind)
        if kind == delta._OP_COPY:
            body += delta._OP_COPY_TAIL.pack(operation[1], operation[2])
        else:
            body += delta._OP_ADD_TAIL.pack(len(operation[1]))
            body += operation[1]
    header = HEADER.pack(
        delta.MAGIC, delta.FORMAT_VERSION, block, source_size, len(target),
        hashlib.sha256(target).digest(), len(operations),
    )
    return header + bytes(body)


class RoundTripTest(unittest.TestCase):
    """The encoder and the decoder agree - on the inputs a release actually has."""

    def round_trip(self, source: bytes, target: bytes) -> delta.DeltaStats:
        patch = delta.create_delta(source, target)
        self.assertEqual(delta.apply_delta(source, patch), target)
        return delta.stats(patch)

    def test_identical_files_cost_a_header_and_one_copy(self) -> None:
        data = os.urandom(50_000)
        counted = self.round_trip(data, data)
        self.assertEqual(counted.additions, 0)
        self.assertEqual(counted.copies, 1)
        self.assertLess(counted.patch_bytes, 200)

    def test_a_changed_window_in_the_middle(self) -> None:
        base = os.urandom(300_000)
        changed = base[:100_000] + os.urandom(4_096) + base[104_192:]
        counted = self.round_trip(base, changed)
        self.assertLess(counted.ratio, 0.05, "a 4 KiB edit in 300 KiB should not cost 5 %")
        self.assertGreaterEqual(counted.copies, 2)

    def test_an_append_is_a_copy_and_a_tail(self) -> None:
        base = os.urandom(120_000)
        counted = self.round_trip(base, base + os.urandom(5_000))
        self.assertEqual(counted.additions, 1)

    def test_a_prepend_shifts_the_alignment_and_still_finds_the_rest(self) -> None:
        base = os.urandom(120_000)
        counted = self.round_trip(base, os.urandom(777) + base)
        self.assertLess(counted.ratio, 0.10)

    def test_a_truncation(self) -> None:
        base = os.urandom(200_000)
        self.round_trip(base, base[:90_000])

    def test_a_file_of_one_repeated_byte(self) -> None:
        # The worst case for a rolling hash: every window collides, so the match has to be verified.
        base = b"\x00" * 100_000
        self.round_trip(base, b"\x00" * 100_000 + b"\x01" * 4_096)
        self.round_trip(b"\xaa" * 20_000, b"\xaa" * 20_000)

    def test_empty_cases(self) -> None:
        self.round_trip(b"", b"")
        self.round_trip(b"", b"a whole new file")
        self.round_trip(b"a whole old file", b"")

    def test_sizes_around_the_block_boundary(self) -> None:
        base = os.urandom(BLOCK * 2)
        for size in (BLOCK - 1, BLOCK, BLOCK + 1, BLOCK * 2):
            with self.subTest(size=size):
                self.round_trip(base, os.urandom(size))

    def test_a_one_megabyte_package_with_four_changed_kilobytes(self) -> None:
        random.seed(1234)
        base = bytes(random.getrandbits(8) for _ in range(1 << 20))
        position = 500_000
        changed = base[:position] + os.urandom(4096) + base[position + 4096 :]
        counted = self.round_trip(base, changed)
        self.assertLess(counted.ratio, 0.02)
        self.assertLess(counted.patch_bytes, 20_000)

    def test_creating_twice_produces_the_same_bytes(self) -> None:
        base = os.urandom(80_000)
        target = base[:40_000] + os.urandom(500) + base[40_500:]
        first = delta.create_delta(base, target)
        second = delta.create_delta(bytes(base), bytes(target))
        self.assertEqual(first, second)


class RefusalTest(unittest.TestCase):
    """Every malformed patch names its own cause, and none of them produces output."""

    def assert_reason(self, patch: bytes, reason: str, source: bytes = b"0123456789") -> None:
        with self.assertRaises(delta.DeltaError) as caught:
            delta.apply_delta(source, patch)
        self.assertEqual(caught.exception.reason, reason, str(caught.exception))

    def test_a_file_that_is_not_a_patch(self) -> None:
        # Long enough to reach the header check, so the failure is about the magic and not the length.
        self.assert_reason(b"PK\x03\x04 whatever this is" + bytes(60), "format")

    def test_a_truncated_header(self) -> None:
        self.assert_reason(delta.MAGIC + b"\x01\x00", "truncated")

    def test_a_format_version_from_the_future(self) -> None:
        patch = bytearray(build(10, b"0123456789", [(delta._OP_COPY, 0, 10)]))
        patch[4:6] = (delta.FORMAT_VERSION + 1).to_bytes(2, "little")
        self.assert_reason(bytes(patch), "version")

    def test_an_operation_list_that_ends_early(self) -> None:
        patch = bytearray(build(10, b"0123456789", [(delta._OP_COPY, 0, 10)]))
        # The header claims three operations; only one follows.
        patch[HEADER.size - 4 : HEADER.size] = (3).to_bytes(4, "little")
        self.assert_reason(bytes(patch), "truncated")

    def test_an_unknown_operation(self) -> None:
        patch = bytearray(build(10, b"0123456789", [(delta._OP_COPY, 0, 10)]))
        patch[HEADER.size] = 9
        self.assert_reason(bytes(patch), "format")

    def test_a_copy_that_runs_past_the_base(self) -> None:
        self.assert_reason(build(10, b"0123456789", [(delta._OP_COPY, 5, 10)]), "bounds")

    def test_an_add_that_claims_more_than_the_patch_holds(self) -> None:
        patch = bytearray(build(10, b"0123456789", [(delta._OP_ADD, b"0123456789")]))
        patch[HEADER.size + 1 : HEADER.size + 5] = (200).to_bytes(4, "little")
        self.assert_reason(bytes(patch), "truncated")

    def test_bytes_after_the_last_operation(self) -> None:
        patch = build(10, b"0123456789", [(delta._OP_COPY, 0, 10)]) + b"junk"
        self.assert_reason(patch, "trailing")

    def test_a_base_of_the_wrong_size(self) -> None:
        patch = build(10, b"0123456789", [(delta._OP_COPY, 0, 10)])
        self.assert_reason(patch, "size", source=b"01234")

    def test_operations_that_produce_too_few_bytes(self) -> None:
        self.assert_reason(build(10, b"0123456789", [(delta._OP_COPY, 0, 4)]), "size")

    def test_operations_that_produce_too_many_bytes(self) -> None:
        self.assert_reason(build(10, b"0123456789", [(delta._OP_COPY, 0, 10), (delta._OP_COPY, 0, 1)]), "size")

    def test_a_tampered_payload_is_caught_by_the_digest(self) -> None:
        target = b"0123456789"
        patch = bytearray(build(10, target, [(delta._OP_COPY, 0, 10)]))
        # Flip one byte of the *target* the header promises, so the copy itself is legal.
        header = bytearray(patch[: HEADER.size])
        header[26] ^= 0xFF  # first byte of the 32-byte digest (magic 4, version 2, block 4, sizes 16)
        self.assert_reason(bytes(header) + bytes(patch[HEADER.size:]), "digest")


class FileTest(unittest.TestCase):
    """The two file entry points, including "nothing is left behind when it fails"."""

    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.source = self.directory / "old.bin"
        self.target = self.directory / "new.bin"
        self.patch = self.directory / "package.scdl"
        self.output = self.directory / "rebuilt.bin"
        base = os.urandom(60_000)
        self.source.write_bytes(base)
        self.target.write_bytes(base[:20_000] + b"changed" * 100 + base[27_000:])

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def test_a_round_trip_through_files(self) -> None:
        counted = delta.create_delta_files(self.source, self.target, self.patch)
        self.assertEqual(counted.source_bytes, 60_000)
        self.assertTrue(self.patch.is_file())
        digest = delta.apply_delta_files(self.source, self.patch, self.output)
        self.assertEqual(digest, hashlib.sha256(self.target.read_bytes()).hexdigest())
        self.assertEqual(self.output.read_bytes(), self.target.read_bytes())

    def test_a_bad_patch_writes_nothing(self) -> None:
        delta.create_delta_files(self.source, self.target, self.patch)
        broken = bytearray(self.patch.read_bytes())
        broken[HEADER.size] = 9  # unknown operation
        self.patch.write_bytes(bytes(broken))
        with self.assertRaises(delta.DeltaError):
            delta.apply_delta_files(self.source, self.patch, self.output)
        self.assertFalse(self.output.exists())
        self.assertFalse(self.output.with_name(self.output.name + ".part").exists())

    def test_a_source_of_the_wrong_revision_writes_nothing(self) -> None:
        delta.create_delta_files(self.source, self.target, self.patch)
        self.source.write_bytes(os.urandom(60_000))
        with self.assertRaises(delta.DeltaError) as caught:
            delta.apply_delta_files(self.source, self.patch, self.output)
        self.assertIn(caught.exception.reason, {"digest"})
        self.assertFalse(self.output.exists())

    def test_verify_reports_the_counts_without_a_base_file(self) -> None:
        counted = delta.create_delta_files(self.source, self.target, self.patch)
        reread = delta.stats(self.patch.read_bytes())
        self.assertEqual(reread, counted)
        self.assertGreater(reread.copies + reread.additions, 0)


class CliTest(unittest.TestCase):
    """The three subcommands, including their exit codes - which is what a release script reads."""

    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.source = self.directory / "a.bin"
        self.target = self.directory / "b.bin"
        self.patch = self.directory / "p.scdl"
        self.output = self.directory / "out.bin"
        self.source.write_bytes(b"base" * 1000)
        self.target.write_bytes(b"base" * 500 + b"different" * 100 + b"base" * 500)

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def test_create_verify_apply(self) -> None:
        self.assertEqual(
            delta.main(["create", "--source", str(self.source), "--target", str(self.target),
                        "--out", str(self.patch)]),
            delta.EXIT_OK,
        )
        self.assertEqual(delta.main(["verify", "--delta", str(self.patch)]), delta.EXIT_OK)
        digest = hashlib.sha256(self.target.read_bytes()).hexdigest()
        self.assertEqual(
            delta.main(["apply", "--source", str(self.source), "--delta", str(self.patch),
                        "--out", str(self.output), "--sha256", digest]),
            delta.EXIT_OK,
        )
        self.assertEqual(self.output.read_bytes(), self.target.read_bytes())

    def test_an_expected_digest_that_does_not_match_removes_the_result(self) -> None:
        delta.main(["create", "--source", str(self.source), "--target", str(self.target),
                    "--out", str(self.patch)])
        code = delta.main(["apply", "--source", str(self.source), "--delta", str(self.patch),
                           "--out", str(self.output), "--sha256", "0" * 64])
        self.assertEqual(code, delta.EXIT_DIGEST)
        self.assertFalse(self.output.exists())

    def test_verifying_something_that_is_not_a_patch(self) -> None:
        self.patch.write_bytes(b"nonsense")
        self.assertEqual(delta.main(["verify", "--delta", str(self.patch)]), delta.EXIT_FORMAT)


if __name__ == "__main__":
    unittest.main()
