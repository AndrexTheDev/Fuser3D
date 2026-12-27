# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the cross-compilation checker.

The interesting part is not "does zig exist" but "does this tool notice the wrong architecture".
So the PE/ELF readers are tested against hand-built headers, and the target table is checked
against the numbers from the Windows headers. A full cross-build runs only when asked
(SCULPER_CROSS_TESTS=1): it takes about a minute and a half, which is too long to sit in the
default suite, but short enough for a dedicated CI job.
"""

from __future__ import annotations

import contextlib
import io
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import cross_compile as cc


def make_pe(machine: int = 0x8664, magic: int = 0x20B, subsystem: int = 3) -> bytes:
    """A minimal but structurally valid PE header, enough for the fields we read."""
    pe_offset = 0x40
    data = bytearray(0x400)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, pe_offset)
    data[pe_offset:pe_offset + 4] = b"PE\0\0"
    struct.pack_into("<H", data, pe_offset + 4, machine)
    struct.pack_into("<H", data, pe_offset + 6, 2)          # number of sections
    struct.pack_into("<H", data, pe_offset + 20, 0xF0)      # size of optional header
    struct.pack_into("<H", data, pe_offset + 24, magic)
    struct.pack_into("<H", data, pe_offset + 24 + 68, subsystem)
    return bytes(data)


def make_elf(machine: int = 0x3E, in_class: int = 2) -> bytes:
    data = bytearray(0x400)
    data[0:4] = b"\x7fELF"
    data[4] = in_class
    struct.pack_into("<H", data, 18, machine)
    return bytes(data)


class PeTest(unittest.TestCase):
    def test_reads_the_fields_that_matter(self) -> None:
        info = cc.pe_info(make_pe())
        self.assertEqual(info["machine"], 0x8664)
        self.assertEqual(info["machine_name"], "x86-64")
        self.assertEqual(info["magic"], 0x20B)
        self.assertEqual(info["sections"], 2)
        self.assertEqual(info["subsystem"], 3)

    def test_arm64_is_named(self) -> None:
        info = cc.pe_info(make_pe(machine=0xAA64))
        self.assertEqual(info["machine_name"], "ARM64")

    def test_unknown_machine_is_reported_not_guessed(self) -> None:
        info = cc.pe_info(make_pe(machine=0x1234))
        self.assertIn("unknown", info["machine_name"])

    def test_garbage_is_refused(self) -> None:
        with self.assertRaises(ValueError):
            cc.pe_info(b"not an executable")
        with self.assertRaises(ValueError):
            cc.pe_info(b"MZ" + b"\0" * 0x3C + b"\0\0\0\0" + b"\0" * 64)


class ElfTest(unittest.TestCase):
    def test_reads_the_machine(self) -> None:
        self.assertEqual(cc.elf_info(make_elf())["machine_name"], "x86-64")

    def test_refuses_32_bit(self) -> None:
        with self.assertRaises(ValueError):
            cc.elf_info(make_elf(in_class=1))

    def test_refuses_non_elf(self) -> None:
        with self.assertRaises(ValueError):
            cc.elf_info(b"MZ" + b"\0" * 64)


class TargetTest(unittest.TestCase):
    def test_windows_targets_are_pe(self) -> None:
        windows = [t for t in cc.TARGETS if "windows" in t.triple]
        self.assertTrue(windows)
        for target in windows:
            self.assertEqual(target.kind, "pe")
            self.assertTrue(target.extension == ".exe")

    def test_machine_types_match_the_windows_headers(self) -> None:
        by_triple = {target.triple: target for target in cc.TARGETS}
        self.assertEqual(by_triple["x86_64-windows-gnu"].machine, 0x8664)
        self.assertEqual(by_triple["aarch64-windows-gnu"].machine, 0xAA64)

    def test_names_are_filename_safe(self) -> None:
        for target in cc.TARGETS:
            self.assertNotIn("-", target.name)

    def test_wrong_architecture_is_caught(self) -> None:
        # An x86-64 binary offered for the ARM64 target must be rejected: that is the mistake
        # this tool exists for.
        target = next(t for t in cc.TARGETS if t.triple == "aarch64-windows-gnu")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "wrong.exe"
            path.write_bytes(make_pe(machine=0x8664))
            problems = cc.verify(target, path)
        self.assertTrue(any("0x8664" in problem for problem in problems), problems)
        self.assertTrue(any("aa64" in problem.lower() for problem in problems), problems)

    def test_pe32_is_caught(self) -> None:
        target = next(t for t in cc.TARGETS if t.triple == "x86_64-windows-gnu")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "pe32.exe"
            path.write_bytes(make_pe(magic=0x10B))
            problems = cc.verify(target, path)
        self.assertTrue(any("PE32+" in problem for problem in problems), problems)

    def test_correct_image_passes(self) -> None:
        for target in cc.TARGETS:
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / "image"
                if target.kind == "pe":
                    assert target.machine is not None, target.triple
                    blob = make_pe(machine=target.machine)
                else:
                    blob = make_elf()
                path.write_bytes(blob)
                self.assertEqual(cc.verify(target, path), [], target.triple)


class GateTest(unittest.TestCase):
    def run_quiet(self, args: list[str]) -> tuple[int, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cc.main(args)
        return code, out.getvalue() + err.getvalue()

    def test_missing_compiler_is_a_message(self) -> None:
        saved = cc.find_zig
        cc.find_zig = lambda: None
        try:
            code, output = self.run_quiet(["--check"])
        finally:
            cc.find_zig = saved
        self.assertEqual(code, 1)
        self.assertIn("bootstrap.sh", output)

    def test_unknown_target_is_refused(self) -> None:
        code, output = self.run_quiet(["--target", "sparc-unknown-linux"])
        self.assertEqual(code, 2)
        self.assertIn("unknown target", output)

    def test_a_misspelled_target_is_not_blamed_on_the_toolchain(self) -> None:
        # Regression: without zig installed, the script used to return 1 ("install the toolchain")
        # for a target that does not exist. A fresh checkout, which is exactly where the gates run,
        # never had zig - so this failed on CI and nowhere else.
        saved = cc.find_zig
        cc.find_zig = lambda: None
        try:
            code, output = self.run_quiet(["--target", "sparc-unknown-linux"])
        finally:
            cc.find_zig = saved
        self.assertEqual(code, 2)
        self.assertIn("unknown target", output)
        self.assertNotIn("bootstrap.sh", output)

    def test_target_selection(self) -> None:
        zig = cc.find_zig()
        if zig is None:
            self.skipTest("zig not available")
        with tempfile.TemporaryDirectory() as tmp:
            code, output = self.run_quiet(
                ["--target", "x86_64-windows-gnu", "--output", tmp]
            )
            self.assertEqual(code, 0, output)
            self.assertIn("ok", output)
            # Two programs per target now: the core, and the plugin bridge. The bridge is the one
            # that matters here - a Windows build without a transport does not fail at runtime on
            # somebody's machine, it fails to link, because the POSIX transport is compiled out.
            built = sorted(Path(tmp).glob("*.exe"))
            self.assertEqual(
                [path.name for path in built],
                ["plugin-bridge-x86_64_windows_gnu.exe", "sculper-core-x86_64_windows_gnu.exe"],
            )
            for path in built:
                self.assertEqual(cc.pe_info(path.read_bytes())["machine"], 0x8664, path.name)


@unittest.skipUnless(
    os.environ.get("SCULPER_CROSS_TESTS") == "1", "set SCULPER_CROSS_TESTS=1 for the slow build"
)
class FullCrossBuildTest(unittest.TestCase):
    def test_every_target_builds(self) -> None:
        zig = cc.find_zig()
        if zig is None:
            self.skipTest("zig not available")
        with tempfile.TemporaryDirectory() as tmp:
            result = subprocess.run(
                [sys.executable, str(Path(cc.__file__)), "--check", "--output", tmp],
                capture_output=True, text=True, timeout=900,
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            names = {path.name for path in Path(tmp).iterdir()}
        self.assertIn("sculper-core-x86_64_windows_gnu.exe", names)
        self.assertIn("sculper-core-aarch64_windows_gnu.exe", names)
        # The plugin bridge links on both Windows architectures, which is the claim the Windows
        # transport file exists to make.
        self.assertIn("plugin-bridge-x86_64_windows_gnu.exe", names)
        self.assertIn("plugin-bridge-aarch64_windows_gnu.exe", names)


if __name__ == "__main__":
    unittest.main()
