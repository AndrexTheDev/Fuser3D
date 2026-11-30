#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the corpus file itself and for the classification vocabulary.

None of these need Blender and none of them touch the network: a gate whose own tests
download 300 MB would be run by nobody.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus as corpus_mod  # noqa: E402
import harness  # noqa: E402

HERE = Path(__file__).resolve().parent
CORPUS = HERE / "corpus.json"


def entry(**overrides):
    base = {
        "slug": "example", "name": "Example", "kind": "bundled", "package": "example",
        "license": "GPL-3.0-or-later", "exercises": ["operators"], "expect": "registers",
        "path": "addons_core/example",
    }
    base.update(overrides)
    return corpus_mod.Addon(**base)


def third_party(**overrides):
    base = dict(kind="third-party", path="", package_path="pkg", root_layout=False,
                repo="owner/repo", commit="a" * 40, sha256="b" * 64)
    base.update(overrides)
    return entry(**base)


class TheCommittedCorpusTest(unittest.TestCase):
    def setUp(self):
        self.corpus = corpus_mod.load(CORPUS)

    def test_it_is_usable_evidence(self):
        self.assertEqual(corpus_mod.validate(self.corpus), [])

    def test_it_has_forty_addons(self):
        self.assertGreaterEqual(len(self.corpus.addons), corpus_mod.MIN_ENTRIES)

    def test_both_kinds_are_present(self):
        # Bundled add-ons prove the wheel still loads what ships with it; third-party ones
        # prove that the API the ecosystem uses is intact. One without the other is a
        # corpus that can be green while the interesting half is broken.
        self.assertGreaterEqual(len(self.corpus.bundled), 13)
        self.assertGreaterEqual(len(self.corpus.third_party), 27)

    def test_every_third_party_entry_is_pinned_twice(self):
        for addon in self.corpus.third_party:
            with self.subTest(slug=addon.slug):
                self.assertRegex(addon.commit, r"^[0-9a-f]{40}$")
                self.assertRegex(addon.sha256, r"^[0-9a-f]{64}$")
                self.assertTrue(addon.repo.count("/") == 1)

    def test_proved_red_entries_explain_themselves(self):
        for addon in self.corpus.addons:
            if addon.expect != "registers":
                with self.subTest(slug=addon.slug):
                    self.assertGreater(len(addon.reason), 20,
                                       "a red expectation needs a reason someone can check")

    def test_the_declared_classes_cover_more_than_green(self):
        # A corpus where everything says "registers" cannot distinguish "the API is intact"
        # from "the gate is not looking".
        self.assertGreater(len({a.expect for a in self.corpus.addons}), 1)


