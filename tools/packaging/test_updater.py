# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The updater's decisions, tested where they are decided.

No network here: a `file://` URL and a temporary directory are enough to exercise the part that
matters - the download is verified before it is used, and a mismatch leaves nothing behind. The
Windows signature check is tested as far as this machine can: the command is built, the *run* is a
seam, and every outcome of that run - accepted, refused, tool missing - has a test and its own error
reason. What no test here can do is prove that a real `signtool` accepts a real signature; that needs
a Windows machine and a certificate, and it is named as open rather than pretended.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

import delta
import updater
from updater import Decision, DeltaEntry, Manifest, UpdateError, Version


def payload(size: int = 4096) -> bytes:
    return bytes((index * 31 + 7) % 256 for index in range(size))


def manifest_for(path: Path, *, channel: str = "stable", version: str = "0.9.0",
                 minimum: str | None = None, digest: str | None = None,
                 size: int | None = None) -> Manifest:
    data = payload()
    path.write_bytes(data)
    return Manifest.from_json({
        "schema": 1,
        "channel": channel,
        "version": version,
        "url": path.as_uri(),
        "sha256": digest or hashlib.sha256(data).hexdigest(),
        "size": len(data) if size is None else size,
        "min_from": minimum,
    })


class VersionTest(unittest.TestCase):
    def test_a_release_is_newer_than_its_prerelease(self) -> None:
        self.assertLess(Version.parse("0.9.0-beta.2"), Version.parse("0.9.0"))

    def test_prerelease_numbers_are_numbers(self) -> None:
        # The case string comparison gets wrong, and the case that matters: the tenth beta.
        self.assertLess(Version.parse("0.9.0-beta.9"), Version.parse("0.9.0-beta.10"))

    def test_numeric_identifiers_sort_before_words(self) -> None:
        self.assertLess(Version.parse("1.0.0-1"), Version.parse("1.0.0-alpha"))

    def test_a_shorter_prerelease_is_older(self) -> None:
        self.assertLess(Version.parse("1.0.0-beta"), Version.parse("1.0.0-beta.1"))

    def test_build_metadata_does_not_order(self) -> None:
        self.assertEqual(Version.parse("1.0.0+build.7"), Version.parse("1.0.0+build.8"))

    def test_the_elements_order(self) -> None:
        ordered = ["0.9.0", "0.10.0", "1.0.0", "1.0.1", "1.10.0"]
        self.assertEqual(sorted(ordered, key=Version.parse), ordered)

    def test_parse_round_trips(self) -> None:
        for text in ("0.9.0", "0.9.0-beta.2", "1.2.3-rc.1+build.5"):
            self.assertEqual(str(Version.parse(text)), text)

    def test_garbage_is_refused(self) -> None:
        for text in ("", "1.0", "1.0.0.0", "v1.0.0", "1.0.0-"):
            with self.assertRaises(UpdateError):
                Version.parse(text)

    def test_is_prerelease(self) -> None:
        self.assertTrue(Version.parse("1.0.0-rc.1").is_prerelease)
        self.assertFalse(Version.parse("1.0.0").is_prerelease)


class ManifestTest(unittest.TestCase):
    def test_a_valid_manifest_parses(self) -> None:
        manifest = Manifest.from_json({
            "schema": 1, "channel": "beta", "version": "0.9.0-beta.3",
            "url": "https://example.invalid/x.exe", "sha256": "a" * 64, "size": 10,
            "min_from": "0.8.0",
        })
        self.assertEqual(manifest.channel, "beta")
        self.assertEqual(manifest.min_from, Version.parse("0.8.0"))

    def test_reasons_are_specific(self) -> None:
        cases = {
            "schema": {"schema": 99, "channel": "stable", "version": "1.0.0",
                       "url": "https://x/1", "sha256": "a" * 64, "size": 1},
            "channel": {"schema": 1, "channel": "weekly", "version": "1.0.0",
                        "url": "https://x/1", "sha256": "a" * 64, "size": 1},
            "version": {"schema": 1, "channel": "stable", "version": "1.0",
                        "url": "https://x/1", "sha256": "a" * 64, "size": 1},
            "url": {"schema": 1, "channel": "stable", "version": "1.0.0",
                    "url": "http://x/1", "sha256": "a" * 64, "size": 1},
            "sha256": {"schema": 1, "channel": "stable", "version": "1.0.0",
                       "url": "https://x/1", "sha256": "nope", "size": 1},
            "size": {"schema": 1, "channel": "stable", "version": "1.0.0",
                     "url": "https://x/1", "sha256": "a" * 64, "size": 0},
        }
        for reason, data in cases.items():
            with self.subTest(reason=reason):
                with self.assertRaises(UpdateError) as caught:
                    Manifest.from_json(data)
                self.assertEqual(caught.exception.reason, reason)

    def test_plain_http_is_refused(self) -> None:
        # A signature over a download that arrived over http is a signature over whatever the network
        # decided to deliver.
        with self.assertRaises(UpdateError) as caught:
            Manifest.from_json({"schema": 1, "channel": "stable", "version": "1.0.0",
                                "url": "http://example.invalid/x.exe", "sha256": "a" * 64, "size": 1})
        self.assertEqual(caught.exception.reason, "url")

    def test_a_missing_file_is_a_clear_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(UpdateError) as caught:
                Manifest.load(Path(tmp) / "nope.json")
            self.assertEqual(caught.exception.reason, "file")

    def test_broken_json_is_a_clear_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "broken.json"
            path.write_text("{", encoding="utf-8")
            with self.assertRaises(UpdateError) as caught:
                Manifest.load(path)
            self.assertEqual(caught.exception.reason, "json")


