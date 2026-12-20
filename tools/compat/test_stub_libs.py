# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the headless bpy preparation.

The network half is not tested here (a test that downloads 400 MB is not a unit test); what is
tested is everything that decides whether the prepared environment is trustworthy: the pin, the
symbol extraction, and the stub objects themselves.
"""

from __future__ import annotations

import contextlib
import io
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "compat" / "headless"))

import stub_libs  # noqa: E402


class PinTest(unittest.TestCase):
    def test_wheel_name_carries_the_version_and_the_abi(self) -> None:
        self.assertIn(stub_libs.BPY_VERSION, stub_libs.BPY_WHEEL)
        self.assertIn("cp313", stub_libs.BPY_WHEEL, "the wheel must match the interpreter we build")
        self.assertTrue(stub_libs.BPY_URL.endswith(stub_libs.BPY_WHEEL))

    def test_hash_is_a_full_sha256(self) -> None:
        self.assertEqual(len(stub_libs.BPY_SHA256), 64)
        int(stub_libs.BPY_SHA256, 16)  # raises if it is not hex

    def test_reference_version_matches_the_pinned_upstream(self) -> None:
        # The reference is only a reference if it comes from the version the project pins.
        lock = (ROOT / "tools" / "build" / "upstream.lock.json").read_text(encoding="utf-8")
        major_minor = ".".join(stub_libs.BPY_VERSION.split(".")[:2])
        self.assertIn(f"v{major_minor}", lock)


class SymbolTest(unittest.TestCase):
    def test_python_symbols_are_never_stubbed(self) -> None:
        # Faking PyObject_New would turn an ABI mismatch into a segfault somewhere else.
        self.assertTrue(stub_libs.PYTHON_SYMBOL.match("PyObject_New"))
        self.assertTrue(stub_libs.PYTHON_SYMBOL.match("_Py_NoneStruct"))
        self.assertFalse(stub_libs.PYTHON_SYMBOL.match("glXCreateWindow"))

    @unittest.skipUnless(shutil.which("gcc") or shutil.which("cc"), "no C compiler")
    def test_stubs_export_the_requested_symbols(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            destination = Path(tmp)
            count = stub_libs.write_stubs(
                {"glXCreateWindow", "xkb_context_new"}, destination, ("libGL.so.1",)
            )
            self.assertEqual(count, 1)
            library = destination / "libGL.so.1"
            self.assertTrue(library.is_file())
            nm = shutil.which("nm")
            if nm:
                exported = subprocess.run(
                    [nm, "-D", "--defined-only", str(library)],
                    capture_output=True, text=True, check=True,
                ).stdout
                self.assertIn("glXCreateWindow", exported)
                self.assertIn("xkb_context_new", exported)

    def test_environment_points_at_stubs_before_vendor_libs(self) -> None:
        target = Path("/tmp/example")
        env = stub_libs.environment(target)
        first, second = env["LD_LIBRARY_PATH"].split(":")
        self.assertTrue(first.endswith("stubs"), "stubs must win over a system library")
        self.assertIn("bpy/lib", second)
        self.assertEqual(env["PYTHONPATH"], str(target))

    def test_loadable_objects_starts_with_the_module(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp)
            (target / "bpy").mkdir()
            (target / "bpy" / "__init__.so").write_bytes(b"")
            objects = stub_libs.loadable_objects(target)
            self.assertEqual(objects[0], target / "bpy" / "__init__.so")


class CommandLineTest(unittest.TestCase):
    def run_main(self, args: list[str]) -> tuple[int, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = stub_libs.main(args)
        return code, out.getvalue() + err.getvalue()

    def test_check_reports_a_missing_preparation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, output = self.run_main(["--check", "--target", tmp])
            self.assertEqual(code, 1)
            self.assertIn("not prepared", output)

    def test_print_env_is_shell_sourceable(self) -> None:
        code, output = self.run_main(["--print-env"])
        self.assertEqual(code, 0)
        self.assertIn("export LD_LIBRARY_PATH=", output)
        self.assertIn("export PYTHONPATH=", output)


if __name__ == "__main__":
    unittest.main()
