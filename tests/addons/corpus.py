#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The add-on corpus: data model, validation, and the cache that feeds it.

Sculper 0.x claims that the add-ons people already have keep working. That claim is
either measured or it is marketing, so it is measured here: forty real add-ons, pinned,
loaded in a real `bpy` of the version this project tracks.

Two kinds of entry:

  bundled      Ships inside the `bpy==5.2.5` wheel (`scripts/addons_core`). Nothing to
               download, so this class runs everywhere - including the CI job, which has
               no network budget for forty tarballs.

  third-party  A GitHub repository pinned to one commit, downloaded as a tarball whose
               sha256 is recorded. A pin that is only a branch name is not a pin: the
               corpus would silently change while the corpus file stayed identical.

Every entry declares the outcome it is *expected* to have:

  registers       enable() and disable() both succeed
  partial         the add-on loads, but something inside enable()/disable() raises
                  (documented reason - it is a defect, and a defect that is written
                  down is worth more than one that is silently tolerated)
  known-failure   that commit does not load at all on this Blender version (reason required)

`run.py` compares the measured class with the declared one and fails on any difference.
A corpus that only ever says "green" measures nothing; a corpus where red is declared,
justified and *stable* measures the contract, including what is not there yet.
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import tarfile
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path

EXPECTATIONS = ("registers", "partial", "known-failure")
KINDS = ("bundled", "third-party")
SCHEMA = 1

#: A corpus of fewer add-ons than this does not exercise enough API surface to mean
#: anything, and "40 Add-ons" is what the roadmap promises.
MIN_ENTRIES = 40

#: An add-on without a declared licence is one we cannot reason about, and the legal gate
#: exists precisely to stop that kind of ambiguity from entering the repository.
UNLICENSED = ("", "none", "NOASSERTION", "unknown")

REPO_ROOT = Path(__file__).resolve().parents[2]


class CorpusError(Exception):
    """The corpus file is not usable. Never raised for a *measured* difference."""


@dataclass
class Addon:
    slug: str
    name: str
    kind: str
    package: str
    license: str
    exercises: list[str]
    expect: str
    reason: str = ""
    path: str = ""
    repo: str = ""
    commit: str = ""
    package_path: str = ""
    root_layout: bool = False
    sha256: str = ""
    note: str = ""

    @property
    def is_bundled(self) -> bool:
        return self.kind == "bundled"


@dataclass
class Corpus:
    blender: str
    addons: list[Addon] = field(default_factory=list)

    def by_slug(self, slug: str) -> Addon:
        for addon in self.addons:
            if addon.slug == slug:
                return addon
        raise KeyError(slug)

    @property
    def bundled(self) -> list[Addon]:
        return [a for a in self.addons if a.is_bundled]

    @property
    def third_party(self) -> list[Addon]:
        return [a for a in self.addons if not a.is_bundled]


def load(path: str | os.PathLike) -> Corpus:
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    if data.get("schema") != SCHEMA:
        raise CorpusError(f"schema {data.get('schema')!r}, expected {SCHEMA}")
    addons = [Addon(**{k: v for k, v in entry.items() if k in Addon.__dataclass_fields__})
              for entry in data["addons"]]
    return Corpus(blender=data["blender"], addons=addons)


def validate(corpus: Corpus, minimum: int = MIN_ENTRIES) -> list[str]:
    """Everything that makes the corpus unusable as *evidence*, as a list of sentences.

    `minimum` is a parameter so that the tests can reason about three entries without
    pretending to be a corpus - the point of the rule is the committed file, not synthetics.
    """
    problems: list[str] = []
    if len(corpus.addons) < minimum:
        problems.append(f"{len(corpus.addons)} add-ons, the corpus promises at least {minimum}")

    seen: set[str] = set()
    for addon in corpus.addons:
        where = addon.slug or "<unnamed>"
        if not addon.slug:
            problems.append(f"{where}: empty slug")
        if addon.slug in seen:
            problems.append(f"{where}: duplicate slug")
        seen.add(addon.slug)

        if addon.kind not in KINDS:
            problems.append(f"{where}: kind {addon.kind!r} is not one of {', '.join(KINDS)}")
        if addon.expect not in EXPECTATIONS:
            problems.append(f"{where}: expect {addon.expect!r} is not one of {', '.join(EXPECTATIONS)}")
        if addon.expect != "registers" and not addon.reason.strip():
            problems.append(f"{where}: '{addon.expect}' needs a reason - a red test without one is a skip")
        if addon.license.strip() in UNLICENSED:
            problems.append(f"{where}: licence {addon.license!r} is not declared")
        if not addon.exercises:
            problems.append(f"{where}: names no API surface it exercises")
        if not addon.package:
            problems.append(f"{where}: names no importable package")

        if addon.is_bundled:
            if addon.repo or addon.commit:
                problems.append(f"{where}: bundled add-ons have no repository")
            if not addon.path:
                problems.append(f"{where}: bundled add-on without a path inside the wheel")
        else:
            if "/" not in addon.repo:
                problems.append(f"{where}: third-party entry without 'owner/repo'")
            if len(addon.commit) != 40 or any(c not in "0123456789abcdef" for c in addon.commit):
                problems.append(f"{where}: commit {addon.commit!r} is not a full 40-character sha")
            if len(addon.sha256) != 64:
                problems.append(f"{where}: sha256 of the tarball is not recorded")
            if not addon.package_path and not addon.root_layout:
                problems.append(f"{where}: no package_path inside the tarball")
            if not addon.package.isidentifier():
                problems.append(f"{where}: package {addon.package!r} is not a Python identifier")
    return problems