class DecideTest(unittest.TestCase):
    def make(self, channel: str = "stable", version: str = "0.9.0",
             minimum: str | None = None) -> Manifest:
        return Manifest.from_json({
            "schema": 1, "channel": channel, "version": version,
            "url": "https://example.invalid/x.exe", "sha256": "a" * 64, "size": 1,
            "min_from": minimum,
        })

    def test_a_newer_stable_build_is_an_update(self) -> None:
        decision = updater.decide(Version.parse("0.8.0"), "stable", self.make())
        self.assertTrue(decision.should_update)
        self.assertEqual(decision.exit_code, updater.EXIT_UPDATE)

    def test_the_same_version_is_up_to_date(self) -> None:
        decision = updater.decide(Version.parse("0.9.0"), "stable", self.make())
        self.assertEqual(decision.kind, "up_to_date")
        self.assertEqual(decision.exit_code, updater.EXIT_UP_TO_DATE)

    def test_a_stable_installation_is_not_dragged_onto_a_beta(self) -> None:
        decision = updater.decide(
            Version.parse("0.8.0"), "stable", self.make(channel="beta", version="0.9.0-beta.1")
        )
        self.assertEqual(decision.kind, "channel")
        self.assertEqual(decision.exit_code, updater.EXIT_SKIPPED)

    def test_a_stable_installation_may_opt_into_a_beta(self) -> None:
        decision = updater.decide(
            Version.parse("0.8.0"), "stable", self.make(channel="beta", version="0.9.0-beta.1"),
            allow_prerelease=True,
        )
        self.assertTrue(decision.should_update)

    def test_a_beta_installation_is_offered_stable(self) -> None:
        decision = updater.decide(
            Version.parse("0.9.0-beta.3"), "beta", self.make(version="0.9.0")
        )
        self.assertTrue(decision.should_update)

    def test_a_nightly_installation_is_offered_beta_and_stable(self) -> None:
        for channel, version in (("beta", "0.9.0-beta.5"), ("stable", "0.9.0")):
            with self.subTest(channel=channel):
                decision = updater.decide(
                    Version.parse("0.9.0-nightly.20261120"), "nightly",
                    self.make(channel=channel, version=version),
                )
                self.assertTrue(decision.should_update, decision.reason)

    def test_a_nightly_is_not_sent_back_to_an_older_line(self) -> None:
        # The channel may move up, the base version may not move down.
        decision = updater.decide(
            Version.parse("0.9.0-nightly.20261201"), "nightly",
            self.make(channel="stable", version="0.8.0"),
        )
        self.assertEqual(decision.kind, "downgrade")

    def test_a_nightly_of_the_same_line_moves_to_beta(self) -> None:
        decision = updater.decide(
            Version.parse("0.9.0-nightly.20261201"), "nightly",
            self.make(channel="beta", version="0.9.0-beta.4"),
        )
        self.assertTrue(decision.should_update)
        self.assertIn("nightly", decision.reason)

    def test_a_beta_installation_is_not_offered_a_nightly(self) -> None:
        decision = updater.decide(
            Version.parse("0.9.0-beta.1"), "beta",
            self.make(channel="nightly", version="0.9.0-nightly.20261201"),
        )
        self.assertEqual(decision.kind, "channel")

    def test_an_older_build_is_not_an_update(self) -> None:
        decision = updater.decide(Version.parse("0.9.1"), "stable", self.make(version="0.9.0"))
        self.assertEqual(decision.kind, "downgrade")
        self.assertEqual(decision.exit_code, updater.EXIT_DOWNGRADE)

    def test_a_checkpoint_is_named(self) -> None:
        decision = updater.decide(
            Version.parse("0.6.0"), "stable", self.make(version="1.0.0", minimum="0.9.0")
        )
        self.assertEqual(decision.kind, "checkpoint")
        self.assertIn("0.9.0", decision.reason)

    def test_an_unknown_channel_is_an_error(self) -> None:
        with self.assertRaises(UpdateError):
            updater.decide(Version.parse("1.0.0"), "weekly", self.make())


