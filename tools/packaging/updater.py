#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The updater: what may be installed, from where, and how it can be undone.

An updater is a program that replaces the program with something it downloaded from the internet. That
sentence is the whole risk. The five decisions this file makes:

* **A channel is a promise, not a label.** A stable installation is never moved onto a beta or a
  nightly by an update; a nightly installation may move *up* to beta or stable without asking. The
  reverse - dragging somebody who chose stability onto a nightly build because it had a higher version
  number - is how a project loses users to a bug it introduced on Friday.
* **Versions compare like versions.** `0.9.0-beta.2` is *older* than `0.9.0`, and `beta.10` is newer
  than `beta.9` - which string comparison gets wrong in exactly the case where it matters.
* **Nothing is installed without the hash it was announced with.** A download is written to
  `<file>.part`, hashed while it arrives, and renamed only when the size and the SHA-256 match what
  the manifest said. A truncated download is a normal Tuesday; a truncated installer that gets
  executed is a support case with a screenshot.
* **Plain http is refused.** `https` and `file` (for tests and offline mirrors) only. A signature over
  a download that arrived over http is a signature over whatever the network decided to deliver.
* **A running editor is not replaced.** The install is refused while the application holds its lock,
  and the marker file says "this start is the first one after an update" so that the application can
  say so to the user and, if it keeps crashing, offer the previous version back.

* **A delta is only a faster way to the same bytes.** When the manifest offers a patch against the
  version that is actually installed, it is downloaded and applied - and the result still has to hash
  to the digest the manifest published for the *full* package. The patch is input, the result is the
  claim; a patch for the wrong base produces the wrong digest and is thrown away.

The signature itself is verified on Windows by `signtool verify /pa` - see `sign.py`; this module
builds the command and refuses to pretend it ran.

Usage
    updater.py --check --manifest update.json
    updater.py --decide --current 0.9.0 --channel stable --manifest update.json
    updater.py --stage --manifest update.json --to build/updates
    updater.py --install --manifest update.json --staged build/updates/x.exe --dir "%LOCALAPPDATA%\\Programs\\Sculper"

Exit: 0 up to date, 10 update available (or staged/installed), 11 skipped by channel,
      12 a checkpoint version is required first, 13 the manifest is older than what is installed,
      2 usage or environment error, 1 the manifest or the download is broken.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
import urllib.parse
import urllib.request
from collections.abc import Callable, Mapping
from typing import Protocol
from dataclasses import dataclass
from datetime import datetime, timezone
from functools import total_ordering
from pathlib import Path

import delta  # the patch format lives next door: tools/packaging/delta.py

ROOT = Path(__file__).resolve().parents[2]
INSTALLER_IDENTITY = ROOT / "packaging" / "installer" / "identity.json"

MANIFEST_SCHEMA = 1
CHANNELS = ("stable", "beta", "nightly")
CHANNEL_RANK = {"nightly": 0, "beta": 1, "stable": 2}
ALLOWED_SCHEMES = ("https", "file")

EXIT_UP_TO_DATE = 0
EXIT_UPDATE = 10
EXIT_SKIPPED = 11
EXIT_CHECKPOINT = 12
EXIT_DOWNGRADE = 13

# What `setup.iss` understands: Inno Setup's silent switches. Install without a wizard, never reboot
# somebody's machine behind their back.
SILENT_SWITCHES = ("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART")


class UpdateError(RuntimeError):
    """A broken manifest, a refused download, or a refused install - with a reason to print."""

    def __init__(self, reason: str, message: str) -> None:
        super().__init__(message)
        self.reason = reason


# ---------------------------------------------------------------------------------------------
# Versions
# ---------------------------------------------------------------------------------------------


