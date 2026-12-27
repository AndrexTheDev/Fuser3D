#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for pin_deps.py using file:// URLs (no network in tests)."""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import pin_deps as pd  # noqa: E402


class TestPinDeps(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.payload = b"archive-payload-42"
        self.source = self.root / "upstream" / "pkg-1.0.tar.gz"
        self.source.parent.mkdir(parents=True)
        self.source.write_bytes(self.payload)
        self.digest = hashlib.sha256(self.payload).hexdigest()
        self.dir = self.root / "deps"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write_lock(self, **overrides) -> Path:
        pkg = {
            "name": "pkg",
            "version": "1.0",
            "url": self.source.as_uri(),
            "archive": "pkg-1.0.tar.gz",
            "bytes": len(self.payload),
            "sha256": self.digest,
            "pin_quality": "git-archive",
        }
        pkg.update(overrides)
        path = self.root / "deps.json"
        path.write_text(json.dumps({"schema": 2, "packages": [pkg]}))
        return path

    def test_downloads_and_verifies(self) -> None:
        lock = self.write_lock()
        self.assertEqual(pd.main(["--verify", "--deps", str(lock), "--dir", str(self.dir)]), 0)
        self.assertEqual((self.dir / "pkg-1.0.tar.gz").read_bytes(), self.payload)

    def test_detects_mismatch(self) -> None:
        lock = self.write_lock(sha256="0" * 64)
        self.assertEqual(pd.main(["--verify", "--deps", str(lock), "--dir", str(self.dir)]), 1)

    def test_detects_size_drift(self) -> None:
        lock = self.write_lock(bytes=999)
        self.assertEqual(pd.main(["--verify", "--deps", str(lock), "--dir", str(self.dir)]), 1)

    def test_unpinned_is_reported(self) -> None:
        lock = self.write_lock(sha256=None)
        self.assertEqual(pd.main(["--verify", "--deps", str(lock), "--dir", str(self.dir)]), 1)

    def test_no_fetch_reports_missing(self) -> None:
        lock = self.write_lock()
        self.assertEqual(pd.main([
            "--verify", "--no-fetch", "--deps", str(lock), "--dir", str(self.dir)]), 1)

    def test_update_records_hash(self) -> None:
        lock = self.write_lock(sha256=None, bytes=None)
        self.dir.mkdir(parents=True, exist_ok=True)
        (self.dir / "pkg-1.0.tar.gz").write_bytes(self.payload)
        self.assertEqual(pd.main(["--update", "--deps", str(lock), "--dir", str(self.dir)]), 0)
        data = json.loads(lock.read_text())
        self.assertEqual(data["packages"][0]["sha256"], self.digest)
        self.assertEqual(data["packages"][0]["bytes"], len(self.payload))
        self.assertEqual(data["packages"][0]["sha256_source"], "computed from download")

    def test_update_is_idempotent(self) -> None:
        lock = self.write_lock()
        self.dir.mkdir(parents=True, exist_ok=True)
        (self.dir / "pkg-1.0.tar.gz").write_bytes(self.payload)
        before = lock.read_text()
        self.assertEqual(pd.main(["--update", "--deps", str(lock), "--dir", str(self.dir)]), 0)
        self.assertEqual(lock.read_text(), before)

    def test_list_mode(self) -> None:
        lock = self.write_lock()
        self.assertEqual(pd.main(["--list", "--deps", str(lock)]), 0)

    def test_broken_lock_exits_2(self) -> None:
        bad = self.root / "bad.json"
        bad.write_text("{ nope")
        self.assertEqual(pd.main(["--list", "--deps", str(bad)]), 2)

    def test_unreachable_url_is_a_problem_not_a_crash(self) -> None:
        lock = self.write_lock(url=(self.root / "does-not-exist.tar.gz").as_uri())
        self.assertEqual(pd.main(["--verify", "--deps", str(lock), "--dir", str(self.dir)]), 1)


class TestCommittedLock(unittest.TestCase):
    def test_committed_lock_is_fully_pinned(self) -> None:
        lock = json.loads((Path(__file__).resolve().parents[2] / "tools/build/deps.lock.json").read_text())
        for pkg in lock["packages"]:
            self.assertRegex(pkg["sha256"], r"^[0-9a-f]{64}$", pkg["name"])
            self.assertIn(pkg["pin_quality"], {"release-asset", "git-archive"}, pkg["name"])
            self.assertGreater(pkg["bytes"], 0, pkg["name"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