class StageTest(unittest.TestCase):
    def test_a_good_download_is_verified_and_renamed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "source.exe")
            destination = Path(tmp) / "download" / "Sculper-setup.exe"
            staged = updater.stage(manifest, destination)
            self.assertEqual(staged, destination)
            self.assertTrue(destination.is_file())
            self.assertFalse(destination.with_name(destination.name + ".part").exists())

    def test_a_wrong_hash_leaves_nothing_behind(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "source.exe", digest="b" * 64)
            destination = Path(tmp) / "out" / "setup.exe"
            with self.assertRaises(UpdateError) as caught:
                updater.stage(manifest, destination)
            self.assertEqual(caught.exception.reason, "sha256")
            self.assertFalse(destination.exists())
            self.assertFalse(destination.with_name(destination.name + ".part").exists())

    def test_a_short_download_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "source.exe", size=999999)
            destination = Path(tmp) / "out" / "setup.exe"
            with self.assertRaises(UpdateError) as caught:
                updater.stage(manifest, destination)
            self.assertEqual(caught.exception.reason, "size")
            self.assertFalse(destination.exists())

    def test_hashes_are_computed_over_the_whole_file(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "source.exe")
            destination = Path(tmp) / "out" / "setup.exe"
            # Deliberately tiny chunks: a hash computed per chunk instead of over the stream fails here.
            updater.stage(manifest, destination, chunk_size=7)
            self.assertEqual(
                hashlib.sha256(destination.read_bytes()).hexdigest(), manifest.sha256
            )

    def test_a_missing_source_is_a_download_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = Manifest.from_json({
                "schema": 1, "channel": "stable", "version": "1.0.0",
                "url": (Path(tmp) / "nope.exe").as_uri(), "sha256": "a" * 64, "size": 1,
            })
            with self.assertRaises(UpdateError) as caught:
                updater.stage(manifest, Path(tmp) / "out" / "setup.exe")
            self.assertEqual(caught.exception.reason, "download")

    def test_a_stream_that_lies_about_its_size_is_caught(self) -> None:
        class Liar(io.BytesIO):
            def __enter__(self):
                return self

            def __exit__(self, *_: object) -> None:
                return None

        with tempfile.TemporaryDirectory() as tmp:
            manifest = Manifest.from_json({
                "schema": 1, "channel": "stable", "version": "1.0.0",
                "url": "https://example.invalid/x.exe", "sha256": "a" * 64, "size": 10,
            })
            with self.assertRaises(UpdateError) as caught:
                updater.stage(manifest, Path(tmp) / "x.exe", opener=lambda _url: Liar(b"short"))
            self.assertEqual(caught.exception.reason, "size")


class DeltaManifestTest(unittest.TestCase):
    """The manifest's delta entries: what is accepted, and what is refused at parse time."""

    def base(self) -> dict:
        data = payload()
        return {
            "schema": 1,
            "channel": "stable",
            "version": "0.9.0",
            "url": "https://example.invalid/Sculper-setup.exe",
            "sha256": hashlib.sha256(data).hexdigest(),
            "size": len(data),
        }

    def entry(self, **overrides: object) -> dict:
        entry = {
            "from": "0.8.0",
            "url": "https://example.invalid/Sculper-0.8.0-0.9.0.scdl",
            "sha256": "a" * 64,
            "size": 1024,
        }
        entry.update(overrides)
        return entry

    def test_a_delta_is_parsed_with_its_base_version(self) -> None:
        manifest = Manifest.from_json(self.base() | {"deltas": [self.entry()]})
        self.assertEqual(len(manifest.deltas), 1)
        self.assertEqual(manifest.deltas[0].from_version, Version.parse("0.8.0"))
        self.assertEqual(manifest.delta_from(Version.parse("0.8.0")), manifest.deltas[0])

    def test_a_base_that_is_not_the_installed_one_is_not_used(self) -> None:
        manifest = Manifest.from_json(self.base() | {"deltas": [self.entry()]})
        # Not "the closest one": a patch for 0.8.0 cannot be applied to 0.7.9, and pretending
        # otherwise is how an updater corrupts an installation.
        self.assertIsNone(manifest.delta_from(Version.parse("0.7.9")))
        self.assertIsNone(manifest.delta_from(Version.parse("0.9.0")))

    def test_a_manifest_without_deltas_is_normal(self) -> None:
        self.assertEqual(Manifest.from_json(self.base()).deltas, ())

    def test_plain_http_is_refused_for_a_patch_too(self) -> None:
        with self.assertRaises(UpdateError) as caught:
            Manifest.from_json(self.base() | {"deltas": [self.entry(url="http://example.invalid/p.scdl")]})
        self.assertEqual(caught.exception.reason, "delta")

    def test_a_patch_without_a_digest_is_refused(self) -> None:
        for broken in ({"sha256": "not-a-digest"}, {"size": 0}, {"size": "1024"}, {"from": ""}):
            with self.subTest(broken=broken):
                with self.assertRaises(UpdateError) as caught:
                    Manifest.from_json(self.base() | {"deltas": [self.entry(**broken)]})
                self.assertEqual(caught.exception.reason, "delta")

    def test_two_patches_from_the_same_base_are_ambiguous(self) -> None:
        with self.assertRaises(UpdateError) as caught:
            Manifest.from_json(self.base() | {"deltas": [self.entry(), self.entry(url="https://x.invalid/b.scdl")]})
        self.assertEqual(caught.exception.reason, "delta")
        self.assertIn("two deltas", str(caught.exception))


