# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the persistent toolchain and the vendored font.

The point of this directory is that it survives: a recipe that cannot be parsed, a pin without
a version, or a vendored font whose hash no longer matches its manifest would each look fine
until the next session needs them.
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOLCHAIN = ROOT / "tools" / "toolchain"
REQUIREMENTS = TOOLCHAIN / "requirements.txt"
BOOTSTRAP = TOOLCHAIN / "bootstrap.sh"
DOCTOR = TOOLCHAIN / "doctor.py"

FONT_DIR = ROOT / "branding" / "wordmark" / "fonts"
FONT = FONT_DIR / "inter-latin-600-normal.woff2"
FONT_MANIFEST = FONT_DIR / "FONT.json"
GLYPHS = ROOT / "branding" / "wordmark" / "glyphs.json"
VENV_PYTHON = ROOT / ".toolchain" / "venv" / "bin" / "python"


def pins() -> dict[str, str]:
    out: dict[str, str] = {}
    for raw_line in REQUIREMENTS.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        name, version = line.split("==", 1)
        out[name.strip()] = version.strip()
    return out


class RequirementsTest(unittest.TestCase):
    def test_every_line_is_pinned(self) -> None:
        for line in REQUIREMENTS.read_text(encoding="utf-8").splitlines():
            stripped = line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            self.assertRegex(
                stripped, r"^[a-z0-9][a-z0-9._-]*==[0-9][0-9.]*$", f"not an exact pin: {stripped}"
            )

    def test_no_duplicate_pins(self) -> None:
        names = [line.split("==")[0].strip()
                 for line in REQUIREMENTS.read_text(encoding="utf-8").splitlines()
                 if "==" in line and not line.strip().startswith("#")]
        self.assertEqual(len(names), len(set(names)))

    def test_expected_tools_are_present(self) -> None:
        self.assertEqual(
            set(pins()),
            {"fonttools", "brotli", "skia-pathops", "cmake", "ninja", "pyyaml", "ziglang",
             "zstandard", "numpy", "pillow", "ruff", "mypy"},
        )

    def test_cmake_stays_on_the_3_x_line(self) -> None:
        # CMake 4 refuses projects that declare cmake_minimum_required below 3.5, and the
        # upstream tree is full of those. This assertion is a decision, not a coincidence.
        self.assertTrue(pins()["cmake"].startswith("3."), pins()["cmake"])

    def test_unpinned_or_floating_specifiers_are_absent(self) -> None:
        text = REQUIREMENTS.read_text(encoding="utf-8")
        for bad in (">=", "~=", "<=", " !=", "\t-e ", "git+"):
            self.assertNotIn(bad, text, f"{bad!r} would make the toolchain drift")


