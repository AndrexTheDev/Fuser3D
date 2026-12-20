# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The generator and the updater, tested against each other.

A patch format is only as honest as the loop it is used in: here a directory of three builds goes in,
a `deltas` list comes out, that list goes into a manifest, and the manifest has to walk a client from
the oldest build to the target **byte for byte**. A generator that produced patches the updater
refuses would pass its own test and fail its only customer.
"""

from __future__ import annotations

import hashlib
import json
import tempfile
import unittest
from pathlib import Path

import delta_set
import updater
from updater import Manifest, UpdateError, Version

V1 = b"sculper 0.8.0" + bytes(range(200)) * 400
V2 = V1[:30_000] + b"a change in the middle" * 40 + V1[30_920:]
V3 = V2[:60_000] + b"a second change, further along" * 8 + V2[60_256:]


def write_builds(directory: Path) -> dict[Version, Path]:
    paths: dict[Version, Path] = {}
    for version, data in (("0.8.0", V1), ("0.8.1", V2), ("0.9.0", V3)):
        path = directory / f"{version}.exe"
        path.write_bytes(data)
        paths[Version.parse(version)] = path
    return paths


def manifest_from(entries: list[delta_set.DeltaDocument], directory: Path) -> Manifest:
    return Manifest.from_json({
        "schema": 1,
        "channel": "stable",
        "version": "0.9.0",
        "url": (directory / "0.9.0.exe").as_uri(),
        "sha256": hashlib.sha256(V3).hexdigest(),
        "size": len(V3),
        "deltas": entries,
    })


class GeneratorTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.builds = write_builds(self.directory)

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def test_discover_keys_builds_by_version_and_ignores_the_rest(self) -> None:
        (self.directory / "notes.txt").write_text("not a build", encoding="utf-8")
        (self.directory / "Sculper-0.9.1-beta.1.exe").write_bytes(b"a prerelease build")
        builds = delta_set.discover(self.directory)
        self.assertEqual(sorted(str(version) for version in builds),
                         ["0.8.0", "0.8.1", "0.9.0", "0.9.1-beta.1"])

    def test_consecutive_hops_are_the_chain(self) -> None:
        hops = delta_set.plan(self.builds, Version.parse("0.9.0"), mode="chain")
        self.assertEqual([(str(a), str(b)) for a, b in hops],
                         [("0.8.0", "0.8.1"), ("0.8.1", "0.9.0")])

    def test_a_target_that_is_not_the_newest_build_ends_the_chain_there(self) -> None:
        # A release of 0.8.1 in a directory that already holds 0.9.0 must not produce a patch to 0.9.0.
        self.builds[Version.parse("0.9.1")] = self.directory / "0.9.1.exe"
        self.builds[Version.parse("0.9.1")].write_bytes(b"a later build")
        hops = delta_set.plan(self.builds, Version.parse("0.8.1"), mode="chain")
        self.assertEqual([(str(a), str(b)) for a, b in hops], [("0.8.0", "0.8.1")])

    def test_direct_mode_writes_one_hop_per_base(self) -> None:
        hops = delta_set.plan(self.builds, Version.parse("0.9.0"), mode="direct")
        self.assertEqual([(str(a), str(b)) for a, b in hops],
                         [("0.8.0", "0.9.0"), ("0.8.1", "0.9.0")])

    def test_the_generated_entries_carry_every_declared_result(self) -> None:
        entries = delta_set.build(self.builds, delta_set.plan(self.builds, Version.parse("0.9.0"),
                                                              mode="chain"),
                                  self.directory / "patches")
        self.assertEqual(len(entries), 2)
        for entry in entries:
            self.assertEqual(entry["to_sha256"],
                             hashlib.sha256((self.directory / f"{entry['to']}.exe").read_bytes()).hexdigest())
            self.assertGreater(entry["to_size"], 0)
        # Every patch on disk hashes to what the entry says: the manifest is the only trust anchor,
        # but a generator that cannot reproduce its own digests is broken.
        for entry in entries:
            patch = (self.directory / "patches" / Path(entry["url"]).name).read_bytes()
            self.assertEqual(hashlib.sha256(patch).hexdigest(), entry["sha256"])

    def test_the_updater_walks_what_the_generator_wrote(self) -> None:
        entries = delta_set.build(self.builds, delta_set.plan(self.builds, Version.parse("0.9.0"),
                                                              mode="chain"),
                                  self.directory / "patches")
        manifest = manifest_from(entries, self.directory)
        chain = manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        self.assertEqual(len(chain), 2)
        destination = self.directory / "staged" / "0.9.0.exe"
        staged = updater.stage_chain(manifest, chain, self.builds[Version.parse("0.8.0")], destination)
        self.assertEqual(staged.read_bytes(), V3)

    def test_chain_and_direct_entries_can_live_in_one_manifest(self) -> None:
        # `--mode both` is the interesting case and the reason the generator has to de-duplicate: the
        # consecutive chain and the direct hops share `0.8.1 -> 0.9.0`, and the manifest refuses two
        # entries for the same hop - correctly, because only one of them can be the intended one.
        document = self.directory / "update.json"
        document.write_text(json.dumps({
            "schema": 1, "channel": "stable", "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": hashlib.sha256(V3).hexdigest(), "size": len(V3),
        }), encoding="utf-8")
        self.assertEqual(
            delta_set.main(["--builds", str(self.directory), "--target", "0.9.0",
                            "--out", str(self.directory / "patches"), "--mode", "both",
                            "--write-manifest", str(document)]),
            0,
        )
        manifest = Manifest.load(document)
        # 0.8.0 has a direct patch, so the chain is one hop; 0.8.1 only has its own.
        fast = manifest.chain_from(Version.parse("0.8.0"))
        assert fast is not None
        self.assertEqual(len(fast), 1)
        slow = manifest.chain_from(Version.parse("0.8.1"))
        assert slow is not None
        self.assertEqual(len(slow), 1)

    def test_the_command_line_writes_the_manifest(self) -> None:
        document = self.directory / "update.json"
        document.write_text(json.dumps({
            "schema": 1, "channel": "stable", "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": hashlib.sha256(V3).hexdigest(), "size": len(V3),
        }), encoding="utf-8")
        self.assertEqual(
            delta_set.main([
                "--builds", str(self.directory), "--target", "0.9.0",
                "--out", str(self.directory / "patches"), "--write-manifest", str(document),
            ]),
            0,
        )
        manifest = Manifest.load(document)
        chain = manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        staged = updater.stage_chain(manifest, chain, self.builds[Version.parse("0.8.0")],
                                     self.directory / "staged" / "0.9.0.exe")
        self.assertEqual(staged.read_bytes(), V3)

    def test_a_missing_target_is_a_usage_error(self) -> None:
        with self.assertRaises(SystemExit):
            delta_set.plan(self.builds, Version.parse("1.0.0"), mode="chain")

    def test_a_lying_middle_hop_is_caught_where_it_is_applied(self) -> None:
        # A middle hop's result is declared by the entry itself, so the manifest cannot contradict it -
        # the *updater* can, at the moment the hop runs, because that is when the bytes exist. Both
        # halves are needed: the manifest refuses what it can know, the chain refuses the rest.
        entries = delta_set.build(self.builds, delta_set.plan(self.builds, Version.parse("0.9.0"),
                                                             mode="chain"),
                                  self.directory / "patches")
        entries[0]["to_sha256"] = "f" * 64
        manifest = manifest_from(entries, self.directory)
        chain = manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        with self.assertRaises(UpdateError) as caught:
            updater.stage_chain(manifest, chain, self.builds[Version.parse("0.8.0")],
                                self.directory / "staged" / "0.9.0.exe")
        self.assertIn("hop 1", str(caught.exception))


if __name__ == "__main__":
    unittest.main()