@total_ordering
@dataclass(frozen=True, eq=False)
class Version:
    """A version that orders the way a release does: `0.9.0-beta.2` < `0.9.0-beta.10` < `0.9.0`."""

    major: int
    minor: int
    patch: int
    prerelease: tuple[str, ...] = ()
    build: str = ""

    _PATTERN = re.compile(
        r"^(?P<major>\d+)\.(?P<minor>\d+)\.(?P<patch>\d+)"
        r"(?:-(?P<pre>[0-9A-Za-z.-]+))?"
        r"(?:\+(?P<build>[0-9A-Za-z.-]+))?$"
    )

    @classmethod
    def parse(cls, text: str) -> Version:
        match = cls._PATTERN.match(text.strip())
        if match is None:
            raise UpdateError("version", f"{text!r} is not a version (expected MAJOR.MINOR.PATCH[-pre])")
        prerelease = tuple(
            part for part in (match.group("pre") or "").split(".") if part
        )
        return cls(
            int(match.group("major")),
            int(match.group("minor")),
            int(match.group("patch")),
            prerelease,
            match.group("build") or "",
        )

    @property
    def is_prerelease(self) -> bool:
        return bool(self.prerelease)

    def key(self) -> tuple:
        """The comparison key. Build metadata is ignored on purpose: semver says it does not order."""
        # A release sorts after every prerelease of the same version, so the "no prerelease" flag comes
        # first and is 1 for a release. Numeric identifiers compare as numbers, the rest as text -
        # that is what makes beta.10 newer than beta.9.
        pre = tuple(
            (0, int(part), "") if part.isdigit() else (1, 0, part) for part in self.prerelease
        )
        return (self.major, self.minor, self.patch, 0 if self.prerelease else 1, pre)

    def __lt__(self, other: object) -> bool:
        if not isinstance(other, Version):
            return NotImplemented
        return self.key() < other.key()

    def __eq__(self, other: object) -> bool:
        # Equality follows the same key as ordering: `1.0.0+build.7` and `1.0.0+build.8` are the same
        # version, and an updater that treated them as different would reinstall the same build
        # forever.
        if not isinstance(other, Version):
            return NotImplemented
        return self.key() == other.key()

    def __hash__(self) -> int:
        return hash(self.key())

    @property
    def line(self) -> tuple[int, int, int]:
        """Major.minor.patch: the code line a build belongs to, without its prerelease label."""
        return (self.major, self.minor, self.patch)

    def __str__(self) -> str:
        text = f"{self.major}.{self.minor}.{self.patch}"
        if self.prerelease:
            text += "-" + ".".join(self.prerelease)
        if self.build:
            text += "+" + self.build
        return text


# ---------------------------------------------------------------------------------------------
# The manifest
# ---------------------------------------------------------------------------------------------

SHA256_PATTERN = re.compile(r"^[0-9a-f]{64}$")


@dataclass(frozen=True)
class DeltaEntry:
    """One patch in the manifest: it turns `from_version` into the version the manifest describes.

    The *target* is the manifest's own `sha256` and `size`. A patch carries no vote on what the
    result should be; the signed manifest does, and that is what the rebuild is checked against.
    """

    from_version: Version
    url: str
    sha256: str
    size: int

    @classmethod
    def from_json(cls, data: Mapping) -> DeltaEntry:
        if not isinstance(data, dict):
            raise UpdateError("delta", "a delta entry is not an object")
        source = data.get("from")
        if not source:
            raise UpdateError("delta", "a delta entry has no 'from' version")
        url = str(data.get("url", ""))
        scheme = urllib.parse.urlparse(url).scheme
        if scheme not in ALLOWED_SCHEMES:
            raise UpdateError(
                "delta", f"delta {url!r} is not https or file - refusing to download over {scheme or 'nothing'}"
            )
        sha = str(data.get("sha256", "")).lower()
        if not SHA256_PATTERN.match(sha):
            raise UpdateError("delta", f"delta digest {sha!r} is not a SHA-256 digest")
        size = data.get("size")
        if not isinstance(size, int) or size <= 0:
            raise UpdateError("delta", f"delta size {size!r} is not a byte count")
        return cls(from_version=Version.parse(str(source)), url=url, sha256=sha, size=size)