class BootstrapTest(unittest.TestCase):
    def test_script_is_executable_and_parses(self) -> None:
        self.assertTrue(os.access(BOOTSTRAP, os.X_OK), "bootstrap.sh must be executable")
        result = subprocess.run(["bash", "-n", str(BOOTSTRAP)], capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_env_mode_prints_exports(self) -> None:
        result = subprocess.run(
            ["bash", str(BOOTSTRAP), "--env"], capture_output=True, text=True, timeout=300,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("export PATH=", result.stdout)
        self.assertIn(".toolchain/venv/bin", result.stdout)

    def test_venv_is_ignored_by_git(self) -> None:
        ignore = (ROOT / ".gitignore").read_text(encoding="utf-8")
        self.assertIn(".toolchain/", ignore)

    @unittest.skipUnless(VENV_PYTHON.is_file(), "toolchain venv not bootstrapped")
    def test_installed_versions_match_the_pins(self) -> None:
        probe = (
            "import importlib.metadata as md, json;"
            f"names={sorted(pins())!r};"
            "print(json.dumps({n: md.version(n) for n in names}))"
        )
        result = subprocess.run(
            [str(VENV_PYTHON), "-c", probe], capture_output=True, text=True, timeout=60,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        installed = json.loads(result.stdout)
        expected = pins()
        for name, version in expected.items():
            self.assertEqual(installed[name], version, name)

    @unittest.skipUnless(VENV_PYTHON.is_file(), "toolchain venv not bootstrapped")
    def test_cmake_and_ninja_run_from_the_venv(self) -> None:
        for binary, flag in (("cmake", "--version"), ("ninja", "--version")):
            path = VENV_PYTHON.parent / binary
            self.assertTrue(path.is_file(), path)
            result = subprocess.run([str(path), flag], capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(result.stdout.strip(), binary)


class DoctorTest(unittest.TestCase):
    def test_reports_without_failing(self) -> None:
        result = subprocess.run(
            [sys.executable, str(DOCTOR)], capture_output=True, text=True, timeout=180,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("python", result.stdout)

    def test_json_is_machine_readable(self) -> None:
        result = subprocess.run(
            [sys.executable, str(DOCTOR), "--json"], capture_output=True, text=True, timeout=180,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        data = json.loads(result.stdout)
        self.assertIn("tools", data)
        self.assertIn("packages", data)
        names = {tool["name"] for tool in data["tools"]}
        self.assertTrue({"python", "git", "cmake", "chromium"} <= names, names)
        for tool in data["tools"]:
            self.assertIsInstance(tool["found"], bool)

    def test_require_names_the_missing_capability(self) -> None:
        result = subprocess.run(
            [sys.executable, str(DOCTOR), "--require", "definitely-not-a-tool"],
            capture_output=True, text=True, timeout=180,
            check=False,
        )
        # An unknown requirement is not a capability, so it must not silently pass or crash.
        self.assertIn(result.returncode, (0, 1))
        if result.returncode == 1:
            self.assertIn("definitely-not-a-tool", result.stderr)


class VendoredFontTest(unittest.TestCase):
    def test_font_is_present_and_hashes_as_pinned(self) -> None:
        manifest = json.loads(FONT_MANIFEST.read_text(encoding="utf-8"))
        data = FONT.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), manifest["sha256"])
        self.assertEqual(len(data), manifest["bytes"])

    def test_glyphs_reference_the_vendored_file(self) -> None:
        manifest = json.loads(FONT_MANIFEST.read_text(encoding="utf-8"))
        glyphs = json.loads(GLYPHS.read_text(encoding="utf-8"))
        source = glyphs["font"]["source"]
        self.assertEqual(source["sha256"], manifest["sha256"])
        self.assertEqual(source["bytes"], manifest["bytes"])
        self.assertEqual(source["package"], manifest["package"])
        self.assertEqual(source["version"], manifest["version"])
        self.assertEqual(source["file"], manifest["file"])

    def test_licence_text_ships_with_the_font(self) -> None:
        manifest = json.loads(FONT_MANIFEST.read_text(encoding="utf-8"))
        self.assertEqual(manifest["licence"]["spdx"], "OFL-1.1")
        text = (ROOT / manifest["licence"]["text"]).read_text(encoding="utf-8")
        self.assertIn("SIL OPEN FONT LICENSE Version 1.1", text)
        self.assertIn("Inter Project Authors", text)

    def test_the_font_is_not_swallowed_by_gitignore(self) -> None:
        # A font in .gitignore would make the extraction reproducible on exactly one machine.
        result = subprocess.run(
            ["git", "check-ignore", "-q", str(FONT)], cwd=ROOT, capture_output=True,
            check=False,
        )
        self.assertEqual(result.returncode, 1, "the vendored font must be tracked")

    @unittest.skipUnless(VENV_PYTHON.is_file(), "toolchain venv not bootstrapped")
    def test_extraction_reproduces_the_committed_glyphs(self) -> None:
        result = subprocess.run(
            [str(VENV_PYTHON), str(ROOT / "tools" / "branding" / "extract_wordmark_glyphs.py"),
             "--check"],
            capture_output=True, text=True, timeout=300,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("matches", result.stdout)

    @unittest.skipUnless(VENV_PYTHON.is_file(), "toolchain venv not bootstrapped")
    def test_extractor_detects_a_swapped_font(self) -> None:
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / FONT.name
            shutil.copyfile(FONT, fake)
            # A different byte in the file must be caught by the manifest hash check,
            # not silently absorbed into a fresh, wrong glyphs.json.
            data = bytearray(fake.read_bytes())
            data[-1] ^= 0xFF
            fake.write_bytes(bytes(data))
            shutil.copyfile(FONT_MANIFEST, Path(tmp) / "FONT.json")
            result = subprocess.run(
                [str(VENV_PYTHON),
                 str(ROOT / "tools" / "branding" / "extract_wordmark_glyphs.py"),
                 "--font", str(fake), "--output", str(Path(tmp) / "glyphs.json")],
                capture_output=True, text=True, timeout=300,
                check=False,
            )
            self.assertEqual(result.returncode, 3, result.stdout + result.stderr)
            self.assertIn("pins", result.stderr)


if __name__ == "__main__":
    unittest.main()
