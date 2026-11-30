#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""M1 build bootstrap for Sculper.

Replaces "install Subversion, run make update, hope" with three explicit steps:

    bootstrap.py --check-env        what is installed, what is missing, what is too old
    bootstrap.py --write-presets    emit CMakePresets.json from brand + upstream lock
    bootstrap.py --plan-deps        show the pinned third-party download plan
    bootstrap.py --verify-deps DIR  verify downloaded archives against their sha256

Guiding rules:

* **Nothing is fetched silently.** Dependencies carry a sha256 in
  tools/build/deps.lock.json; entries without a hash are reported as UNPINNED and
  `--verify-deps --strict` fails. A build system that downloads unverified code is a
  supply-chain hole, not a convenience.
* **No Subversion.** The upstream libraries live in a pinned, hash-verified mirror.
* **Names come from brand/brand.json**, never from literals in this file, so a future
  rename stays a one-file change.

Exit codes: 0 ok, 1 check failed, 2 usage/config error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

DEFAULT_BRAND = Path("brand/brand.json")
DEFAULT_LOCK = Path("tools/build/upstream.lock.json")
DEFAULT_DEPS = Path("tools/build/deps.lock.json")
DEFAULT_PRESETS = Path("CMakePresets.json")

VERSION_RE = re.compile(r"(\d+)(?:\.(\d+))?(?:\.(\d+))?")


class BootstrapError(Exception):
    """Missing/invalid configuration."""


# --------------------------------------------------------------------------- #
# Tooling checks
# --------------------------------------------------------------------------- #

@dataclass
class ToolRequirement:
    name: str
    min_version: tuple[int, ...] | None = None
    required: bool = True
    hint: str = ""


REQUIREMENTS: list[ToolRequirement] = [
    ToolRequirement("git", (2, 30), True, "install Git for Windows"),
    ToolRequirement("cmake", (3, 28), True, "install CMake >= 3.28 (bundled with VS 2022)"),
    ToolRequirement("ninja", None, True, "install Ninja or use the VS-bundled copy"),
    ToolRequirement("python", (3, 11), True, "install Python 3.11+ (used by tools/ and bpy)"),
    ToolRequirement("cl", None, False, "run inside a 'x64 Native Tools' prompt for MSVC"),
    ToolRequirement("clang-format", (16,), False, "pip install clang-format (style gate)"),
    ToolRequirement("ccache", None, False, "optional: sccache also works"),
]


def run_version(cmd: list[str]) -> str | None:
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=15)
    except (OSError, subprocess.SubprocessError):
        return None
    if out.returncode != 0:
        return None
    text = (out.stdout or out.stderr).splitlines()
    return text[0].strip() if text else ""


def detect(tool: str) -> tuple[bool, str]:
    candidates = {
        "python": ["python3", "--version"],
        "cl": ["cl"],
        "ccache": ["ccache", "--version"],
    }
    cmd = candidates.get(tool, [tool, "--version"])
    version = run_version(cmd)
    if version is None:
        return False, ""
    return True, version


def version_tuple(text: str) -> tuple[int, ...]:
    match = VERSION_RE.search(text)
    if not match:
        return ()
    return tuple(int(g) for g in match.groups() if g is not None)


def cmd_check_env(*, allow_missing: bool) -> int:
    print(f"{'tool':<14}{'status':<12}{'found':<34}{'required':<12}hint")
    print("-" * 104)
    failures = 0
    for req in REQUIREMENTS:
        found, version = detect(req.name)
        needed = ".".join(str(p) for p in req.min_version) if req.min_version else "-"
        if not found:
            status = "MISSING" if req.required else "optional"
            if req.required:
                failures += 1
        elif req.min_version and version_tuple(version) < req.min_version:
            status = "TOO OLD"
            if req.required:
                failures += 1
        else:
            status = "ok" if req.required else "ok (opt)"
        print(f"{req.name:<14}{status:<12}{(version or '-')[:33]:<34}{needed:<12}{req.hint}")
    print()
    if failures and not allow_missing:
        print(f"{failures} required tool(s) missing or outdated", file=sys.stderr)
        return 1
    if failures:
        print(f"{failures} required tool(s) missing or outdated (allowed by flag)")
        return 0
    print("environment complete")
    return 0


# --------------------------------------------------------------------------- #
# Upstream lock
# --------------------------------------------------------------------------- #

def load_json(path: Path, what: str) -> dict:
    try:
        return json.loads(path.read_text())
    except (OSError, json.JSONDecodeError) as exc:
        raise BootstrapError(f"cannot read {what} ({path}): {exc}") from exc