def cache_root() -> Path:
    """Tarballs and unpacked packages live outside Git: they are inputs, not artifacts."""
    return Path(os.environ.get("SCULPER_ADDON_CACHE", REPO_ROOT / ".cache" / "addons"))


def tarball_path(addon: Addon) -> Path:
    return cache_root() / "tarballs" / f"{addon.slug}-{addon.commit[:12]}.tar.gz"


def package_dir(addon: Addon) -> Path:
    """Where the add-on directory ends up: the cache mirrors the chain from the tarball
    root, because `src/screencast_keys` and `screencast_keys` are different imports."""
    return cache_root() / "packages" / addon.slug / (addon.package_path.strip("/")
                                                    or addon.package)


def package_prefix(addon: Addon, root: str) -> str:
    """The tree inside the tarball that becomes the package.

    `root_layout` is the common case that is easiest to get wrong: many repositories *are*
    the add-on, so `__init__.py` sits next to `README.md` in the tarball root. Copying
    "everything except the top directory" instead of "the top directory's contents" is
    how you end up importing the repository's CI workflow.
    """
    if addon.root_layout:
        return root
    chain = addon.package_path.strip("/")
    return f"{root}/{chain}" if chain else root


def tarball_url(addon: Addon) -> str:
    return f"https://codeload.github.com/{addon.repo}/tar.gz/{addon.commit}"


def file_sha256(path: str | os.PathLike) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def download(addon: Addon, timeout: float = 120.0) -> Path:
    """Fetch the pinned tarball. Writes to `.part` first so a cut connection cannot be
    mistaken for a complete download - which would then fail the sha256 check with a
    confusing message instead of saying what happened."""
    target = tarball_path(addon)
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_suffix(".part")
    with urllib.request.urlopen(tarball_url(addon), timeout=timeout) as response:
        partial.write_bytes(response.read())
    os.replace(partial, target)
    return target


def ensure_tarball(addon: Addon, allow_download: bool = True) -> Path:
    """Return the local tarball, verifying the recorded sha256 every time.

    The verification is unconditional on purpose: a cached file is exactly the thing that
    drifts between two runs of the same gate.
    """
    path = tarball_path(addon)
    if not path.exists():
        if not allow_download:
            raise CorpusError(f"{addon.slug}: no cached tarball and downloads are disabled")
        download(addon)
    actual = file_sha256(path)
    if actual != addon.sha256:
        raise CorpusError(f"{addon.slug}: tarball sha256 {actual[:12]}… does not match the pin "
                          f"{addon.sha256[:12]}…")
    return path


def _tarball_root(tarball: Path) -> str:
    with tarfile.open(tarball) as archive:
        for member in archive.getmembers():
            if member.isdir():
                return member.name.split("/")[0]
    raise CorpusError(f"{tarball.name}: no directory root")


def extract(addon: Addon, allow_download: bool = True) -> Path:
    """Unpack the pinned package directory into the cache and return its path."""
    target = package_dir(addon)
    if target.exists() and any(target.iterdir()):
        return target
    tarball = ensure_tarball(addon, allow_download=allow_download)
    root = _tarball_root(tarball)
    member = package_prefix(addon, root)
    target.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tarball) as archive:
        members = [m for m in archive.getmembers()
                   if m.name == member or m.name.startswith(member + "/")]
        if not members:
            raise CorpusError(f"{addon.slug}: {addon.package_path} is not in {tarball.name}")
        # Copy through a file object: the tar was produced by GitHub, and joining paths
        # from an archive is the classic way to write outside the target directory.
        for item in members:
            relative = item.name[len(member):].lstrip("/")
            destination = target / relative if relative else target
            if item.isdir():
                destination.mkdir(parents=True, exist_ok=True)
                continue
            source = archive.extractfile(item)
            if source is None:
                continue
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(source.read())
    return target


def install(source: Path, package: str, scripts_dir: Path) -> Path:
    """Put the add-on where Blender looks for it: `<scripts>/addons/<package>`.

    Copying instead of pointing `sys.path` at the cache is what makes `addon_utils`
    recognise the add-on, and recognition is what creates the preference entry that a lot
    of add-ons write to during registration.
    """
    target = Path(scripts_dir) / "addons" / package
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(source, target)
    return target


def bundled_dir(addon: Addon, scripts_dir: str | os.PathLike) -> Path:
    """Resolve a bundled add-on inside the bpy wheel's scripts directory."""
    return Path(scripts_dir) / addon.path


def summary(corpus: Corpus) -> dict[str, int]:
    counts: dict[str, int] = {}
    for addon in corpus.addons:
        counts[addon.expect] = counts.get(addon.expect, 0) + 1
    counts["bundled"] = len(corpus.bundled)
    counts["third-party"] = len(corpus.third_party)
    return counts
