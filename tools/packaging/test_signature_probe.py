# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The probe that runs on Windows, tested with a tool that answers like the real one.

`signtool` is not on a Linux machine, so the probe is exercised with a stand-in on `PATH` that refuses
names containing "tampered" or "unsigned". That is not a test of Windows, and it does not pretend to
be: what it proves is the probe's own logic - that it builds a manifest matching the file it is about
to check, that it expects the three outcomes the updater promises, and that it is not green by
accident. The real tool is exercised by the `installer` job on `windows-latest`.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

PROBE = Path(__file__).resolve().parent / "signature_probe.py"


def run_probe(installer: Path, workdir: Path, tool: str) -> subprocess.CompletedProcess[str]:
    with tempfile.TemporaryDirectory() as bin_dir:
        fake = Path(bin_dir) / "signtool"
        fake.write_text(tool, encoding="utf-8")
        fake.chmod(0o755)
        environment = dict(os.environ)
        environment["PATH"] = f"{bin_dir}{os.pathsep}{environment.get('PATH', '')}"
        return subprocess.run(  # noqa: S603 - running our own script with this interpreter
            [
                sys.executable,
                str(PROBE),
                "--installer",
                str(installer),
                "--workdir",
                str(workdir),
            ],
            capture_output=True,
            text=True,
            check=False,
            env=environment,
        )


#: Refuses the two files that must be refused and accepts everything else.
HONEST_TOOL = """#!/bin/sh
case "$*" in
  *tampered*|*unsigned*) echo "SignTool Error: not signed with a trusted certificate"; exit 1 ;;
esac
echo "Successfully verified"
exit 0
"""

#: Accepts everything: the probe has to notice that two cases should have been refused.
CREDULOUS_TOOL = """#!/bin/sh
echo "Successfully verified"
exit 0
"""


class ProbeTest(unittest.TestCase):
    def make_installer(self, directory: Path) -> Path:
        installer = directory / "Sculper-0.9.0-setup.exe"
        installer.write_bytes(b"MZ" + bytes(range(256)) * 8)
        return installer

    def test_the_probe_agrees_with_a_tool_that_answers_correctly(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            installer = self.make_installer(Path(tmp))
            completed = run_probe(installer, Path(tmp) / "probe", HONEST_TOOL)
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertIn("3/3 cases", completed.stdout)
            self.assertIn("ok   the signed installer passes the Authenticode check", completed.stdout)
            self.assertIn("ok   a package with bytes appended after signing is refused", completed.stdout)
            self.assertIn("ok   a file nobody signed is refused", completed.stdout)

    def test_a_tool_that_accepts_everything_is_not_green(self) -> None:
        # Without this, the probe would pass on any machine where signtool exits 0 unconditionally -
        # including one where /pa was dropped from the command.
        with tempfile.TemporaryDirectory() as tmp:
            installer = self.make_installer(Path(tmp))
            completed = run_probe(installer, Path(tmp) / "probe", CREDULOUS_TOOL)
            self.assertEqual(completed.returncode, 1, completed.stdout + completed.stderr)
            self.assertIn("FAIL a package with bytes appended after signing is refused", completed.stdout)
            self.assertIn("FAIL a file nobody signed is refused", completed.stdout)

    def test_the_tampered_file_is_the_installer_plus_bytes_and_the_manifest_agrees(self) -> None:
        # The manifest is rebuilt per case: if it were copied from the signed one, the tampered case
        # would fail its digest check and the probe would claim a signature refusal it never saw.
        with tempfile.TemporaryDirectory() as tmp:
            installer = self.make_installer(Path(tmp))
            workdir = Path(tmp) / "probe"
            run_probe(installer, workdir, HONEST_TOOL)
            tampered = workdir / "Sculper-0.9.0-setup-tampered.exe"
            self.assertTrue(tampered.read_bytes().startswith(installer.read_bytes()))
            self.assertGreater(tampered.stat().st_size, installer.stat().st_size)

    def test_a_relative_workdir_works(self) -> None:
        # The manifest is a `file://` URL, which a relative path cannot be - the CI step names the
        # directory relatively and that was the crash.
        with tempfile.TemporaryDirectory() as tmp:
            installer = self.make_installer(Path(tmp))
            completed = subprocess.run(  # noqa: S603 - our own script
                [
                    sys.executable,
                    str(PROBE),
                    "--installer",
                    str(installer),
                    "--workdir",
                    "relative-probe-dir",
                ],
                capture_output=True,
                text=True,
                check=False,
                cwd=tmp,
                env=dict(os.environ, PATH=f"{Path(tmp)}/bin{os.pathsep}{os.environ.get('PATH', '')}"),
            )
            # No `signtool` stand-in on PATH in this directory: the cases still have to be *reported*,
            # as `signature-missing`, rather than the script dying on the way there.
            self.assertIn("cases behaved as the updater promises", completed.stdout)
            self.assertTrue((Path(tmp) / "relative-probe-dir").is_dir())

    def test_a_missing_installer_is_a_usage_error_not_a_pass(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            completed = subprocess.run(  # noqa: S603 - our own script
                [
                    sys.executable,
                    str(PROBE),
                    "--installer",
                    str(Path(tmp) / "not-there.exe"),
                    "--workdir",
                    str(Path(tmp) / "probe"),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(completed.returncode, 2)
            self.assertIn("nothing to verify", completed.stderr)


if __name__ == "__main__":
    unittest.main()
