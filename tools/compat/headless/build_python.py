#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the CPython that `bpy` needs, inside the repository, and keep it there.

`bpy` 5.2.5 is a `cp313` extension, so an interpreter of exactly that series is required. The
standalone builds from python-build-standalone would be simpler, but they are served from
`release-assets.githubusercontent.com`, which this environment cannot reach; `codeload.github.com`
can be reached, and CPython builds in a few minutes with nothing but a C compiler.

One lesson is baked into the location: an earlier run built this into `/tmp`, and the next session
found an empty directory. Anything that takes ten minutes to produce belongs under `.toolchain/`,
which is gitignored (the build is 100 MB of artefacts, the recipe is what belongs in history) but
lives inside the workspace and therefore survives.

Usage
    build_python.py                 # build if missing, print the interpreter path
    build_python.py --check         # only report
    build_python.py --print-path
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TARGET = ROOT / ".toolchain" / "python313"
VERSION = "3.13.18"
URL = f"https://codeload.github.com/python/cpython/tar.gz/refs/tags/v{VERSION}"
ZLIB_VERSION = "1.3.1"
ZLIB_URL = f"https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v{ZLIB_VERSION}"


class BuildError(RuntimeError):
    pass


def display(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


def interpreter(target: Path = TARGET) -> Path:
    return target / "bin" / "python3.13"


def has_compiler() -> bool:
    return bool(shutil.which("gcc") or shutil.which("cc"))


def download(destination: Path) -> Path:
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_file() and destination.stat().st_size > 1_000_000:
        print(f"{display(destination)} already downloaded")
        return destination
    print(f"downloading CPython {VERSION} from codeload (~30 MB)")
    with urllib.request.urlopen(URL, timeout=600) as response, destination.open("wb") as handle:
        shutil.copyfileobj(response, handle, length=1 << 20)
    return destination


def has_zlib(python: Path) -> bool:
    """An interpreter without zlib cannot read the .zip an extension ships in.

    The directory check alone is not enough: a build interrupted before the extension was linked
    leaves exactly that - a working `python3.13` that fails on `import zlib` three steps later.
    """
    try:
        completed = subprocess.run([str(python), "-c", "import zlib, zipfile"],
                                   capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return completed.returncode == 0


def extract(archive: Path, target: Path) -> Path:
    source = target / "src"
    if (source / "configure").is_file():
        print(f"{display(source)} already extracted")
        return source
    source.mkdir(parents=True, exist_ok=True)
    print("extracting")
    with tarfile.open(archive) as tar:
        members = [member for member in tar.getmembers() if member.name.count("/") >= 1]
        try:
            tar.extractall(source, members=members, filter="tar")
        except TypeError:  # Python < 3.11.4 has no extraction filter
            tar.extractall(source, members=members)
    roots = [path for path in source.iterdir() if path.is_dir()]
    if len(roots) != 1:
        raise BuildError(f"expected one top-level directory in the tarball, found {roots}")
    return roots[0]


def build(source: Path, target: Path, jobs: int) -> Path:
    if interpreter(target).is_file() and has_zlib(interpreter(target)):
        print(f"{display(interpreter(target))} already built")
        return interpreter(target)
    configure = source / "configure"
    if not configure.is_file():
        raise BuildError(f"{configure} missing - the tarball layout changed")
    print(f"configuring (prefix {display(target)})")
    subprocess.run(
        [str(configure), f"--prefix={target}", "--without-ensurepip", "--disable-test-modules"],
        cwd=source, check=True, capture_output=True,
    )
    print(f"building with {jobs} job(s) - this is the slow part, a few minutes")
    subprocess.run(["make", f"-j{jobs}"], cwd=source, check=True, capture_output=True)
    subprocess.run(["make", "install"], cwd=source, check=True, capture_output=True)
    if not interpreter(target).is_file():
        raise BuildError("build finished but the interpreter is missing")
    return interpreter(target)


def has_zlib(python: Path) -> bool:
    completed = subprocess.run(
        [str(python), "-c", "import zlib"], capture_output=True, text=True
    )
    return completed.returncode == 0


def ensure_zlib(python: Path, target: Path) -> bool:
    """Build CPython's zlib extension against a zlib we compile ourselves.

    The container has `libz.so.1` but no `zlib.h`, so CPython built without zlib: no `gzip`, no
    `zipfile`, and add-on installation from a `.zip` fails inside Blender's own package module.
    Instead of rebuilding the whole interpreter, compile the one extension module - it is a single
    C file - and drop it into the interpreter's lib-dynload.
    """
    if has_zlib(python):
        print("zlib already available")
        return True
    if not has_compiler():
        return False

    workdir = target / "zlib"
    archive = workdir / f"zlib-{ZLIB_VERSION}.tar.gz"
    source = workdir / f"zlib-{ZLIB_VERSION}"
    prefix = target / "zlib-prefix"
    if not (prefix / "include" / "zlib.h").is_file():
        workdir.mkdir(parents=True, exist_ok=True)
        if not archive.is_file():
            print(f"downloading zlib {ZLIB_VERSION}")
            with urllib.request.urlopen(ZLIB_URL, timeout=300) as response, archive.open("wb") as fh:
                shutil.copyfileobj(response, fh)
        with tarfile.open(archive) as tar:
            try:
                tar.extractall(workdir, filter="tar")
            except TypeError:  # Python < 3.11.4 has no extraction filter
                tar.extractall(workdir)
        environment = dict(os.environ, CFLAGS="-O2 -fPIC")
        subprocess.run(["./configure", "--static", f"--prefix={prefix}"], cwd=source,
                       check=True, capture_output=True, env=environment)
        subprocess.run(["make", "-j2"], cwd=source, check=True, capture_output=True,
                       env=environment)
        subprocess.run(["make", "install"], cwd=source, check=True, capture_output=True)

    cpython_source = target / "src" / f"cpython-{VERSION}"
    module_source = cpython_source / "Modules" / "zlibmodule.c"
    if not module_source.is_file():
        print(f"error: {module_source} missing - keep the source tree to build zlib support",
              file=sys.stderr)
        return False
    suffix = subprocess.run(
        [str(python), "-c", "import sysconfig; print(sysconfig.get_config_var('EXT_SUFFIX'))"],
        capture_output=True, text=True, check=True,
    ).stdout.strip()
    output = python.parent.parent / "lib" / "python3.13" / "lib-dynload" / f"zlib{suffix}"
    subprocess.run(
        [
            "gcc", "-shared", "-fPIC", "-O2",
            f"-I{prefix / 'include'}", f"-I{cpython_source}", f"-I{cpython_source / 'Include'}",
            f"-I{cpython_source / 'Include' / 'internal'}",
            str(module_source), "-o", str(output), str(prefix / "lib" / "libz.a"),
        ],
        check=True, capture_output=True,
    )
    if not has_zlib(python):
        print("error: zlib extension built but not importable", file=sys.stderr)
        return False
    version = subprocess.run(
        [str(python), "-c", "import zlib; print(zlib.ZLIB_VERSION)"],
        capture_output=True, text=True, check=True,
    ).stdout.strip()
    print(f"zlib {version} added ({output.relative_to(target)})")
    return True


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="report, do not build")
    parser.add_argument("--print-path", action="store_true")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2)))
    parser.add_argument("--no-zlib", action="store_true", help="skip the zlib extension")
    parser.add_argument("--target", type=Path, default=TARGET)
    args = parser.parse_args(argv)

    if args.print_path:
        print(interpreter(args.target))
        return 0

    if args.check:
        if interpreter(args.target).is_file():
            version = subprocess.run(
                [str(interpreter(args.target)), "--version"],
                capture_output=True, text=True, check=True,
            ).stdout.strip()
            if not args.no_zlib and not has_zlib(interpreter(args.target)):
                print(f"broken: {display(interpreter(args.target))} ({version}) - no zlib; "
                      f"run build_python.py to repair")
                return 1
            print(f"ok: {display(interpreter(args.target))} ({version})")
            return 0
        print(f"missing: {display(interpreter(args.target))} - run build_python.py")
        return 1

    if not has_compiler():
        print("error: no C compiler found", file=sys.stderr)
        return 2
    try:
        archive = download(args.target / f"cpython-{VERSION}.tar.gz")
        source = extract(archive, args.target)
        path = build(source, args.target, args.jobs)
    except (BuildError, OSError, subprocess.CalledProcessError, urllib.error.URLError,
            tarfile.TarError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    version = subprocess.run([str(path), "--version"], capture_output=True, text=True).stdout
    print(f"ready: {display(path)} ({version.strip()})")
    if not args.no_zlib:
        try:
            ensure_zlib(path, args.target)
        except (OSError, subprocess.CalledProcessError, tarfile.TarError) as error:
            print(f"warning: zlib support missing ({error})", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
