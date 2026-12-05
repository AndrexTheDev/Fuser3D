#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the build bootstrap.

Run:  python -m unittest discover -s tools/build -v
"""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import bootstrap as bs  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
BRAND = json.loads((REPO_ROOT / "brand" / "brand.json").read_text())
LOCK = json.loads((REPO_ROOT / "tools" / "build" / "upstream.lock.json").read_text())


class TestPresets(unittest.TestCase):
    presets: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.presets = bs.build_presets(BRAND, LOCK)

    def test_schema_and_count(self) -> None:
        self.assertEqual(self.presets["version"], 6)
        self.assertEqual(len(self.presets["configurePresets"]), 3)
        names = [p["name"] for p in self.presets["configurePresets"]]
        self.assertEqual(names, ["win64-release", "win64-relwithdebinfo", "win64-debug"])

    def test_binary_dirs_are_unique(self) -> None:
        dirs = [p["binaryDir"] for p in self.presets["configurePresets"]]
        self.assertEqual(len(dirs), len(set(dirs)))

    def test_brand_is_injected_from_file(self) -> None:
        text = json.dumps(self.presets)
        self.assertIn("Sculper - Windows x64 (Release)", text)
        self.assertIn('"SCULPER_BRAND_NAME": "Sculper"', text)
        self.assertIn('"SCULPER_PYTHON_NAMESPACE": "sculper"', text)

    def test_no_legacy_brand_leaks_in(self) -> None:
        text = json.dumps(self.presets).lower()
        for legacy in ("fuser3d", "fuser", "fuse "):
            self.assertNotIn(legacy, text)

    def test_build_presets_reference_existing_configure(self) -> None:
        configure = {p["name"] for p in self.presets["configurePresets"]}
        for preset in self.presets["buildPresets"]:
            self.assertIn(preset["configurePreset"], configure)

    def test_windows_only_condition(self) -> None:
        for preset in self.presets["configurePresets"]:
            self.assertEqual(preset["condition"]["type"], "equals")
            self.assertEqual(preset["condition"]["rhs"], "Windows")

    def test_upstream_commit_is_carried_through(self) -> None:
        flag = self.presets["configurePresets"][0]["cacheVariables"]["SCULPER_UPSTREAM_COMMIT"]
        self.assertEqual(flag, LOCK["upstream"]["commit"])

    def test_write_presets_to_disk(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "CMakePresets.json"
            self.assertEqual(bs.main([
                "--write-presets", "--brand", str(REPO_ROOT / "brand" / "brand.json"),
                "--lock", str(REPO_ROOT / "tools/build/upstream.lock.json"),
                "--presets-out", str(out),
            ]), 0)
            self.assertTrue(out.exists())
            json.loads(out.read_text())


class TestEnvironment(unittest.TestCase):
    def test_missing_required_tool_fails(self) -> None:
        reqs = [bs.ToolRequirement("definitely-not-installed", None, True, "install it")]
        with mock.patch.object(bs, "REQUIREMENTS", reqs):
            self.assertEqual(bs.main(["--check-env"]), 1)

    def test_allow_missing_downgrades_to_zero(self) -> None:
        reqs = [bs.ToolRequirement("definitely-not-installed", None, True, "install it")]
        with mock.patch.object(bs, "REQUIREMENTS", reqs):
            self.assertEqual(bs.main(["--check-env", "--allow-missing"]), 0)

    def test_optional_tool_does_not_fail(self) -> None:
        reqs = [bs.ToolRequirement("definitely-not-installed", None, False, "optional")]
        with mock.patch.object(bs, "REQUIREMENTS", reqs):
            self.assertEqual(bs.main(["--check-env"]), 0)

    def test_version_comparison(self) -> None:
        reqs = [bs.ToolRequirement("git", (99, 0), True, "upgrade")]
        with mock.patch.object(bs, "REQUIREMENTS", reqs):
            self.assertEqual(bs.main(["--check-env"]), 1)


class TestDependencies(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write_lock(self, packages: list[dict]) -> Path:
        path = self.tmp / "deps.json"
        path.write_text(json.dumps({"schema": 1, "packages": packages}))
        return path

    def test_unpinned_blocks_the_build(self) -> None:
        lock = self.write_lock([{"name": "zlib", "version": "1.3.1", "url": "x", "archive": "z.tgz", "sha256": None}])
        self.assertEqual(bs.main(["--plan-deps", "--deps", str(lock)]), 1)

    def test_fully_pinned_passes(self) -> None:
        lock = self.write_lock([{"name": "zlib", "version": "1.3.1", "url": "x", "archive": "z.tgz", "sha256": "a" * 64}])
        self.assertEqual(bs.main(["--plan-deps", "--deps", str(lock)]), 0)

    def test_verify_ok_mismatch_missing(self) -> None:
        archive = self.tmp / "z.tgz"
        archive.write_bytes(b"payload")
        digest = hashlib.sha256(b"payload").hexdigest()

        lock = self.write_lock([{"name": "zlib", "version": "1", "url": "x", "archive": "z.tgz", "sha256": digest}])
        self.assertEqual(bs.main(["--verify-deps", "--deps", str(lock), "--deps-dir", str(self.tmp)]), 0)

        archive.write_bytes(b"tampered")
        self.assertEqual(bs.main(["--verify-deps", "--deps", str(lock), "--deps-dir", str(self.tmp)]), 1)

        archive.unlink()
        self.assertEqual(bs.main(["--verify-deps", "--deps", str(lock), "--deps-dir", str(self.tmp)]), 1)

    def test_unpinned_strict_vs_lenient(self) -> None:
        (self.tmp / "z.tgz").write_bytes(b"payload")
        lock = self.write_lock([{"name": "zlib", "version": "1", "url": "x", "archive": "z.tgz", "sha256": None}])
        self.assertEqual(bs.main(["--verify-deps", "--deps", str(lock), "--deps-dir", str(self.tmp)]), 0)
        self.assertEqual(bs.main([
            "--verify-deps", "--strict", "--deps", str(lock), "--deps-dir", str(self.tmp)]), 1)


class TestConfigErrors(unittest.TestCase):
    def test_broken_json_exits_2(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / "bad.json"
            bad.write_text("{ nope")
            self.assertEqual(bs.main(["--plan-deps", "--deps", str(bad)]), 2)

    def test_no_mode_exits_2(self) -> None:
        with self.assertRaises(SystemExit):
            bs.main([])


class TestCommittedFiles(unittest.TestCase):
    def test_committed_presets_match_generator(self) -> None:
        committed = json.loads((REPO_ROOT / "CMakePresets.json").read_text())
        self.assertEqual(committed, bs.build_presets(BRAND, LOCK))

    def test_upstream_lock_is_resolved_to_a_real_commit(self) -> None:
        up = LOCK["upstream"]
        self.assertRegex(up["commit"], r"^[0-9a-f]{40}$", "commit must be a full SHA-1")
        self.assertRegex(up["tag"], r"^v5\.[0-9]+\.[0-9]+$", "tag must be a release tag")
        self.assertIn("api.github.com", LOCK["meta"]["note"])
        self.assertIn(up["tag"], " ".join(up["bootstrap_steps"]))
