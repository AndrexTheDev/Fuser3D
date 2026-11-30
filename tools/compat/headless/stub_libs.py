#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare a runnable `bpy` from Blender's PyPI wheel, without root and without a desktop.

The wheel is a manylinux build that expects X11, OpenGL, PulseAudio and ALSA to be installed. On a
container with neither those libraries nor a package manager that can reach the network, importing
Blender fails on the dynamic loader before any Python code runs - even in background mode, where
none of those functions are ever called.

This script fixes exactly that and nothing more:

1. download the pinned wheel from PyPI and verify its sha256 (a wheel that is not the pinned one is
   not a reference build);
2. unpack it under `.toolchain/bpy/`;
3. create stub shared objects for the libraries the loader wants and the machine lacks, exporting
   the symbols Blender's own `.so` files reference, so `import bpy` succeeds.

The stubs make headless saving possible and nothing else: no window, no GPU, no audio. That is
stated in the README next to the results, because a tool that quietly fakes a render is worse than
no tool.

Usage
    stub_libs.py --prepare            # wheel + stubs (idempotent)
    stub_libs.py --check              # only report what is missing
    stub_libs.py --print-env          # the environment a bpy run needs
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TARGET = ROOT / ".toolchain" / "bpy"

# Pinned by hand, checked against PyPI: bpy 5.2.5 is the release that matches
# tools/build/upstream.lock.json (Blender v5.2.5, commit 5f2fd03c...).
BPY_VERSION = "5.2.5"
BPY_WHEEL = "bpy-5.2.5-cp313-cp313-manylinux_2_28_x86_64.whl"
BPY_SHA256 = "bdfd52f74bcf828b5f22186a93cd0a050300f1c8109b6d768b493b152ce51106"
BPY_URL = (
    "https://files.pythonhosted.org/packages/25/17/4ec66bb06c5d072cf4c516eaf04826209f704cf5f5b968480ee401ce1e2d/"
    + BPY_WHEEL
)

# Libraries the loader may ask for that a server container typically lacks. Extend when a new
# Blender release links something else; the symbol scan below keeps the contents correct.
STUB_LIBS = (
    "libXrender.so.1", "libXfixes.so.3", "libXi.so.6", "libxkbcommon.so.0",
    "libxkbcommon-x11.so.0", "libGL.so.1", "libEGL.so.1", "libGLU.so.1",
    "libwayland-client.so.0", "libpulse.so.0", "libasound.so.2", "libjack.so.0",
    "libdecor-0.so.0", "libXrandr.so.2", "libXcursor.so.1", "libXinerama.so.1",
    "libXxf86vm.so.1", "libSM.so.6", "libICE.so.6", "libXt.so.6",
    "libxcb-keysyms.so.1", "libxcb-randr.so.0", "libxcb-xfixes.so.0", "libxcb-shape.so.0",
    "libxcb-shm.so.0", "libxcb-sync.so.1", "libxcb-xkb.so.1",
    "libcuda.so.1", "libnvidia-ml.so.1",
)

# bpy declares these in its metadata (see `requires_dist` on PyPI). Installing the wheel by
# unpacking it — which is what happens here — skips them, and the result is subtle: `import bpy`
# works, but Blender's own add-on machinery dies later on a missing `cattrs`, and numpy is simply
# absent. They are fetched as wheels for cp313 and unzipped next to the module.
BPY_DEPENDENCIES = ("cattrs", "cython", "numpy<3.0,>=2.2", "requests", "zstandard")
WHEEL_PLATFORMS = ("manylinux_2_17_x86_64", "manylinux_2_28_x86_64", "manylinux2014_x86_64")

# Python's own symbols come from the interpreter, never from a stub: faking them would turn a
# missing ABI into a crash somewhere else.
PYTHON_SYMBOL = re.compile(r"^_?Py")


class PrepareError(RuntimeError):
    pass