class StageDeltaTest(unittest.TestCase):
    """Staging through a patch: the result is what is verified, and nothing is left behind."""

    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        base = payload(200_000)
        self.old = self.directory / "Sculper-0.8.0-setup.exe"
        self.new = self.directory / "Sculper-0.9.0-setup.exe"
        self.old.write_bytes(base)
        target = base[:120_000] + b"a changed window" * 64 + base[121_024:]
        self.new.write_bytes(target)
        self.patch = self.directory / "0.8.0-to-0.9.0.scdl"
        self.patch.write_bytes(delta.create_delta(base, target))
        self.destination = self.directory / "staged" / "Sculper-0.9.0-setup.exe"
        self.manifest = Manifest.from_json({
            "schema": 1,
            "channel": "stable",
            "version": "0.9.0",
            "url": self.new.as_uri(),
            "sha256": hashlib.sha256(target).hexdigest(),
            "size": len(target),
            "deltas": [{
                "from": "0.8.0",
                "url": self.patch.as_uri(),
                "sha256": hashlib.sha256(self.patch.read_bytes()).hexdigest(),
                "size": self.patch.stat().st_size,
            }],
        })

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def test_a_patch_produces_the_package_byte_for_byte(self) -> None:
        entry = self.manifest.delta_from(Version.parse("0.8.0"))
        assert entry is not None
        staged = updater.stage_delta(self.manifest, entry, self.old, self.destination)
        self.assertEqual(staged.read_bytes(), self.new.read_bytes())
        self.assertEqual(hashlib.sha256(staged.read_bytes()).hexdigest(), self.manifest.sha256)
        # The patch itself is not kept: after staging, the directory holds the package and nothing else.
        leftovers = sorted(path.name for path in self.destination.parent.iterdir())
        self.assertEqual(leftovers, [self.destination.name])

    def test_the_signature_check_runs_on_the_rebuilt_package_too(self) -> None:
        entry = self.manifest.delta_from(Version.parse("0.8.0"))
        assert entry is not None
        seen: list[Path] = []
        updater.stage_delta(self.manifest, entry, self.old, self.destination,
                            verifier=seen.append)
        self.assertEqual(len(seen), 1)
        self.assertTrue(seen[0].name.endswith(".part"))
        self.assertTrue(self.destination.is_file())

    def test_a_refused_delta_signature_leaves_the_patch_and_the_package_out(self) -> None:
        entry = self.manifest.delta_from(Version.parse("0.8.0"))
        assert entry is not None

        def verifier(path: Path) -> None:
            raise UpdateError("signature", "refused")

        with self.assertRaises(UpdateError):
            updater.stage_delta(self.manifest, entry, self.old, self.destination, verifier=verifier)
        self.assertEqual(sorted(path.name for path in self.destination.parent.iterdir()), [])

    def test_the_wrong_base_is_refused_and_leaves_nothing(self) -> None:
        entry = self.manifest.delta_from(Version.parse("0.8.0"))
        assert entry is not None
        other = self.directory / "some-other-build.exe"
        # Genuinely different bytes: `payload()` is deterministic, so using it here would have made
        # this test pass by accident - the "wrong base" would have been the right one.
        other.write_bytes(os.urandom(200_000))
        with self.assertRaises(UpdateError) as caught:
            updater.stage_delta(self.manifest, entry, other, self.destination)
        # Two honest flavours: the patch's own rebuild check says "digest" (the base was the same
        # size), or - if the bytes happened to fit - the manifest's digest rejects the result. What
        # must never happen is a silently installed wrong file, which the two assertions above
        # already rule out for the destination.
        self.assertIn(caught.exception.reason, {"delta", "sha256"})
        self.assertIn("digest", str(caught.exception).lower())
        self.assertFalse(self.destination.exists())
        self.assertFalse(self.destination.with_name(self.destination.name + ".part").exists())

    def test_a_corrupted_patch_is_caught_before_it_is_applied(self) -> None:
        broken = bytearray(self.patch.read_bytes())
        broken[-1] ^= 0xFF
        self.patch.write_bytes(bytes(broken))
        entry = self.manifest.delta_from(Version.parse("0.8.0"))
        assert entry is not None
        with self.assertRaises(UpdateError) as caught:
            updater.stage_delta(self.manifest, entry, self.old, self.destination)
        self.assertEqual(caught.exception.reason, "sha256")  # the patch arrived wrong, not the result
        self.assertFalse(self.destination.exists())

    def test_a_patch_that_no_longer_fits_the_base_is_a_delta_error(self) -> None:
        # A valid patch for a different base of the *same* size: its own digest matches, so only the
        # rebuild can catch it - and it does, as a bounds or digest error with its own token.
        other_base = os.urandom(200_000)
        foreign = delta.create_delta(other_base, self.new.read_bytes())
        self.patch.write_bytes(foreign)
        entry = DeltaEntry(
            from_version=Version.parse("0.8.0"),
            url=self.patch.as_uri(),
            sha256=hashlib.sha256(foreign).hexdigest(),
            size=len(foreign),
        )
        with self.assertRaises(UpdateError) as caught:
            updater.stage_delta(self.manifest, entry, self.old, self.destination)
        self.assertIn(caught.exception.reason, {"delta", "sha256"})
        self.assertFalse(self.destination.exists())

    def test_a_patch_that_is_not_smaller_than_the_package_is_refused(self) -> None:
        entry = DeltaEntry(
            from_version=Version.parse("0.8.0"),
            url=self.patch.as_uri(),
            sha256=hashlib.sha256(self.patch.read_bytes()).hexdigest(),
            size=self.manifest.size + 1,
        )
        with self.assertRaises(UpdateError) as caught:
            updater.stage_delta(self.manifest, entry, self.old, self.destination)
        self.assertEqual(caught.exception.reason, "delta")
        self.assertIn("not smaller", str(caught.exception))

    def test_staging_falls_back_to_the_whole_package_when_the_patch_fails(self) -> None:
        # The CLI path: a delta that does not apply must cost a slower update, not a failed one.
        arguments = [
            "stage", "--manifest", str(self._manifest_file()), "--to", str(self.directory / "staged"),
            "--source", str(self.old), "--current", "0.7.0",
        ]
        self.assertEqual(updater.main(arguments), updater.EXIT_UPDATE)
        staged = self.directory / "staged" / self.new.name
        self.assertEqual(staged.read_bytes(), self.new.read_bytes())

    def test_the_cli_uses_the_patch_when_it_fits(self) -> None:
        manifest_file = self._manifest_file()
        code = updater.main([
            "stage", "--manifest", str(manifest_file), "--to", str(self.directory / "staged"),
            "--source", str(self.old), "--current", "0.8.0",
        ])
        self.assertEqual(code, updater.EXIT_UPDATE)
        staged = self.directory / "staged" / self.new.name
        self.assertEqual(staged.read_bytes(), self.new.read_bytes())

    def test_the_cli_can_be_told_to_ignore_patches(self) -> None:
        code = updater.main([
            "stage", "--manifest", str(self._manifest_file()), "--to", str(self.directory / "staged"),
            "--source", str(self.old), "--current", "0.8.0", "--no-delta",
        ])
        self.assertEqual(code, updater.EXIT_UPDATE)

    def _manifest_file(self) -> Path:
        manifest_file = self.directory / "update.json"
        manifest_file.write_text(json.dumps({
            "schema": 1,
            "channel": "stable",
            "version": "0.9.0",
            "url": self.new.as_uri(),
            "sha256": self.manifest.sha256,
            "size": self.manifest.size,
            "deltas": [{
                "from": "0.8.0",
                "url": self.patch.as_uri(),
                "sha256": hashlib.sha256(self.patch.read_bytes()).hexdigest(),
                "size": self.patch.stat().st_size,
            }],
        }), encoding="utf-8")
        return manifest_file


