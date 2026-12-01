# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the core CMake build.

The CMake file is the entry point every platform uses, so the cheap failures (a forgotten test,
a dropped include directory, a lowered C++ standard) have to be caught on Linux before a CI
runner spends ten minutes discovering them on Windows.
"""

from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

ROOT = Path(__file__).resolve().parents[2]
CMAKE = ROOT / "CMakeLists.txt"
TESTS_DIR = ROOT / "sculper" / "tests"
VENDORED_CMAKE = ROOT / ".toolchain" / "venv" / "bin" / "cmake"


def cmake_binary() -> str | None:
    if VENDORED_CMAKE.is_file():
        return str(VENDORED_CMAKE)
    return shutil.which("cmake")


class CmakeFileTest(unittest.TestCase):
    text: ClassVar[str]

    @classmethod
    def setUpClass(cls) -> None:
        cls.text = CMAKE.read_text(encoding="utf-8")

    def test_requires_cxx20(self) -> None:
        self.assertIn("CMAKE_CXX_STANDARD 20", self.text)
        self.assertIn("CMAKE_CXX_STANDARD_REQUIRED ON", self.text)
        self.assertIn("CMAKE_CXX_EXTENSIONS OFF", self.text)

    def test_every_test_source_is_registered(self) -> None:
        sources = sorted(path.stem for path in TESTS_DIR.glob("test_*.cc"))
        self.assertTrue(sources, "no test sources found")
        # Two ways to register a test: the helper function or an explicit executable.
        registered = set(re.findall(r"sculper/tests/(test_\w+)\.cc", self.text))
        registered |= set(re.findall(r"sculper_test\((\w+)\)", self.text))
        self.assertEqual(set(sources), registered, "a test exists that CMake never builds")

    def test_the_offline_makefile_builds_the_same_tests(self) -> None:
        # Two build paths, one set of tests. A suite that only CMake builds is invisible to the
        # documented offline path (`make -C sculper/tests test`), and a suite that only make
        # builds never runs on Windows or macOS - both are silent holes, so both are checked.
        makefile = (TESTS_DIR / "Makefile").read_text(encoding="utf-8")
        built = set(re.findall(r"\$\(BUILD\)/(test_\w+):", makefile))
        run = set(re.findall(r"^	\./\$\(BUILD\)/(test_\w+)$", makefile, re.MULTILINE))
        # The offsets test is registered by hand (it includes a vendored header), so both forms
        # count - the question is whether the suite exists in the CTest run, not how.
        registered = set(re.findall(r"sculper_test\((\w+)\)", self.text))
        registered |= set(re.findall(r"add_executable\((test_\w+) ", self.text))
        sources = {path.stem for path in TESTS_DIR.glob("test_*.cc")}
        self.assertEqual(built, sources, "a test source has no make rule")
        self.assertEqual(run, sources, "a test is built but never run by `make test`")
        self.assertEqual(registered, sources, "a test is not registered with CTest")

    def test_offsets_test_sees_the_vendored_dna(self) -> None:
        self.assertIn("sdna/upstream", self.text)

    def test_tests_run_from_their_source_directory(self) -> None:
        # The tests open repository-relative files (the theme payload); running them from the
        # build tree would make them pass or fail based on who started ctest.
        self.assertEqual(self.text.count("WORKING_DIRECTORY"), 2)

    def test_warnings_are_errors_but_not_for_upstream_headers(self) -> None:
        self.assertIn("SCULPER_WARNINGS_AS_ERRORS", self.text)
        self.assertIn("-Wno-error", self.text)

    def test_msvc_is_handled(self) -> None:
        self.assertIn("MSVC", self.text)
        self.assertIn("/W4", self.text)


@unittest.skipUnless(cmake_binary(), "cmake not available")
class ConfigureTest(unittest.TestCase):
    def test_configures_and_builds_the_core(self) -> None:
        binary = cmake_binary()
        if binary is None:
            self.skipTest("cmake not available")
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / "build"
            configure = subprocess.run(
                [binary, "-S", str(ROOT), "-B", str(build), "-DSCULPER_WARNINGS_AS_ERRORS=ON"],
                capture_output=True, text=True, timeout=300,
                check=False,
            )
            self.assertEqual(configure.returncode, 0, configure.stderr[-2000:])

            build_step = subprocess.run(
                [binary, "--build", str(build)],
                capture_output=True, text=True, timeout=900,
                check=False,
            )
            self.assertEqual(build_step.returncode, 0, build_step.stderr[-2000:])

            ctest = shutil.which("ctest") or str(Path(binary).with_name("ctest"))
            if not Path(ctest).exists():
                self.skipTest("ctest not available")
            run = subprocess.run(
                [ctest, "--test-dir", str(build), "--output-on-failure"],
                capture_output=True, text=True, timeout=300,
                check=False,
            )
            self.assertEqual(run.returncode, 0, run.stdout[-2000:] + run.stderr[-2000:])
            self.assertIn("tests passed", run.stdout)


if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    unittest.main()
