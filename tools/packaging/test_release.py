# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the release preflight and for the workflow that calls it."""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from typing import Any, ClassVar

sys.path.insert(0, str(Path(__file__).resolve().parent))

try:
    import yaml
except ImportError:  # pragma: no cover - the offline job runs without PyYAML
    yaml = None

import release  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = ROOT / ".github/workflows/release.yml"


def tree(*files: str) -> Path:
    root = Path(tempfile.mkdtemp(prefix="release-"))
    for name in files:
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(b"x" * 32)
    return root


class ArtifactTest(unittest.TestCase):
    def test_a_missing_artifact_is_reported_as_missing(self) -> None:
        state = release.artifacts(tree())
        self.assertEqual(len(state), len(release.ARTIFACTS))
        self.assertTrue(all(not artifact.exists for artifact in state))

    def test_a_present_artifact_reports_its_size(self) -> None:
        state = release.artifacts(tree("build/Sculper.msix"))
        present = [artifact for artifact in state if artifact.exists]
        self.assertEqual(len(present), 1)
        self.assertEqual(present[0].size, 32)

    def test_paths_are_reported_relative_to_the_root(self) -> None:
        for artifact in release.artifacts(tree()):
            self.assertFalse(artifact.path.startswith("/"), artifact.path)

    def test_the_package_is_signed_after_the_binaries(self) -> None:
        # Document 12: signing the MSIX does not sign what is inside it.
        self.assertEqual(release.ARTIFACTS.index("build/Sculper.msix"), len(release.ARTIFACTS) - 1)


class CertificateTest(unittest.TestCase):
    def test_missing_secret_is_reported(self) -> None:
        self.assertFalse(release.certificate({}))

    def test_an_empty_or_blank_secret_does_not_count(self) -> None:
        self.assertFalse(release.certificate({release.CERTIFICATE_ENV: "   "}))

    def test_a_present_secret_counts(self) -> None:
        self.assertTrue(release.certificate({release.CERTIFICATE_ENV: "MIIKYgIBAzCC"}))


class PlanTest(unittest.TestCase):
    def test_the_plan_starts_with_the_build(self) -> None:
        self.assertIn("build", release.plan(tree())[0])

    def test_the_plan_ends_inside_a_verify_step(self) -> None:
        self.assertIn("signtool verify", " ".join(release.plan(tree())))

    def test_a_missing_artifact_blocks_the_plan(self) -> None:
        self.assertIn("blocked", release.plan(tree(), {})[-1])

    def test_artifacts_without_a_certificate_are_still_blocked(self) -> None:
        root = tree(*release.ARTIFACTS)
        self.assertIn("blocked", release.plan(root, {})[-1])
        self.assertIn(release.CERTIFICATE_ENV, release.plan(root, {})[-1])

    def test_everything_present_is_ready(self) -> None:
        root = tree(*release.ARTIFACTS)
        self.assertIn("ready", release.plan(root, {release.CERTIFICATE_ENV: "x"})[-1])


class ExitCodeTest(unittest.TestCase):
    def _run(self, arguments: list[str]) -> tuple[int, str]:
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            code = release.main(arguments)
        return code, buffer.getvalue()

    def test_missing_artifacts_exit_one(self) -> None:
        code, output = self._run(["--check", "--root", str(tree())])
        self.assertEqual(code, release.MISSING_ARTIFACTS)
        self.assertIn("nothing to sign yet", output)

    def test_missing_certificate_exits_two(self) -> None:
        root = tree(*release.ARTIFACTS)
        code, output = self._run(["--check", "--root", str(root)])
        self.assertEqual(code, release.NO_CERTIFICATE)
        self.assertIn("no certificate", output)

    def test_the_two_failures_are_distinguishable(self) -> None:
        # CI has to tell "not built yet" from "cannot sign yet"; one exit code cannot say both.
        self.assertNotEqual(release.MISSING_ARTIFACTS, release.NO_CERTIFICATE)


@unittest.skipUnless(yaml is not None, "PyYAML not installed - the job that installs the "
                                        "toolchain runs this lint")
class WorkflowTest(unittest.TestCase):
    """The workflow is configuration, so it gets linted instead of trusted."""

    workflow: ClassVar[dict]
    # A YAML `on:` block is a mapping or a list depending on how many events it names.
    triggers: ClassVar[Any]
    jobs: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
        # PyYAML reads `on:` as the boolean True; normalise so the tests can look it up.
        cls.triggers = cls.workflow.get(True, cls.workflow.get("on"))
        cls.jobs = cls.workflow["jobs"]

    def test_it_only_runs_on_tags_or_on_demand(self) -> None:
        if isinstance(self.triggers, str):
            self.assertEqual(self.triggers, "workflow_dispatch")
            return
        self.assertIn("workflow_dispatch", self.triggers)
        push = self.triggers.get("push", {})
        self.assertEqual(push.get("tags"), ["v*"])
        self.assertNotIn("branches", push)

    def test_the_preflight_runs_before_anything_is_signed(self) -> None:
        self.assertIn("preflight", self.jobs)
        steps = self.jobs["preflight"]["steps"]
        commands = " ".join(str(step.get("run", "")) for step in steps)
        self.assertIn("tools/packaging/release.py --check", commands)

    def test_signing_needs_the_preflight_job(self) -> None:
        sign = self.jobs.get("sign")
        self.assertIsNotNone(sign, "there is no sign job")
        assert sign is not None
        needs = sign["needs"]
        needs = [needs] if isinstance(needs, str) else needs
        self.assertIn("preflight", needs)

    def test_the_signature_is_verified(self) -> None:
        commands = " ".join(
            str(step.get("run", "")) for step in self.jobs["sign"]["steps"]
        )
        self.assertIn("signtool verify", commands)
        self.assertIn("/pa", commands)

    def test_no_certificate_is_written_into_the_repository(self) -> None:
        text = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("secrets.", text)
        for suspicious in (".pfx", ".p12"):
            for line in text.splitlines():
                if suspicious in line and "run:" not in line and "name:" not in line:
                    self.assertNotIn("base64", line.lower(), line)

    def test_the_signed_package_is_uploaded(self) -> None:
        uses = " ".join(
            str(step.get("uses", "")) for step in self.jobs["sign"]["steps"]
        )
        self.assertIn("upload-artifact", uses)

    def test_every_referenced_script_exists(self) -> None:
        # Applies to every workflow, not just this one: a renamed tool that nobody updated in the
        # YAML is a gate that silently stopped gating. `tests/` counts too - the add-on corpus is
        # a script under `tests/`, and "only tools/ is checked" would make that a loophole.
        for workflow in sorted((ROOT / ".github/workflows").glob("*.yml")):
            document = yaml.safe_load(workflow.read_text(encoding="utf-8")) or {}
            for name, job in (document.get("jobs") or {}).items():
                for step in job.get("steps") or []:
                    command = str(step.get("run", ""))
                    for token in command.split():
                        cleaned = token.strip("\"'")
                        if cleaned.startswith(("tools/", "tests/")) and cleaned.endswith(".py"):
                            self.assertTrue(
                                (ROOT / cleaned).is_file(), f"{workflow.name}: {name}: {cleaned}"
                            )


if __name__ == "__main__":
    unittest.main()