def display(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


def wheel_path() -> Path:
    return TARGET / BPY_WHEEL


def download(target: Path = TARGET) -> Path:
    target.mkdir(parents=True, exist_ok=True)
    path = target / BPY_WHEEL
    if path.is_file() and sha256(path) == BPY_SHA256:
        print(f"{display(path)} already present and verified")
        return path
    print(f"downloading {BPY_WHEEL} (~403 MB)")
    # pip, not urllib: the interpreter this recipe builds can legitimately have no ssl (the
    # container ships OpenSSL headers only sometimes), and a download that depends on the
    # interpreter we are about to test is a bootstrap paradox. pip runs under whatever Python
    # invoked this script, which is the one with working TLS.
    staging = target / "wheels"
    staging.mkdir(parents=True, exist_ok=True)
    command = [*pip_command(), "download", "--no-deps", "--only-binary", ":all:",
               "--python-version", "3.13", "--implementation", "cp", "--abi", "cp313",
               "-d", str(staging), f"bpy=={BPY_VERSION}"]
    for platform in WHEEL_PLATFORMS:
        command.extend(["--platform", platform])
    completed = subprocess.run(command, capture_output=True, text=True, check=False)
    if completed.returncode != 0:
        raise PrepareError(f"pip download failed: {completed.stderr.strip()[-400:]}")
    downloaded = sorted(staging.glob("bpy-*.whl"))
    if not downloaded:
        raise PrepareError("pip reported success but produced no wheel")
    shutil.copyfile(moved := downloaded[0], path)
    moved.unlink()
    if sha256(path) != BPY_SHA256:
        path.unlink(missing_ok=True)
        raise PrepareError("downloaded wheel does not match the pinned sha256")
    print(f"  sha256 ok ({BPY_SHA256[:16]}...)")
    return path


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def unpack(wheel: Path, target: Path = TARGET) -> Path:
    marker = target / "bpy" / "5.2"
    if marker.is_dir():
        print(f"{display(target / 'bpy')} already unpacked")
        return target
    with zipfile.ZipFile(wheel) as archive:
        archive.extractall(target)
    if not (target / "bpy" / "__init__.so").is_file():
        raise PrepareError("wheel does not contain bpy/__init__.so - wrong package?")
    return target


def undefined_symbols(targets: list[Path], search_path: list[Path]) -> set[str]:
    """Run the loader over every object and collect what it cannot resolve.

    Scanning only `bpy/__init__.so` is not enough: Blender ships libraries that the module links
    indirectly, and each of them brings its own unmet symbols. A check that looks at one file
    reports "complete" while the import still dies.
    """
    environment = dict(os.environ)
    environment["LD_LIBRARY_PATH"] = ":".join(str(path) for path in search_path)
    symbols: set[str] = set()
    lines: list[str] = []
    for target in targets:
        completed = subprocess.run(
            ["ldd", "-r", str(target)], capture_output=True, text=True, env=environment,
            check=False,
        )
        lines.extend((completed.stderr + completed.stdout).splitlines())
    for line in lines:
        if "undefined symbol:" not in line:
            continue
        token = line.split("undefined symbol:", 1)[1].strip().split("\t")[0].strip().rstrip(",")
        for part in re.split(r"[,\s]+", token):
            if not part or PYTHON_SYMBOL.match(part):
                continue
            if re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", part):
                symbols.add(part)
    return symbols


def write_stubs(
    symbols: set[str], destination: Path, libraries: tuple[str, ...] = STUB_LIBS
) -> int:
    """One C file with every symbol as a no-op, compiled once per library name."""
    compiler = shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        raise PrepareError("no C compiler found - the stubs need gcc")
    destination.mkdir(parents=True, exist_ok=True)
    source = destination / "stub_symbols.c"
    body = "\n".join(f"void {name}(void) {{}}" for name in sorted(symbols))
    source.write_text(
        "/* Generated by tools/compat/headless/stub_libs.py - do not edit. */\n"
        + body
        + "\nint sculper_stub_anchor;\n",
        encoding="utf-8",
    )
    written = 0
    for library in libraries:
        subprocess.run(
            [compiler, "-shared", "-fPIC", "-o", str(destination / library), str(source),
             f"-Wl,-soname,{library}"],
            check=True, capture_output=True,
        )
        written += 1
    return written


def loadable_objects(target: Path) -> list[Path]:
    """Every shared object the wheel ships, plus the module itself, for one complete answer."""
    module = target / "bpy" / "__init__.so"
    vendor = sorted((target / "bpy" / "lib").glob("*.so*")) if (target / "bpy" / "lib").is_dir() else []
    return [module, *vendor]


def ensure_stubs(target: Path = TARGET) -> tuple[Path, int]:
    """Iterate scan -> stub -> rescan until the loader stops complaining."""
    stubs = target / "stubs"
    vendor_lib = target / "bpy" / "lib"
    symbols: set[str] = set()
    rounds = 0
    while True:
        missing = undefined_symbols(loadable_objects(target), [stubs, vendor_lib]) - symbols
        if not missing:
            break
        rounds += 1
        if rounds > 8:
            raise PrepareError("stub symbols keep growing - the module is not what we expect")
        symbols |= missing
        write_stubs(symbols, stubs)
    if rounds:
        print(f"  {len(symbols)} symbols stubbed across {len(STUB_LIBS)} libraries ({rounds} round(s))")
    return stubs, len(symbols)


def environment(target: Path = TARGET) -> dict[str, str]:
    site = target / "site"
    pythonpath = f"{site}:{target}" if site.is_dir() else str(target)
    return {
        "LD_LIBRARY_PATH": f"{target / 'stubs'}:{target / 'bpy' / 'lib'}",
        "PYTHONPATH": pythonpath,
    }


def pip_command() -> list[str]:
    """Prefer the toolchain venv's pip, fall back to whatever interpreter runs us."""
    candidate = ROOT / ".toolchain" / "venv" / "bin" / "pip"
    if candidate.is_file():
        return [str(candidate)]
    return [sys.executable, "-m", "pip"]


def install_dependencies(target: Path = TARGET) -> Path:
    """Download bpy's declared dependencies as cp313 wheels and unzip them into `site/`."""
    site = target / "site"
    wheels = target / "wheels"
    if site.is_dir() and (site / "numpy").is_dir():
        print(f"{display(site)} already populated")
        return site
    wheels.mkdir(parents=True, exist_ok=True)
    command = [
        *pip_command(), "download", "--only-binary", ":all:",
        "--python-version", "3.13", "--implementation", "cp", "--abi", "cp313",
        "-d", str(wheels),
    ]
    for platform in WHEEL_PLATFORMS:
        command.extend(["--platform", platform])
    command.extend(BPY_DEPENDENCIES)
    print(f"downloading bpy dependencies ({', '.join(BPY_DEPENDENCIES)})")
    completed = subprocess.run(command, capture_output=True, text=True, check=False)
    if completed.returncode != 0:
        raise PrepareError(f"pip download failed: {completed.stderr.strip()[-400:]}")
    site.mkdir(parents=True, exist_ok=True)
    for wheel in sorted(wheels.glob("*.whl")):
        with zipfile.ZipFile(wheel) as archive:
            archive.extractall(site)
    return site


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--prepare", action="store_true", help="download, unpack, stub")
    parser.add_argument("--check", action="store_true", help="report what is missing")
    parser.add_argument("--print-env", action="store_true", help="shell exports for a bpy run")
    parser.add_argument("--target", type=Path, default=TARGET)
    args = parser.parse_args(argv)

    if args.print_env:
        for name, value in environment(args.target).items():
            print(f"export {name}={value}")
        return 0

    if args.check or not args.prepare:
        module = args.target / "bpy" / "__init__.so"
        if not module.is_file():
            print(f"bpy not prepared ({display(args.target)} is empty); run --prepare")
            return 1
        missing = undefined_symbols(
            loadable_objects(args.target), [args.target / "stubs", args.target / "bpy" / "lib"]
        )
        if missing:
            print(f"{len(missing)} unresolved symbol(s), e.g. {', '.join(sorted(missing)[:5])}")
            return 1
        print("bpy module resolves completely (stubs in place)")
        return 0

    try:
        wheel = download(args.target)
        unpack(wheel, args.target)
        ensure_stubs(args.target)
        install_dependencies(args.target)
    except (PrepareError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    print("\nnext: tools/compat/headless/README.md, then run make_reference.py with python 3.13")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