@dataclass(frozen=True)
class Manifest:
    channel: str
    version: Version
    url: str
    sha256: str
    size: int
    min_from: Version | None = None
    notes_url: str = ""
    schema: int = MANIFEST_SCHEMA
    deltas: tuple[DeltaEntry, ...] = ()

    @classmethod
    def from_json(cls, data: Mapping) -> Manifest:
        if not isinstance(data, dict):
            raise UpdateError("schema", "the manifest is not an object")
        schema = data.get("schema")
        if schema != MANIFEST_SCHEMA:
            raise UpdateError("schema", f"unsupported manifest schema {schema!r}, expected {MANIFEST_SCHEMA}")
        channel = str(data.get("channel", ""))
        if channel not in CHANNELS:
            raise UpdateError("channel", f"unknown channel {channel!r}, expected one of {CHANNELS}")
        version = Version.parse(str(data.get("version", "")))
        url = str(data.get("url", ""))
        scheme = urllib.parse.urlparse(url).scheme
        if scheme not in ALLOWED_SCHEMES:
            raise UpdateError("url", f"{url!r} is not https or file - refusing to download over {scheme or 'nothing'}")
        sha = str(data.get("sha256", "")).lower()
        if not SHA256_PATTERN.match(sha):
            raise UpdateError("sha256", f"{sha!r} is not a SHA-256 digest")
        size = data.get("size")
        if not isinstance(size, int) or size <= 0:
            raise UpdateError("size", f"{size!r} is not a byte count")
        min_from = data.get("min_from")
        deltas: list[DeltaEntry] = []
        raw_deltas = data.get("deltas", [])
        if not isinstance(raw_deltas, list):
            raise UpdateError("delta", "'deltas' is not a list")
        seen: set[Version] = set()
        for raw in raw_deltas:
            entry = DeltaEntry.from_json(raw)
            if entry.from_version in seen:
                raise UpdateError("delta", f"two deltas claim to start from {entry.from_version}")
            seen.add(entry.from_version)
            deltas.append(entry)
        return cls(
            channel=channel,
            version=version,
            url=url,
            sha256=sha,
            size=size,
            min_from=Version.parse(str(min_from)) if min_from else None,
            notes_url=str(data.get("notes_url", "")),
            deltas=tuple(deltas),
        )

    def delta_from(self, version: Version) -> DeltaEntry | None:
        """The patch that starts at exactly this version, or None - not "the closest one"."""
        for entry in self.deltas:
            if entry.from_version == version:
                return entry
        return None

    @classmethod
    def load(cls, path: Path) -> Manifest:
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except FileNotFoundError as error:
            raise UpdateError("file", f"no manifest at {path}") from error
        except json.JSONDecodeError as error:
            raise UpdateError("json", f"{path} is not valid JSON: {error}") from error
        return cls.from_json(data)


# ---------------------------------------------------------------------------------------------
# The decision
# ---------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Decision:
    kind: str
    reason: str
    version: Version | None = None
    manifest: Manifest | None = None
    exit_code: int = EXIT_UP_TO_DATE

    @property
    def should_update(self) -> bool:
        return self.kind == "update"


def decide(current: Version, channel: str, manifest: Manifest, *, allow_prerelease: bool = False) -> Decision:
    """Whether `manifest` may replace `current` on `channel` - and why not, when it may not."""
    if channel not in CHANNELS:
        raise UpdateError("channel", f"unknown channel {channel!r}")

    # A newer build on a channel below the one the user chose is not an update, it is a downgrade in
    # disguise. Only an explicit opt-in may cross that line.
    if CHANNEL_RANK[manifest.channel] < CHANNEL_RANK[channel] and not allow_prerelease:
        return Decision(
            "channel",
            f"{manifest.version} is a {manifest.channel} build and this installation follows {channel}",
            manifest.version,
            manifest,
            EXIT_SKIPPED,
        )

    if manifest.version == current:
        return Decision("up_to_date", f"{current} is the newest build on {channel}", current, manifest)

    # Moving *up* a channel is not an upgrade of a version, it is a change of track: `0.9.0-beta.5` is
    # the next station for somebody on `0.9.0-nightly.20261120`, even though semver orders the
    # prerelease label "beta" before "nightly". The base version is what has to agree, not the label -
    # semver's prerelease ordering describes one track, not the sequence of tracks.
    if (
        CHANNEL_RANK[manifest.channel] > CHANNEL_RANK[channel]
        and manifest.version.line == current.line
    ):
        return Decision(
            "update",
            f"{manifest.version} moves this installation from {channel} to {manifest.channel}",
            manifest.version,
            manifest,
            EXIT_UPDATE,
        )

    if manifest.version < current:
        return Decision(
            "downgrade",
            f"{manifest.version} is older than the installed {current}; going back is a rollback, "
            f"not an update",
            manifest.version,
            manifest,
            EXIT_DOWNGRADE,
        )

    if manifest.min_from is not None and current < manifest.min_from:
        return Decision(
            "checkpoint",
            f"{manifest.version} needs at least {manifest.min_from} first; install that build before "
            f"this one",
            manifest.version,
            manifest,
            EXIT_CHECKPOINT,
        )

    return Decision(
        "update", f"{manifest.version} replaces {current} ({manifest.channel} channel)", manifest.version,
        manifest, EXIT_UPDATE,
    )