class ValidationTest(unittest.TestCase):
    def test_a_duplicate_slug_is_refused(self):
        problems = corpus_mod.validate(corpus_mod.Corpus("5.2.5", [entry(), entry()]), minimum=0)
        self.assertTrue(any("duplicate slug" in p for p in problems))

    def test_an_undeclared_licence_is_refused(self):
        problems = corpus_mod.validate(corpus_mod.Corpus("5.2.5", [entry(license="NOASSERTION")]), minimum=0)
        self.assertTrue(any("licence" in p for p in problems))

    def test_a_branch_name_is_not_a_pin(self):
        problems = corpus_mod.validate(corpus_mod.Corpus("5.2.5", [third_party(commit="main")]), minimum=0)
        self.assertTrue(any("40-character sha" in p for p in problems))

    def test_a_red_expectation_without_a_reason_is_a_skip(self):
        problems = corpus_mod.validate(corpus_mod.Corpus(
            "5.2.5", [third_party(expect="known-failure", reason="")]), minimum=0)
        self.assertTrue(any("needs a reason" in p for p in problems))

    def test_an_unknown_expectation_is_refused(self):
        problems = corpus_mod.validate(corpus_mod.Corpus("5.2.5", [entry(expect="maybe")]), minimum=0)
        self.assertTrue(any("expect 'maybe'" in p for p in problems))

    def test_a_package_that_is_not_an_identifier_is_refused(self):
        problems = corpus_mod.validate(corpus_mod.Corpus(
            "5.2.5", [third_party(package="material-combiner", package_path="material-combiner")]), minimum=0)
        self.assertTrue(any("not a Python identifier" in p for p in problems))

    def test_a_root_layout_entry_needs_no_package_path(self):
        corpus = corpus_mod.Corpus("5.2.5", [third_party(package_path="", root_layout=True)])
        self.assertEqual(corpus_mod.validate(corpus, minimum=0), [])

    def test_a_missing_package_path_is_refused_without_root_layout(self):
        problems = corpus_mod.validate(corpus_mod.Corpus(
            "5.2.5", [third_party(package_path="", root_layout=False)]), minimum=0)
        self.assertTrue(any("no package_path" in p for p in problems))

    def test_the_schema_is_checked(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "corpus.json"
            path.write_text(json.dumps({"schema": 99, "blender": "5.2.5", "addons": []}))
            with self.assertRaises(corpus_mod.CorpusError):
                corpus_mod.load(path)


class CacheTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.previous = os.environ.get("SCULPER_ADDON_CACHE")
        os.environ["SCULPER_ADDON_CACHE"] = self.directory.name

    def tearDown(self):
        if self.previous is None:
            os.environ.pop("SCULPER_ADDON_CACHE", None)
        else:
            os.environ["SCULPER_ADDON_CACHE"] = self.previous
        self.directory.cleanup()

    def test_the_cache_follows_the_environment(self):
        self.assertEqual(corpus_mod.cache_root(), Path(self.directory.name))

    def test_a_tarball_whose_hash_disagrees_with_the_pin_is_refused(self):
        addon = third_party()
        path = corpus_mod.tarball_path(addon)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"not the pinned bytes")
        with self.assertRaises(corpus_mod.CorpusError):
            corpus_mod.ensure_tarball(addon)

    def test_a_cached_tarball_is_never_downloaded_again(self):
        addon = third_party(sha256=corpus_mod.file_sha256(__file__))
        path = corpus_mod.tarball_path(addon)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(Path(__file__).read_bytes())
        self.assertEqual(corpus_mod.ensure_tarball(addon, allow_download=False), path)

    def test_offline_mode_says_so_instead_of_downloading(self):
        with self.assertRaises(corpus_mod.CorpusError) as caught:
            corpus_mod.ensure_tarball(third_party(), allow_download=False)
        self.assertIn("downloads are disabled", str(caught.exception))

    def test_root_layout_and_chain_produce_different_prefixes(self):
        self.assertEqual(corpus_mod.package_prefix(third_party(root_layout=True), "repo-abc"),
                         "repo-abc")
        self.assertEqual(corpus_mod.package_prefix(
            third_party(package_path="src/pkg", root_layout=False), "repo-abc"), "repo-abc/src/pkg")

    def test_installing_copies_into_scripts_addons(self):
        source = Path(self.directory.name) / "source"
        (source / "sub").mkdir(parents=True)
        (source / "__init__.py").write_text("x = 1\n")
        (source / "sub" / "mod.py").write_text("y = 2\n")
        scripts = Path(self.directory.name) / "scripts"
        target = corpus_mod.install(source, "renamed", scripts)
        self.assertEqual(target, scripts / "addons" / "renamed")
        self.assertTrue((target / "sub" / "mod.py").exists())


class ClassificationTest(unittest.TestCase):
    def classify(self, **result):
        base = {"imported": True, "registered": True, "error": None}
        base.update(result)
        return harness.classify(base)

    def test_success_is_registers(self):
        self.assertEqual(self.classify(), "registers")

    def test_a_failure_inside_disable_is_partial(self):
        self.assertEqual(self.classify(error={"stage": "disable", "type": "RuntimeError",
                                              "message": "unregister_class(...)"}), "partial")

    def test_a_missing_api_is_a_known_failure_not_the_environment(self):
        # bgl was removed from Blender; hiding that behind "environment" would turn the
        # single most important class of incompatibility into a skip.
        self.assertEqual(self.classify(imported=False, registered=False,
                                       error={"stage": "enable", "type": "ModuleNotFoundError",
                                              "message": "No module named 'bgl'"}), "known-failure")

    def test_our_own_interpreter_gaps_are_the_environment(self):
        self.assertEqual(self.classify(imported=False, registered=False,
                                       error={"stage": "enable", "type": "ModuleNotFoundError",
                                              "message": "No module named '_ssl'"}), "environment")

    def test_the_wheel_lacking_bpy_types_is_the_environment(self):
        self.assertEqual(self.classify(imported=False, registered=False,
                                       error={"stage": "enable", "type": "ModuleNotFoundError",
                                              "message": "No module named 'bpy_types'"}), "environment")

    def test_the_gap_comes_with_a_reason(self):
        gap = harness.environment_gap({"error": {
            "type": "ModuleNotFoundError", "message": "No module named '_ctypes'"}})
        self.assertIn("_ctypes", gap)

    def test_an_unrelated_importerror_is_not_the_environment(self):
        self.assertEqual(harness.environment_gap({"error": {
            "type": "ImportError", "message": "cannot import name 'foo' from 'bpy'"}}), "")


if __name__ == "__main__":
    unittest.main()
