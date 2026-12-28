# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The two build lists, compared.
#
# `sculper/tests/Makefile` and the source list in the root `CMakeLists.txt` are two truths about the
# same set of files, and the gap between them only shows up on the platform that reads the list you
# forgot. It happened twice: `app/gesture.cc` in the forty-fifth step and `app/view_nav.cc` in the
# forty-eighth - both times the Makefile was fine locally and the CMake build was red in CI, once on
# every platform at the same moment.
#
# "Be careful" is not a check. This is: every translation unit under `sculper/` (except the tests
# themselves) must appear in `CMakeLists.txt`, and every source under `sculper/app/` must appear in the
# test Makefile too, because the suite is built there. The test reads the two files as text on purpose -
# a real CMake interpreter would be a second build system to keep working, and the check would then be
# able to fail for reasons of its own.

from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
SHELL = ROOT / "sculper"
# The old build's sources (the upstream tree this project was forked from) live next to the new one;
# they are compiled by `tools/build` and by nothing else.
UPSTREAM_DIRS = {"blenlib", "blenkernel", "editors", "bpy", "makesdna", "makesrna", "blenloader"}


def _sources(*parts: str) -> list[Path]:
    return sorted(path for path in (SHELL.joinpath(*parts)).rglob("*.cc") if path.is_file())


class CmakeListTest(unittest.TestCase):
    def test_every_translation_unit_is_in_the_cmake_list(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        files = [path for path in _sources() if "tests" not in path.relative_to(SHELL).parts]
        # A parser that finds nothing would pass this test and check nothing.
        self.assertGreater(len(files), 50, "the source scan found almost nothing")
        missing = [
            path.relative_to(ROOT).as_posix()
            for path in files
            if path.relative_to(ROOT).as_posix() not in cmake
        ]
        self.assertEqual(
            missing,
            [],
            "these files are built by the Makefile but not by CMakeLists.txt: " + ", ".join(missing),
        )

    def test_the_probe_knows_the_files_it_should(self):
        listed = {path.relative_to(ROOT).as_posix() for path in _sources()}
        for known in (
            "sculper/app/application.cc",
            "sculper/app/modal.cc",
            "sculper/app/history.cc",
            "sculper/app/tools.cc",
            "sculper/app/view_nav.cc",
            "sculper/shell/input/keymap.cc",
            "sculper/render/scene.cc",
            "sculper/render/obj_write.cc",
        ):
            self.assertIn(known, listed)


class TestMakefileListTest(unittest.TestCase):
    def test_every_app_source_is_in_the_test_makefile(self):
        makefile = (ROOT / "sculper" / "tests" / "Makefile").read_text(encoding="utf-8")
        files = _sources("app")
        self.assertGreater(len(files), 5, "the source scan found almost nothing")
        # Two spellings, because the Makefile has two: `../app/x.cc` in the recipes that name the path
        # and `$(APP)/x.cc` in the ones that use the variable.
        missing = [
            path.relative_to(ROOT).as_posix()
            for path in files
            if f"../app/{path.name}" not in makefile and f"$(APP)/{path.name}" not in makefile
        ]
        self.assertEqual(
            missing,
            [],
            "these app sources are not built by the test Makefile at all: " + ", ".join(missing),
        )


if __name__ == "__main__":
    unittest.main()