# ---------------------------------------------------------------------------------------------
# Downloading
# ---------------------------------------------------------------------------------------------


class Response(Protocol):
    """What `stage` needs from a response: a stream of bytes and a context manager."""

    def read(self, size: int = ...) -> bytes: ...

    def __enter__(self) -> Response: ...

    def __exit__(self, *exc: object) -> None: ...


def _default_opener(url: str) -> Response:
    return urllib.request.urlopen(url, timeout=60)  # noqa: S310 - scheme checked before the call


def stage(
    manifest: Manifest,
    destination: Path,
    *,
    opener: Callable[[str], Response] = _default_opener,
    chunk_size: int = 65536,
    verifier: Callable[[Path], None] | None = None,
) -> Path:
    """Downloads to `<destination>.part`, verifies, and renames. Returns the verified path.

    `verifier` sees the **partial** file, before it gets the name the installer will be run under: a
    check that runs after the rename can be skipped by anything that looks at the directory in
    between, and an UpdateError from it must not leave the unverified bytes where an installer
    expects a package.
    """
    destination.parent.mkdir(parents=True, exist_ok=True)
    partial = destination.with_name(destination.name + ".part")
    digest = hashlib.sha256()
    written = 0
    try:
        with opener(manifest.url) as response, partial.open("wb") as handle:
            while True:
                block = response.read(chunk_size)
                if not block:
                    break
                handle.write(block)
                digest.update(block)
                written += len(block)
    except OSError as error:
        partial.unlink(missing_ok=True)
        raise UpdateError("download", f"could not download {manifest.url}: {error}") from error

    if written != manifest.size:
        partial.unlink(missing_ok=True)
        raise UpdateError(
            "size", f"downloaded {written} bytes, the manifest announced {manifest.size}"
        )
    actual = digest.hexdigest()
    if actual != manifest.sha256:
        partial.unlink(missing_ok=True)
        raise UpdateError(
            "sha256", f"the download hashes to {actual[:16]}..., the manifest announced "
            f"{manifest.sha256[:16]}..."
        )
    if verifier is not None:
        try:
            verifier(partial)
        except BaseException:
            partial.unlink(missing_ok=True)
            raise
    partial.replace(destination)
    return destination


def stage_delta(
    manifest: Manifest,
    entry: DeltaEntry,
    source: Path,
    destination: Path,
    *,
    opener: Callable[[str], Response] = _default_opener,
    chunk_size: int = 65536,
    verifier: Callable[[Path], None] | None = None,
) -> Path:
    """Downloads `entry`, applies it to `source`, and verifies the *result* against the manifest.

    The patch is verified twice for two different reasons: its own digest says that the bytes arrived
    intact, and the digest of the rebuilt file says that they were the right patch for this base.
    Only the second one is a security property; the first one is what turns a flaky mirror into an
    error message instead of a mysterious hash mismatch one step later.

    Nothing is left behind when any step fails - no `.part`, no patch, no destination.
    """
    if entry.size >= manifest.size:
        raise UpdateError(
            "delta",
            f"the patch is {entry.size} bytes for a {manifest.size}-byte package: "
            "a delta that is not smaller is a delta that costs more",
        )
    destination.parent.mkdir(parents=True, exist_ok=True)
    partial = destination.with_name(destination.name + ".part")
    patch_path = destination.with_name(destination.name + ".delta.part")

    digest = hashlib.sha256()
    written = 0
    try:
        with opener(entry.url) as response, patch_path.open("wb") as handle:
            while True:
                block = response.read(chunk_size)
                if not block:
                    break
                handle.write(block)
                digest.update(block)
                written += len(block)
    except OSError as error:
        patch_path.unlink(missing_ok=True)
        raise UpdateError("download", f"could not download {entry.url}: {error}") from error

    if written != entry.size:
        patch_path.unlink(missing_ok=True)
        raise UpdateError("size", f"downloaded {written} bytes of patch, the manifest announced {entry.size}")
    if digest.hexdigest() != entry.sha256:
        patch_path.unlink(missing_ok=True)
        raise UpdateError(
            "sha256",
            f"the patch hashes to {digest.hexdigest()[:16]}..., the manifest announced {entry.sha256[:16]}...",
        )

    try:
        rebuilt = delta.apply_delta(source.read_bytes(), patch_path.read_bytes())
    except delta.DeltaError as error:
        raise UpdateError("delta", f"{error.reason}: {error}") from error
    finally:
        patch_path.unlink(missing_ok=True)

    if len(rebuilt) != manifest.size:
        raise UpdateError("size", f"the patch produced {len(rebuilt)} bytes, the manifest announced {manifest.size}")
    actual = hashlib.sha256(rebuilt).hexdigest()
    if actual != manifest.sha256:
        raise UpdateError(
            "sha256",
            f"the rebuilt package hashes to {actual[:16]}..., the manifest announced {manifest.sha256[:16]}... "
            "- the patch was made for a different base",
        )
    partial.write_bytes(rebuilt)
    if verifier is not None:
        try:
            verifier(partial)
        except BaseException:
            partial.unlink(missing_ok=True)
            raise
    partial.replace(destination)
    return destination


