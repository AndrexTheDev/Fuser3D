# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The updater's decisions, tested where they are decided.

No network here: a `file://` URL and a temporary directory are enough to exercise the part that
matters - the download is verified before it is used, and a mismatch leaves nothing behind. What is
*not* tested here is the Windows signature check; `verify_command` builds it and says so out loud.
"""

from __future__ import annotations

import hashlib
import io
import json
import tempfile
import unittest
from pathlib import Path

import updater
from updater import Decision, Manifest, UpdateError, Version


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