def cmd_upstream(*, lock: dict, vendor_dir: Path) -> int:
    up = lock.get("upstream", {})
    print(f"upstream repo : {up.get('repo', '?')}")
    print(f"pinned tag    : {up.get('tag', '?')}")
    print(f"pinned commit : {up.get('commit', '?')}")
    print(f"license       : {up.get('license', '?')}")
    print(f"vendor dir    : {vendor_dir} ({'present' if vendor_dir.exists() else 'MISSING'})")
    print()
    print("next steps:")
    for step in up.get("bootstrap_steps", []):
        print(f"  - {step}")
    return 0


def build_presets(brand: dict, lock: dict) -> dict:
    identity = brand["identity"]
    product = identity["product_name"]
    build_type_flags = {
        "Release": {"CMAKE_BUILD_TYPE": "Release", "WITH_SCULPER_TRACY": "ON"},
        "RelWithDebInfo": {"CMAKE_BUILD_TYPE": "RelWithDebInfo", "WITH_SCULPER_TRACY": "ON"},
        "Debug": {"CMAKE_BUILD_TYPE": "Debug", "WITH_SCULPER_TRACY": "OFF"},
    }
    upstream = lock.get("upstream", {})

    common = {
        "CMAKE_C_COMPILER": "cl",
        "CMAKE_CXX_COMPILER": "cl",
        "CMAKE_INSTALL_PREFIX": "${sourceDir}/dist/win64",
        "WITH_PYTHON_INSTALL": "ON",
        "WITH_OPENGL_BACKEND": "ON",
        "WITH_VULKAN_BACKEND": "ON",
        "WITH_SCULPER_RHI": "ON",
        "WITH_SCULPER_SAFE_MODE": "ON",
        "SCULPER_BRAND_NAME": product,
        "SCULPER_PYTHON_NAMESPACE": identity["python_namespace"],
        "SCULPER_UPSTREAM_COMMIT": upstream.get("commit", ""),
    }

    configure: list[dict] = []
    build: list[dict] = []
    for key, flags in build_type_flags.items():
        name = f"win64-{key.lower()}"
        configure.append({
            "name": name,
            "displayName": f"{product} - Windows x64 ({key})",
            "description": f"Generated by tools/build/bootstrap.py from brand/brand.json "
                           f"(upstream {upstream.get('tag', '?')})",
            "generator": "Ninja",
            "binaryDir": "${sourceDir}/build/" + name,
            "cacheVariables": {**common, **flags},
            "condition": {"type": "equals", "lhs": "${hostSystemName}", "rhs": "Windows"},
        })
        build.append({"name": f"build-{key.lower()}", "configurePreset": name, "jobs": 0})

    return {
        "version": 6,
        "cmakeMinimumRequired": {"major": 3, "minor": 28, "patch": 0},
        "configurePresets": configure,
        "buildPresets": build,
        "testPresets": [
            {
                "name": "parity",
                "configurePreset": "win64-relwithdebinfo",
                "output": {"outputOnFailure": True},
                "execution": {"noTestsAction": "error", "stopOnFailure": False},
            }
        ],
    }


def cmd_write_presets(*, brand: dict, lock: dict, out: Path) -> int:
    presets = build_presets(brand, lock)
    out.write_text(json.dumps(presets, indent=2, ensure_ascii=False) + "\n")
    names = ", ".join(p["name"] for p in presets["configurePresets"])
    print(f"wrote {out} ({names})")
    return 0


# --------------------------------------------------------------------------- #
# Dependencies
# --------------------------------------------------------------------------- #

def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def pin_quality(pkg: dict) -> str:
    """Classify how trustworthy a package pin is (see deps.lock.json -> meta.policy)."""
    if not pkg.get("sha256"):
        return "unpinned"
    return pkg.get("pin_quality") or "git-archive"