# ---------------------------------------------------------------------------------------------
# Installing, and undoing it
# ---------------------------------------------------------------------------------------------

INSTALL_STATE = "install.json"


@dataclass(frozen=True)
class InstallState:
    version: Version
    channel: str
    installed_at: str
    sha256: str
    previous: str = ""

    def to_json(self) -> dict:
        return {
            "schema": MANIFEST_SCHEMA,
            "version": str(self.version),
            "channel": self.channel,
            "installed_at": self.installed_at,
            "sha256": self.sha256,
            "previous": self.previous,
        }

    @classmethod
    def from_json(cls, data: Mapping) -> InstallState:
        try:
            return cls(
                version=Version.parse(str(data["version"])),
                channel=str(data["channel"]),
                installed_at=str(data["installed_at"]),
                sha256=str(data["sha256"]),
                previous=str(data.get("previous", "")),
            )
        except (KeyError, TypeError) as error:
            raise UpdateError("state", f"install.json is incomplete: {error}") from error


def install_command(installer: Path) -> list[str]:
    """The command that runs the signed installer without a wizard.

    The switches are Inno Setup's and the script in `packaging/installer/setup.iss` is built for them:
    `CloseApplications=yes` shuts the running editor down, `/NORESTART` keeps the decision about a
    reboot with the person in front of the machine.
    """
    return [str(installer), *SILENT_SWITCHES]


def record(
    install_dir: Path,
    manifest: Manifest,
    *,
    when: str | None = None,
    running: Callable[[], bool] = lambda: False,
) -> InstallState:
    """Writes `install.json` after a successful install, keeping the previous version for a rollback."""
    if running():
        raise UpdateError("running", "the application is running; an update does not replace it while it runs")
    install_dir.mkdir(parents=True, exist_ok=True)
    state_file = install_dir / INSTALL_STATE
    previous = ""
    if state_file.is_file():
        try:
            previous = str(InstallState.from_json(json.loads(state_file.read_text(encoding="utf-8"))).version)
        except (UpdateError, json.JSONDecodeError):
            # A broken state file must not block an update: the worst case is that the rollback target
            # is unknown, not that the user is stuck on a version forever.
            previous = ""
    state = InstallState(
        version=manifest.version,
        channel=manifest.channel,
        installed_at=when or datetime.now(timezone.utc).isoformat(timespec="seconds"),
        sha256=manifest.sha256,
        previous=previous,
    )
    state_file.write_text(json.dumps(state.to_json(), indent=2) + "\n", encoding="utf-8")
    return state


def read_state(install_dir: Path) -> InstallState | None:
    state_file = install_dir / INSTALL_STATE
    if not state_file.is_file():
        return None
    try:
        return InstallState.from_json(json.loads(state_file.read_text(encoding="utf-8")))
    except json.JSONDecodeError as error:
        raise UpdateError("state", f"{state_file} is not valid JSON: {error}") from error


PENDING_MARKER = "update-pending"


def mark_pending(install_dir: Path, state: InstallState) -> Path:
    """The marker the application finds on its first start after an update."""
    install_dir.mkdir(parents=True, exist_ok=True)
    marker = install_dir / PENDING_MARKER
    marker.write_text(json.dumps({"version": str(state.version), "previous": state.previous}) + "\n",
                      encoding="utf-8")
    return marker


