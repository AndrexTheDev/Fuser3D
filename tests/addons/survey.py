#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Curation tool: propose corpus entries from a list of repositories.

Not part of any gate. `corpus.json` is a *hand-maintained* file precisely because an
automatically refreshed corpus is not a pinned one - this script only does the part that
is mechanical: resolve the tip commit of a repository, download that commit, find the
packages that look like add-ons, measure them, and print a proposal.

    python3 tests/addons/survey.py nutti/Screencast-Keys Radivarig/UvSquares

The proposal lists, per repository, the packages found and the measured class. What
lands in the corpus is then chosen by hand: coverage of API surface first, stars second,
and nothing whose licence is undeclared.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus as corpus_mod  # noqa: E402
import run as run_mod  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
HARNESS = Path(__file__).resolve().parent / "harness.py"
MANIFEST = "blender_manifest.toml"


def gh(path: str) -> dict | None:
    completed = subprocess.run(["gh", "api", path], capture_output=True, text=True, check=False)
    if completed.returncode != 0:
        return None
    return json.loads(completed.stdout)


def find_packages(tarball: Path) -> tuple[str, list[dict]]:
    """Directories that declare themselves as an add-on, as `{"package", "chain"}`.

    An add-on declares itself either with a top-level `bl_info` (legacy, still what
    everything on the internet ships) or with a `blender_manifest.toml` (4.2+). Neither
    is at a predictable depth: `repo/`, `repo/src/pkg/`, `repo/blender/pkg/` all exist.

    The chain is resolved by walking *up* while the parent still has an `__init__.py`:
    for `btools/building/balcony` that stops at `btools`, which is the thing you import.
    Without this, `building_tools` looks like eleven add-ons and every one of them fails
    with "No module named 'btools/building/balcony'" - a false negative that says more
    about the survey than about the add-on.
    """
    root = ""
    files: set[str] = set()
    declared: set[str] = set()
    with tarfile.open(tarball) as archive:
        for member in archive.getmembers():
            if not root and "/" in member.name:
                root = member.name.split("/")[0]
            if not member.isfile():
                continue
            files.add(member.name)
            if member.name.endswith("/" + MANIFEST):
                declared.add(member.name[: -len("/" + MANIFEST)])
                continue
            if not member.name.endswith("/__init__.py"):
                continue
            handle = archive.extractfile(member)
            if handle is None:
                continue
            text = handle.read().decode("utf-8", "replace")
            if re.search(r"^bl_info\s*=", text, re.M):
                declared.add(member.name[: -len("/__init__.py")])

    packages: list[dict] = []
    seen: set[str] = set()
    for directory in sorted(declared):
        chain = directory[len(root):].lstrip("/")
        # walk up while the parent is still a package
        while "/" in chain:
            parent = chain.rsplit("/", 1)[0]
            if f"{root}/{parent}/__init__.py" in files:
                chain = parent
            else:
                break
        if chain in seen:
            continue
        seen.add(chain)
        name = chain.rsplit("/", 1)[-1] if chain else root.rsplit("-", 1)[0]
        packages.append({
            "package": name,
            "chain": chain,
            "package_root": chain.rsplit("/", 1)[0] if "/" in chain else "",
            "root_layout": not chain,
        })
    return root, packages


def proposal(repo: str) -> dict:
    meta = gh(f"repos/{repo}")
    if not meta:
        return {"repo": repo, "error": "not found"}
    branch = meta.get("default_branch") or "main"
    commit = gh(f"repos/{repo}/commits/{branch}")
    if not commit:
        return {"repo": repo, "error": f"no commit on {branch}"}
    sha = commit["sha"]
    slug = repo.split("/")[1].lower().replace("_", "-")
    license_id = (meta.get("license") or {}).get("spdx_id") or "none"

    tarball = corpus_mod.cache_root() / "survey" / f"{slug}-{sha[:12]}.tar.gz"
    if not tarball.exists():
        tarball.parent.mkdir(parents=True, exist_ok=True)
        source = f"https://codeload.github.com/{repo}/tar.gz/{sha}"
        completed = subprocess.run(["curl", "-sSL", "--max-time", "180", "-o", str(tarball), source],
                                   capture_output=True, text=True, check=False)
        if completed.returncode != 0 or not tarball.exists():
            return {"repo": repo, "error": "download failed"}

    root, packages = find_packages(tarball)
    entry = {
        "repo": repo,
        "slug": slug,
        "branch": branch,
        "commit": sha,
        "license": license_id,
        "stars": meta.get("stargazers_count"),
        "pushed_at": meta.get("pushed_at"),
        "bytes": tarball.stat().st_size,
        "sha256": hashlib.sha256(tarball.read_bytes()).hexdigest(),
        "root": root,
        "packages": [],
    }
    environment = run_mod.blender_environment()
    python = os.environ.get("SCULPER_BLENDER_PYTHON",
                            str(REPO_ROOT / ".toolchain" / "python313" / "bin" / "python3.13"))
    for package in packages:
        with tempfile.TemporaryDirectory() as work:
            with tarfile.open(tarball) as archive:
                prefix = f"{root}/{package['chain']}" if package["chain"] else root
                for member in archive.getmembers():
                    if member.name != prefix and not member.name.startswith(prefix + "/"):
                        continue
                    relative = member.name[len(prefix):].lstrip("/")
                    destination = Path(work) / package["chain"] / relative \
                        if package["chain"] else Path(work) / package["package"] / relative
                    if member.isdir():
                        destination.mkdir(parents=True, exist_ok=True)
                        continue
                    handle = archive.extractfile(member)
                    if handle is None:
                        continue
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(handle.read())
            source = Path(work) / package["chain"] if package["chain"] \
                else Path(work) / package["package"]
            scripts = Path(work) / "scripts"
            corpus_mod.install(source, package["package"], scripts)
            spec = {"slug": f"{slug}/{package['package']}", "package": package["package"],
                    "scripts_dir": str(scripts)}
            measured = run_mod.run_one(python, HARNESS, spec, environment, 180.0)
        entry["packages"].append({
            "package": package["package"],
            "chain": package["chain"],
            "package_root": package["package_root"],
            "class": measured.get("class") or measured.get("error", {}).get("type", "?"),
            "error": (measured.get("error") or {}).get("message", "")[:160],
        })
    return entry


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2
    proposals = [proposal(repo) for repo in argv]
    print(json.dumps(proposals, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
