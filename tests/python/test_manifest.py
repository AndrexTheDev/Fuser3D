#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the upstream manifest and for the verdict logic.

The manifest is the only thing standing between "we run Blender's tests" and "we run the
three of Blender's tests that happen to work". So it is tested like data with a contract:
every pin is a real git blob, every red expectation has a reason, and a measured difference
is reported rather than smoothed over.
"""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import run as test_run  # noqa: E402
import upstream  # noqa: E402

MANIFEST = HERE / "manifest.json"


def entry(**overrides):
    base = {"path": "bl_x.py", "kind": "test", "blob": "a" * 40, "bytes": 100,
            "expect": "passes", "covers": "something real"}
    base.update(overrides)
    return upstream.Entry(**base)


class CommittedManifestTest(unittest.TestCase):
    def setUp(self):
        self.manifest = upstream.load(MANIFEST)

    def test_it_is_usable_evidence(self):
        self.assertEqual(upstream.validate(self.manifest), [])

    def test_it_pins_a_release_not_a_branch(self):
        self.assertEqual(self.manifest.upstream["tag"], "v5.2.5")
        self.assertRegex(self.manifest.upstream["commit"], r"^[0-9a-f]{40}$")

    def test_helpers_are_not_counted_as_tests(self):
        # bl_test.py and friends are imported by the tests; running them as tests would
        # produce a green line that ran nothing.
        self.assertNotIn("bl_test.py", [item.path for item in self.manifest.tests])
        self.assertIn("bl_test.py", [item.path for item in self.manifest.helpers])

    def test_every_red_line_explains_itself_and_every_gap_is_declared(self):
        for item in self.manifest.tests:
            if item.expect in ("reports", "fails", "needs-harness"):
                with self.subTest(path=item.path):
                    self.assertGreater(len(item.reason), 40)

    def test_the_manifest_is_not_all_green(self):
        classes = {item.expect for item in self.manifest.tests}
        self.assertIn("passes", classes)
        self.assertIn("needs-harness", classes)

    def test_blobs_are_verified_against_the_cache_when_it_exists(self):
        for item in self.manifest.entries:
            path = upstream.local_path(self.manifest, item)
            if not path.exists():
                continue
            with self.subTest(path=item.path):
                self.assertEqual(upstream.git_blob_sha(path.read_bytes()), item.blob)


class BlobHashTest(unittest.TestCase):
    def test_the_hash_is_the_git_blob_identity(self):
        # `git hash-object` is the reference; if this fails, the pin means nothing.
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "f.txt"
            path.write_bytes(b"hello\n")
            expected = subprocess.run(["git", "hash-object", str(path)],
                                      capture_output=True, text=True, check=False).stdout.strip()
        self.assertEqual(upstream.git_blob_sha(b"hello\n"), expected)

    def test_content_decides_the_hash_not_the_name(self):
        self.assertEqual(upstream.git_blob_sha(b"x"), upstream.git_blob_sha(b"x"))
        self.assertNotEqual(upstream.git_blob_sha(b"x"), upstream.git_blob_sha(b"x "))

    def test_a_line_ending_change_is_a_different_blob(self):
        # Which is exactly what a proxy that "helpfully" normalises text would cause.
        self.assertNotEqual(upstream.git_blob_sha(b"a\r\nb"), upstream.git_blob_sha(b"a\nb"))


class ValidationTest(unittest.TestCase):
    def manifest(self, *entries):
        return upstream.Manifest({"repo": "blender/blender", "tag": "v5.2.5",
                                  "commit": "a" * 40}, list(entries))

    def test_a_branch_name_is_not_a_pin(self):
        problems = upstream.validate(self.manifest(entry(blob="v5.2.5")), minimum_tests=0)
        self.assertTrue(any("git object hash" in problem for problem in problems))

    def test_a_red_expectation_without_a_reason_is_a_skip(self):
        problems = upstream.validate(self.manifest(entry(expect="fails", reason="")),
                                     minimum_tests=0)
        self.assertTrue(any("needs a reason" in problem for problem in problems))

    def test_reports_needs_the_marker_it_claims(self):
        problems = upstream.validate(self.manifest(entry(expect="reports", reason="x" * 30,
                                                         observed="")), minimum_tests=0)
        self.assertTrue(any("marker it reports" in problem for problem in problems))

    def test_a_test_without_a_subject_is_refused(self):
        problems = upstream.validate(self.manifest(entry(covers="")), minimum_tests=0)
        self.assertTrue(any("covers" in problem or "says nothing" in problem
                            for problem in problems))

    def test_an_unknown_kind_is_refused(self):
        problems = upstream.validate(self.manifest(entry(kind="benchmark")), minimum_tests=0)
        self.assertTrue(any("kind" in problem for problem in problems))

    def test_a_duplicate_path_is_refused(self):
        problems = upstream.validate(self.manifest(entry(), entry()), minimum_tests=0)
        self.assertTrue(any("listed twice" in problem for problem in problems))

    def test_a_manifest_with_one_class_only_is_refused(self):
        problems = upstream.validate(self.manifest(entry()), minimum_tests=1)
        self.assertTrue(any("not looking" in problem for problem in problems))

    def test_too_few_tests_is_refused(self):
        problems = upstream.validate(self.manifest(entry()), minimum_tests=12)
        self.assertTrue(any("at least 12" in problem for problem in problems))


class VerdictTest(unittest.TestCase):
    def test_a_match_is_a_verdict(self):
        ok, _ = test_run.verdict(entry(), {"measured": "passes"})
        self.assertTrue(ok)

    def test_a_declared_failure_that_starts_passing_is_reported(self):
        # Upstream fixing itself (or a fork fixing it) is news, not a silent green.
        ok, detail = test_run.verdict(entry(expect="fails", reason="x" * 30),
                                      {"measured": "passes"})
        self.assertFalse(ok)
        self.assertIn("declared fails", detail)

    def test_a_declared_pass_that_fails_names_the_reason(self):
        ok, detail = test_run.verdict(entry(), {"measured": "fails",
                                                "detail": "AttributeError: boom"})
        self.assertFalse(ok)
        self.assertIn("boom", detail)

    def test_an_environment_gap_is_a_skip_not_a_failure(self):
        ok, detail = test_run.verdict(entry(expect="passes"),
                                      {"measured": "environment", "detail": "no _ctypes"})
        self.assertTrue(ok)
        self.assertIn("skipped", detail)

    def test_a_changed_marker_count_is_a_changed_baseline(self):
        ok, detail = test_run.verdict(entry(expect="reports", reason="x" * 30,
                                            observed="Error (total): 285"),
                                      {"measured": "reports", "detail": "Error (total): 286"})
        self.assertFalse(ok)
        self.assertIn("286", detail)

    def test_needs_harness_entries_are_never_run(self):
        ok, detail = test_run.verdict(entry(expect="needs-harness", reason="x" * 30),
                                      {"measured": "needs-harness"})
        self.assertTrue(ok)
        self.assertIn("CMake", detail)


class ClassificationTest(unittest.TestCase):
    def test_our_own_interpreter_gaps_are_named(self):
        self.assertIn("_ctypes", test_run.environment_gap("ModuleNotFoundError: No module "
                                                          "named '_ctypes'"))

    def test_a_missing_upstream_module_is_not_an_environment_gap(self):
        self.assertEqual(test_run.environment_gap("No module named 'bl_blendfile_utils'"), "")

    def test_the_total_marker_is_parsed(self):
        self.assertEqual(test_run.TOTAL_RE.search("... Error (total): 42\n").group(1), "42")


if __name__ == "__main__":
    unittest.main()