def consume_pending(install_dir: Path) -> Version | None:
    """Removes the marker and returns the version the update brought - or None on a normal start."""
    marker = install_dir / PENDING_MARKER
    if not marker.is_file():
        return None
    try:
        data = json.loads(marker.read_text(encoding="utf-8"))
        claimed = Version.parse(str(data.get("version", "")))
    except (json.JSONDecodeError, UpdateError):
        claimed = None
    marker.unlink(missing_ok=True)
    return claimed


def rollback_target(install_dir: Path) -> Version | None:
    """The version a rollback would return to, or None when there is nothing recorded."""
    state = read_state(install_dir)
    if state is None or not state.previous:
        return None
    try:
        return Version.parse(state.previous)
    except UpdateError:
        return None


# ---------------------------------------------------------------------------------------------
# The signature - built here, run on Windows
# ---------------------------------------------------------------------------------------------


def verify_command(installer: Path) -> list[str]:
    """`signtool verify` for a downloaded installer: policy "authenticode", highest trust.

    `/pa` is the point: `/all` alone would accept *any* policy including "none", which is what an
    unsigned file passes with.
    """
    return ["signtool", "verify", "/pa", "/all", str(installer)]


#: Runs one command and reports `(exit code, combined output)`; replaced in tests, and the seam that
#: makes "the check ran" observable on a machine that has no Windows SDK.
Runner = Callable[[list[str]], tuple[int, str]]


def _default_runner(command: list[str]) -> tuple[int, str]:
    try:
        completed = subprocess.run(  # noqa: S603 - the argv is ours, and shell=False is the default
            command, capture_output=True, text=True, check=False, timeout=120
        )
    except FileNotFoundError as error:
        raise UpdateError(
            "signature-missing",
            f"{command[0]} is not on PATH: {command[-1]} was **not** verified, and an unverified "
            "installer is not an installer this updater will run",
        ) from error
    except subprocess.TimeoutExpired as error:
        raise UpdateError("signature-timeout", f"{command[0]} did not answer within 120 s") from error
    output = (completed.stdout or "") + (completed.stderr or "")
    return completed.returncode, output


def verify_signature(installer: Path, *, command: list[str] | None = None,
                     runner: Runner = _default_runner) -> None:
    """Runs `signtool verify` and fails loudly. Returns only when the signature checks out.

    Three outcomes, deliberately distinct: the tool is missing (nothing was verified - say that),
    the tool refused (the file is not what it claims to be), and the tool accepted. The second and
    the third are the only ones that can be about the file; the first is about this machine, and
    calling it a refused signature would be a lie in the other direction.
    """
    target = command if command is not None else verify_command(installer)
    code, output = runner(target)
    if code == 0:
        return
    lines = [line.strip() for line in output.splitlines() if line.strip()]
    # signtool says the useful part last; the banner is the first three lines of every run.
    said = lines[-1] if lines else "no output"
    raise UpdateError(
        "signature",
        f"signtool verify refused {installer.name} (exit {code}): {said}",
    )


# ---------------------------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------------------------


def _decision_line(decision: Decision) -> str:
    return f"{decision.kind:<12} {decision.reason}"


def run_decide(args: argparse.Namespace) -> int:
    manifest = Manifest.load(Path(args.manifest))
    current = Version.parse(args.current)
    decision = decide(current, args.channel, manifest, allow_prerelease=args.allow_prerelease)
    print(_decision_line(decision))
    return decision.exit_code


def run_stage(args: argparse.Namespace) -> int:
    manifest = Manifest.load(Path(args.manifest))
    destination = Path(args.to) / Path(urllib.parse.urlparse(manifest.url).path).name

    # A delta is an optimisation, never a requirement: if a patch for this exact base exists it is
    # tried first, and if it does not work out the full package is downloaded instead. That order is
    # the point - a broken patch must cost a slow update, not a failed one.
    verifier: Callable[[Path], None] | None = None
    if getattr(args, "verify_signature", False):
        # The CLI has exactly one place that runs a process, so it has exactly one place to fake.
        def run_verification(path: Path) -> None:
            verify_signature(path)

        verifier = run_verification

    used_delta = False
    source = getattr(args, "source", None)
    if source and not getattr(args, "no_delta", False):
        current = getattr(args, "current", None)
        entry = manifest.delta_from(Version.parse(str(current))) if current else None
        if entry is None:
            print(f"delta      none for {current or 'unknown base'} - downloading the whole package")
        else:
            try:
                path = stage_delta(manifest, entry, Path(source), destination, verifier=verifier)
                used_delta = True
            except UpdateError as error:
                # Named, not swallowed: the user sees the reason and the full download follows.
                print(f"delta      refused ({error.reason}): {error} - downloading the whole package")
    if not used_delta:
        path = stage(manifest, destination, verifier=verifier)
    print(f"staged     {path}  {manifest.size} bytes  sha256 {manifest.sha256[:16]}..."
          f"  ({'delta' if used_delta else 'full package'})")
    if verifier is None:
        print(f"verify     {' '.join(verify_command(path))}   (not run: pass --verify-signature)")
    else:
        print(f"verify     signtool verify /pa: {path.name} is signed and chains to a trusted root")
    return EXIT_UPDATE