class StateTest(unittest.TestCase):
    def make(self, version: str = "0.9.0", channel: str = "stable") -> Manifest:
        return Manifest.from_json({
            "schema": 1, "channel": channel, "version": version,
            "url": "https://example.invalid/x.exe", "sha256": "c" * 64, "size": 1,
        })

    def test_recording_round_trips(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            install_dir = Path(tmp)
            updater.record(install_dir, self.make(), when="2026-11-30T10:00:00+00:00")
            state = updater.read_state(install_dir)
            self.assertIsNotNone(state)
            assert state is not None
            self.assertEqual(state.version, Version.parse("0.9.0"))
            self.assertEqual(state.installed_at, "2026-11-30T10:00:00+00:00")

    def test_the_previous_version_is_kept_for_a_rollback(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            install_dir = Path(tmp)
            updater.record(install_dir, self.make(version="0.8.0"))
            updater.record(install_dir, self.make(version="0.9.0"))
            self.assertEqual(updater.rollback_target(install_dir), Version.parse("0.8.0"))

    def test_a_running_application_blocks_the_install(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(UpdateError) as caught:
                updater.record(Path(tmp), self.make(), running=lambda: True)
            self.assertEqual(caught.exception.reason, "running")
            self.assertFalse((Path(tmp) / updater.INSTALL_STATE).exists())

    def test_a_broken_state_file_does_not_block_an_update(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            install_dir = Path(tmp)
            (install_dir / updater.INSTALL_STATE).write_text("{ not json", encoding="utf-8")
            state = updater.record(install_dir, self.make())
            self.assertEqual(state.previous, "")

    def test_the_marker_is_consumed_exactly_once(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            install_dir = Path(tmp)
            state = updater.record(install_dir, self.make())
            updater.mark_pending(install_dir, state)
            self.assertEqual(updater.consume_pending(install_dir), Version.parse("0.9.0"))
            self.assertIsNone(updater.consume_pending(install_dir))

    def test_a_broken_marker_is_removed_rather_than_trusted(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            install_dir = Path(tmp)
            (install_dir / updater.PENDING_MARKER).write_text("nonsense", encoding="utf-8")
            self.assertIsNone(updater.consume_pending(install_dir))
            self.assertFalse((install_dir / updater.PENDING_MARKER).exists())


class ChainTest(unittest.TestCase):
    """Patches in a row: 0.8.0 -> 0.8.1 -> 0.9.0, with every hop's result declared."""

    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        base = payload(120_000)
        middle = base[:40_000] + b"a changed window in the middle" * 16 + base[40_432:]
        target = middle[:90_000] + b"another change near the end" * 8 + middle[90_184:]
        self.versions = {
            Version.parse("0.8.0"): base,
            Version.parse("0.8.1"): middle,
            Version.parse("0.9.0"): target,
        }
        self.source = self.directory / "0.8.0.exe"
        self.source.write_bytes(base)
        self.destination = self.directory / "staged" / "0.9.0.exe"

        entries = []
        for older, newer in ((Version.parse("0.8.0"), Version.parse("0.8.1")),
                             (Version.parse("0.8.1"), Version.parse("0.9.0"))):
            patch = delta.create_delta(self.versions[older], self.versions[newer])
            path = self.directory / f"{older}-to-{newer}.scdl"
            path.write_bytes(patch)
            entries.append({
                "from": str(older),
                "to": str(newer),
                "url": path.as_uri(),
                "sha256": hashlib.sha256(patch).hexdigest(),
                "size": len(patch),
                "to_sha256": hashlib.sha256(self.versions[newer]).hexdigest(),
                "to_size": len(self.versions[newer]),
            })
        self.entries = entries
        self.manifest = Manifest.from_json({
            "schema": 1,
            "channel": "stable",
            "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": hashlib.sha256(target).hexdigest(),
            "size": len(target),
            "deltas": entries,
        })

    def tearDown(self) -> None:
        self.temporary.cleanup()

    def test_the_chain_reaches_the_manifest_from_two_versions_back(self) -> None:
        chain = self.manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        self.assertEqual([str(hop.from_version) for hop in chain], ["0.8.0", "0.8.1"])
        staged = updater.stage_chain(self.manifest, chain, self.source, self.destination)
        self.assertEqual(staged.read_bytes(), self.versions[Version.parse("0.9.0")])
        self.assertEqual(sorted(path.name for path in self.destination.parent.iterdir()),
                         [self.destination.name])

    def test_a_direct_patch_wins_over_a_chain(self) -> None:
        # The shortest way is the one to take: a client at 0.8.0 with a direct patch available must not
        # walk two hops.
        direct = delta.create_delta(self.versions[Version.parse("0.8.0")],
                                    self.versions[Version.parse("0.9.0")])
        path = self.directory / "0.8.0-to-0.9.0.scdl"
        path.write_bytes(direct)
        manifest = Manifest.from_json({
            "schema": 1, "channel": "stable", "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": self.manifest.sha256, "size": self.manifest.size,
            "deltas": [*self.entries, {
                "from": "0.8.0",
                "url": path.as_uri(),
                "sha256": hashlib.sha256(direct).hexdigest(),
                "size": len(direct),
            }],
        })
        chain = manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        self.assertEqual(len(chain), 1)

    def test_a_hop_without_a_declared_result_is_refused(self) -> None:
        # A middle hop's output is what the next patch is built from; if nothing declares it, it is
        # the one step nothing verifies.
        broken = [dict(entry) for entry in self.entries]
        del broken[0]["to_sha256"]
        del broken[0]["to_size"]
        with self.assertRaises(UpdateError) as caught:
            Manifest.from_json({
                "schema": 1, "channel": "stable", "version": "0.9.0",
                "url": (self.directory / "0.9.0.exe").as_uri(),
                "sha256": self.manifest.sha256, "size": self.manifest.size,
                "deltas": broken,
            })
        self.assertEqual(caught.exception.reason, "delta")
        self.assertIn("nothing verifies", str(caught.exception))

    def test_a_hop_that_claims_a_different_result_than_the_manifest_is_refused(self) -> None:
        lying = [dict(entry) for entry in self.entries]
        lying[-1]["to_sha256"] = "0" * 64
        with self.assertRaises(UpdateError) as caught:
            Manifest.from_json({
                "schema": 1, "channel": "stable", "version": "0.9.0",
                "url": (self.directory / "0.9.0.exe").as_uri(),
                "sha256": self.manifest.sha256, "size": self.manifest.size,
                "deltas": lying,
            })
        self.assertEqual(caught.exception.reason, "delta")

    def test_two_hops_from_the_same_version_are_refused(self) -> None:
        doubled = [*self.entries, dict(self.entries[0], url=self.entries[1]["url"])]
        with self.assertRaises(UpdateError) as caught:
            Manifest.from_json({
                "schema": 1, "channel": "stable", "version": "0.9.0",
                "url": (self.directory / "0.9.0.exe").as_uri(),
                "sha256": self.manifest.sha256, "size": self.manifest.size,
                "deltas": doubled,
            })
        self.assertIn("two deltas", str(caught.exception))

    def test_an_unreachable_version_has_no_chain(self) -> None:
        self.assertIsNone(self.manifest.chain_from(Version.parse("0.7.0")))
        # And the version the manifest describes is where the chain would end: no hop needed.
        self.assertIsNone(self.manifest.chain_from(Version.parse("0.9.0")))

    def test_a_wrong_hop_digest_is_caught_at_that_hop_and_leaves_nothing(self) -> None:
        entries = [dict(entry) for entry in self.entries]
        entries[0]["to_sha256"] = "1" * 64
        manifest = Manifest.from_json({
            "schema": 1, "channel": "stable", "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": self.manifest.sha256, "size": self.manifest.size,
            "deltas": entries,
        })
        chain = manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        with self.assertRaises(UpdateError) as caught:
            updater.stage_chain(manifest, chain, self.source, self.destination)
        self.assertEqual(caught.exception.reason, "sha256")
        # Named by hop, because "the package does not match" would blame the wrong patch.
        self.assertIn("hop 1", str(caught.exception))
        self.assertEqual(sorted(path.name for path in self.destination.parent.iterdir()), [])

    def test_a_chain_that_costs_more_than_the_package_is_refused(self) -> None:
        chain = self.manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        expensive = tuple(replace(hop, size=self.manifest.size) for hop in chain)
        with self.assertRaises(UpdateError) as caught:
            updater.stage_chain(self.manifest, expensive, self.source, self.destination)
        self.assertEqual(caught.exception.reason, "delta")
        self.assertIn("costs more", str(caught.exception))

    def test_a_broken_chain_is_refused_before_a_byte_is_downloaded(self) -> None:
        chain = self.manifest.chain_from(Version.parse("0.8.0"))
        assert chain is not None
        for broken, expected in (
            (tuple(reversed(chain)), "broken"),
            (chain[:1], "ends at"),
            ((), "empty"),
        ):
            with self.assertRaises(UpdateError) as caught:
                updater.stage_chain(self.manifest, broken, self.source, self.destination)
            self.assertIn(expected, str(caught.exception))

    def test_the_cli_walks_the_chain(self) -> None:
        document = self.directory / "update.json"
        document.write_text(json.dumps({
            "schema": 1, "channel": "stable", "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": self.manifest.sha256, "size": self.manifest.size,
            "deltas": self.entries,
        }), encoding="utf-8")
        target = self.directory / "cli-staged"
        self.assertEqual(
            updater.main(["stage", "--manifest", str(document), "--to", str(target),
                          "--source", str(self.source), "--current", "0.8.0"]),
            updater.EXIT_UPDATE,
        )
        self.assertEqual((target / "0.9.0.exe").read_bytes(), self.versions[Version.parse("0.9.0")])

    def test_the_cli_falls_back_to_the_package_when_a_hop_is_missing(self) -> None:
        document = self.directory / "update.json"
        document.write_text(json.dumps({
            "schema": 1, "channel": "stable", "version": "0.9.0",
            "url": (self.directory / "0.9.0.exe").as_uri(),
            "sha256": self.manifest.sha256, "size": self.manifest.size,
            "deltas": [self.entries[1]],
        }), encoding="utf-8")
        (self.directory / "0.9.0.exe").write_bytes(self.versions[Version.parse("0.9.0")])
        target = self.directory / "cli-staged"
        self.assertEqual(
            updater.main(["stage", "--manifest", str(document), "--to", str(target),
                          "--source", str(self.source), "--current", "0.8.0"]),
            updater.EXIT_UPDATE,
        )
        self.assertTrue((target / "0.9.0.exe").is_file())


class CommandTest(unittest.TestCase):
    def test_the_installer_runs_silently_and_does_not_reboot(self) -> None:
        command = updater.install_command(Path("/tmp/Sculper-0.9.0-setup.exe"))
        self.assertEqual(command[0], "/tmp/Sculper-0.9.0-setup.exe")
        self.assertIn("/VERYSILENT", command)
        self.assertIn("/NORESTART", command)

    def test_the_signature_check_is_built_not_faked(self) -> None:
        command = updater.verify_command(Path("/tmp/x.exe"))
        self.assertEqual(command[:3], ["signtool", "verify", "/pa"])
        self.assertIn("/tmp/x.exe", command)


class SignatureTest(unittest.TestCase):
    """The check that runs, with the one part that cannot run here replaced by a seam."""

    def test_a_refused_signature_is_a_signature_error(self) -> None:
        said = "SignTool Error: A certificate chain processed, but terminated in a root\n"
        with self.assertRaises(UpdateError) as caught:
            updater.verify_signature(Path("/tmp/x.exe"), runner=lambda command: (1, said))
        self.assertEqual(caught.exception.reason, "signature")
        self.assertIn("terminated in a root", str(caught.exception))

    def test_the_reason_is_the_tools_last_word_not_its_banner(self) -> None:
        output = "Verifying: x.exe\nrunning\nNumber of files successfully Verified: 0\n"
        with self.assertRaises(UpdateError) as caught:
            updater.verify_signature(Path("/tmp/x.exe"), runner=lambda command: (2, output))
        self.assertIn("successfully Verified: 0", str(caught.exception))

    def test_an_accepted_signature_returns_quietly(self) -> None:
        seen: list[list[str]] = []

        def runner(command: list[str]) -> tuple[int, str]:
            seen.append(command)
            return 0, "Successfully verified: x.exe\n"

        updater.verify_signature(Path("/tmp/x.exe"), runner=runner)
        self.assertEqual(seen, [updater.verify_command(Path("/tmp/x.exe"))])

    def test_a_missing_tool_says_nothing_was_verified(self) -> None:
        # Not `signature`: a machine without the SDK has refused nothing, and the message has to say
        # that instead of implying the package failed.
        with self.assertRaises(UpdateError) as caught:
            updater._default_runner(["signtool-does-not-exist", "verify", "/pa", "/tmp/x.exe"])
        self.assertEqual(caught.exception.reason, "signature-missing")
        self.assertIn("not", str(caught.exception))
        self.assertIn("verified", str(caught.exception))

    def test_the_real_command_reports_a_missing_tool_the_same_way(self) -> None:
        caught = None
        try:
            updater.verify_signature(Path("/tmp/definitely-not-there.exe"),
                                     command=["signtool-does-not-exist", "verify"])
        except UpdateError as error:
            caught = error
        if caught is None:
            self.skipTest("a program called signtool-does-not-exist is on PATH, which is absurd")
        self.assertEqual(caught.reason, "signature-missing")

    def test_the_check_sees_the_partial_file_and_a_refusal_leaves_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "Sculper-setup.exe")
            destination = Path(tmp) / "staged" / "Sculper-setup.exe"
            seen: list[Path] = []

            def verifier(path: Path) -> None:
                seen.append(path)
                self.assertTrue(path.name.endswith(".part"), "the check must run before the rename")
                self.assertFalse(destination.exists(), "the download must not be usable yet")
                raise UpdateError("signature", "refused")

            with self.assertRaises(UpdateError):
                updater.stage(manifest, destination, verifier=verifier)
            self.assertEqual(len(seen), 1)
            self.assertEqual(sorted(path.name for path in destination.parent.iterdir()), [])

    def test_an_accepted_partial_file_becomes_the_download(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "Sculper-setup.exe")
            destination = Path(tmp) / "staged" / "Sculper-setup.exe"
            updater.stage(manifest, destination, verifier=lambda path: None)
            self.assertTrue(destination.is_file())
            self.assertEqual(hashlib.sha256(destination.read_bytes()).hexdigest(), manifest.sha256)


class CommandLineTest(unittest.TestCase):
    def test_check_accepts_a_valid_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "x.exe")
            path = Path(tmp) / "update.json"
            path.write_text(json.dumps({
                "schema": 1, "channel": "stable", "version": "0.9.0", "url": manifest.url,
                "sha256": manifest.sha256, "size": manifest.size,
            }), encoding="utf-8")
            self.assertEqual(updater.main(["check", str(path)]), updater.EXIT_UP_TO_DATE)

    def test_decide_reports_through_the_exit_code(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "x.exe")
            path = Path(tmp) / "update.json"
            path.write_text(json.dumps({
                "schema": 1, "channel": "stable", "version": "0.9.0", "url": manifest.url,
                "sha256": manifest.sha256, "size": manifest.size,
            }), encoding="utf-8")
            self.assertEqual(
                updater.main(["decide", "--current", "0.8.0", "--manifest", str(path)]),
                updater.EXIT_UPDATE,
            )
            self.assertEqual(
                updater.main(["decide", "--current", "0.9.0", "--manifest", str(path)]),
                updater.EXIT_UP_TO_DATE,
            )
            self.assertEqual(
                updater.main(["decide", "--current", "1.0.0", "--manifest", str(path)]),
                updater.EXIT_DOWNGRADE,
            )

    def test_stage_downloads_into_the_target_directory(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "Sculper-setup.exe")
            path = Path(tmp) / "update.json"
            path.write_text(json.dumps({
                "schema": 1, "channel": "stable", "version": "0.9.0", "url": manifest.url,
                "sha256": manifest.sha256, "size": manifest.size,
            }), encoding="utf-8")
            target = Path(tmp) / "staged"
            self.assertEqual(
                updater.main(["stage", "--manifest", str(path), "--to", str(target)]),
                updater.EXIT_UPDATE,
            )
            self.assertTrue((target / "Sculper-setup.exe").is_file())

    def test_install_writes_the_state_and_the_marker(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "Sculper-setup.exe")
            path = Path(tmp) / "update.json"
            path.write_text(json.dumps({
                "schema": 1, "channel": "stable", "version": "0.9.0", "url": manifest.url,
                "sha256": manifest.sha256, "size": manifest.size,
            }), encoding="utf-8")
            install_dir = Path(tmp) / "Sculper"
            self.assertEqual(
                updater.main(["install", "--manifest", str(path), "--staged", str(Path(tmp) / "s.exe"),
                              "--dir", str(install_dir)]),
                updater.EXIT_UPDATE,
            )
            self.assertTrue((install_dir / updater.INSTALL_STATE).is_file())
            self.assertTrue((install_dir / updater.PENDING_MARKER).is_file())

    def test_a_running_application_is_refused_on_the_command_line(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            manifest = manifest_for(Path(tmp) / "x.exe")
            path = Path(tmp) / "update.json"
            path.write_text(json.dumps({
                "schema": 1, "channel": "stable", "version": "0.9.0", "url": manifest.url,
                "sha256": manifest.sha256, "size": manifest.size,
            }), encoding="utf-8")
            self.assertEqual(
                updater.main(["install", "--manifest", str(path), "--staged", "x", "--dir", tmp,
                              "--running"]),
                1,
            )

    def test_nothing_to_do_is_a_usage_error(self) -> None:
        self.assertEqual(updater.main([]), 2)


class DecisionLineTest(unittest.TestCase):
    def test_a_decision_renders(self) -> None:
        decision = Decision("update", "why", Version.parse("1.0.0"), None, updater.EXIT_UPDATE)
        self.assertIn("update", updater._decision_line(decision))


if __name__ == "__main__":
    unittest.main()