def cmd_plan_deps(*, deps: dict, print_urls: bool = False) -> int:
    packages = deps.get("packages", [])
    counts = {"release-asset": 0, "git-archive": 0, "unpinned": 0}
    print(f"{'package':<16}{'version':<13}{'quality':<15}{'bytes':>10}  sha256")
    print("-" * 104)
    for pkg in packages:
        quality = pin_quality(pkg)
        counts[quality] = counts.get(quality, 0) + 1
        sha = (pkg.get("sha256") or "UNPINNED")[:20]
        print(f"{pkg['name']:<16}{pkg.get('version', '-'):<13}{quality:<15}"
              f"{pkg.get('bytes', 0):>10}  {sha}")

    print()
    print(f"{len(packages)} package(s): {counts['release-asset']} release-asset, "
          f"{counts['git-archive']} git-archive, {counts['unpinned']} unpinned")

    if print_urls:
        print()
        print("download plan:")
        for pkg in packages:
            print(f"  curl -fL -o {pkg['archive']} {pkg['url']}")
            print(f"    echo '{pkg['sha256']}  {pkg['archive']}' | sha256sum -c -")

    if counts["unpinned"]:
        print("blocked: every package needs a sha256 in tools/build/deps.lock.json",
              file=sys.stderr)
        return 1
    if counts["git-archive"]:
        print("note: git-archive pins are stable in practice but not guaranteed by GitHub; "
              "M1 mirrors them and upgrades to release-asset", file=sys.stderr)
    return 0


def cmd_verify_deps(*, deps: dict, directory: Path, strict: bool) -> int:
    """Verify downloaded archives.

    strict=False: fail on missing files and hash mismatches; warn on weak/unpinned pins.
    strict=True : also fail on 'git-archive' pins (use once archives are mirrored).
    """
    failures = 0
    verified = 0
    weak = 0
    for pkg in deps.get("packages", []):
        quality = pin_quality(pkg)
        archive = directory / pkg["archive"]
        expected = pkg.get("sha256")

        if not archive.exists():
            print(f"{pkg['name']:<16}missing: {archive}")
            failures += 1
            continue
        if quality == "unpinned":
            print(f"{pkg['name']:<16}UNPINNED (no sha256) - refusing to trust it")
            if strict:
                failures += 1
            continue
        if quality == "git-archive":
            weak += 1

        actual = sha256_file(archive)
        if actual != expected:
            print(f"{pkg['name']:<16}HASH MISMATCH\n  expected {expected}\n  actual   {actual}")
            failures += 1
        elif quality == "git-archive" and strict:
            print(f"{pkg['name']:<16}ok (weak pin, rejected by --strict)")
            failures += 1
        else:
            verified += 1
            label = "ok" if quality == "release-asset" else "ok (weak)"
            print(f"{pkg['name']:<16}{label}")

    print(f"\n{verified} verified, {weak} weak pin(s), {failures} problem(s)")
    return 1 if failures else 0


# --------------------------------------------------------------------------- #
# CLI
# --------------------------------------------------------------------------- #

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="bootstrap",
        description="Sculper build bootstrap: environment, CMake presets, pinned deps.",
    )
    parser.add_argument("--brand", type=Path, default=DEFAULT_BRAND)
    parser.add_argument("--lock", type=Path, default=DEFAULT_LOCK)
    parser.add_argument("--deps", type=Path, default=DEFAULT_DEPS)
    parser.add_argument("--presets-out", type=Path, default=DEFAULT_PRESETS)
    parser.add_argument("--vendor-dir", type=Path, default=Path("vendor/blender"))
    parser.add_argument("--deps-dir", type=Path, default=Path("build/deps"))

    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--check-env", action="store_true")
    group.add_argument("--upstream", action="store_true")
    group.add_argument("--write-presets", action="store_true")
    group.add_argument("--plan-deps", action="store_true")
    group.add_argument("--verify-deps", action="store_true")

    parser.add_argument("--allow-missing", action="store_true",
                        help="with --check-env: report but do not fail")
    parser.add_argument("--strict", action="store_true",
                        help="with --verify-deps: also reject git-archive pins")
    parser.add_argument("--print-urls", action="store_true",
                        help="with --plan-deps: print the download + verify commands")
    args = parser.parse_args(argv)

    try:
        if args.check_env:
            return cmd_check_env(allow_missing=args.allow_missing)

        if args.upstream:
            return cmd_upstream(lock=load_json(args.lock, "upstream lock"), vendor_dir=args.vendor_dir)

        if args.write_presets:
            return cmd_write_presets(
                brand=load_json(args.brand, "brand file"),
                lock=load_json(args.lock, "upstream lock"),
                out=args.presets_out,
            )

        if args.plan_deps:
            return cmd_plan_deps(
                deps=load_json(args.deps, "dependency lock"),
                print_urls=args.print_urls,
            )

        return cmd_verify_deps(
            deps=load_json(args.deps, "dependency lock"),
            directory=args.deps_dir,
            strict=args.strict,
        )
    except BootstrapError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