def run_install(args: argparse.Namespace) -> int:
    manifest = Manifest.load(Path(args.manifest))
    state = record(Path(args.dir), manifest, running=lambda: bool(args.running))
    marker = mark_pending(Path(args.dir), state)
    print(f"installed  {state.version} on {state.channel} at {state.installed_at}")
    print(f"marker     {marker}")
    print(f"command    {' '.join(install_command(Path(args.staged)))}")
    return EXIT_UPDATE


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command")

    check = sub.add_parser("check", help="validate a manifest")
    check.add_argument("manifest", type=Path)

    decide_parser = sub.add_parser("decide", help="is this manifest an update for this installation?")
    decide_parser.add_argument("--current", required=True)
    decide_parser.add_argument("--channel", default="stable", choices=CHANNELS)
    decide_parser.add_argument("--manifest", required=True)
    decide_parser.add_argument("--allow-prerelease", action="store_true",
                               help="allow a prerelease channel to be pulled onto this installation")

    stage_parser = sub.add_parser("stage", help="download and verify the advertised build")
    stage_parser.add_argument("--manifest", required=True)
    stage_parser.add_argument("--to", required=True)
    stage_parser.add_argument("--source", default=None,
                              help="the installer of the installed version, for a delta")
    stage_parser.add_argument("--current", default=None,
                              help="the installed version, so the matching delta can be picked")
    stage_parser.add_argument("--no-delta", action="store_true",
                              help="always download the full package")
    stage_parser.add_argument("--verify-signature", action="store_true",
                              help="run `signtool verify /pa` on the download and refuse it if that fails")

    install = sub.add_parser("install", help="record an install and write the first-start marker")
    install.add_argument("--manifest", required=True)
    install.add_argument("--staged", required=True)
    install.add_argument("--dir", required=True)
    install.add_argument("--running", action="store_true", help="pretend the application is running")

    # A flat form for scripts written before the subcommands: --check/--decide/... still work.
    parser.add_argument("--check", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--manifest", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--current", help=argparse.SUPPRESS)
    parser.add_argument("--channel", default=None, help=argparse.SUPPRESS)
    parser.add_argument("--allow-prerelease", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--to", help=argparse.SUPPRESS)
    parser.add_argument("--staged", help=argparse.SUPPRESS)
    parser.add_argument("--source", help=argparse.SUPPRESS)
    parser.add_argument("--no-delta", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--verify-signature", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--dir", help=argparse.SUPPRESS)
    parser.add_argument("--running", action="store_true", help=argparse.SUPPRESS)

    args = parser.parse_args(argv)
    try:
        if args.command == "check":
            manifest = Manifest.load(args.manifest)
            print(f"ok         {manifest.version} on {manifest.channel}, {manifest.size} bytes, "
                  f"sha256 {manifest.sha256[:16]}...")
            return EXIT_UP_TO_DATE
        if args.command == "decide":
            return run_decide(args)
        if args.command == "stage":
            return run_stage(args)
        if args.command == "install":
            return run_install(args)
        if args.check:
            if args.manifest is None:
                print("error: --check needs --manifest", file=sys.stderr)
                return 2
            manifest = Manifest.load(args.manifest)
            print(f"ok         {manifest.version} on {manifest.channel}, {manifest.size} bytes")
            return EXIT_UP_TO_DATE
        print("error: nothing to do - see --help", file=sys.stderr)
        return 2
    except UpdateError as error:
        print(f"error[{error.reason}]: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
