#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the C++ core for other platforms from this one - and check what came out.

Windows is the release platform, and the only way to find out that a header uses a POSIX
function is to compile for Windows. This uses Zig's bundled Clang (`zig c++`), installed as a
pinned wheel by `tools/toolchain/bootstrap.sh`: no root, no MinGW setup, no SDK download.

What it proves: the sources compile under the Windows ABI, every symbol links, and the result is
a well-formed PE image for the requested architecture. What it does not prove: that the program
runs. That needs a Windows machine or an emulator, and pretending otherwise would be the kind of
claim this project tries not to make.

Targets:
  x86_64-windows-gnu    PE32+ x86-64 (machine 0x8664), the default release target
  aarch64-windows-gnu   PE32+ ARM64  (machine 0xAA64), Windows on ARM
  x86_64-linux-gnu      ELF x86-64, a control: if this fails, the problem is not Windows

Usage
    cross_compile.py                     # build everything into out/cross
    cross_compile.py --target x86_64-windows-gnu
    cross_compile.py --check             # CI: all targets must build and look right
"""

from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VENV = ROOT / ".toolchain" / "venv"
OUT = ROOT / "out" / "cross"

SOURCES = [
    "sculper/core/quality_governor.cc",
    "sculper/core/device_profile.cc",
    "sculper/core/residency.cc",
    "sculper/graph/graph.cc",
    "sculper/graph/execute.cc",
    "sculper/graph/transient.cc",
    "sculper/graph/submit.cc",
    "sculper/graph/schedule.cc",
    "sculper/graph/async_frame.cc",
    "sculper/app/overlay.cc",
    "sculper/rhi/gpu_timing.cc",
    "sculper/rhi/device.cc",
    "sculper/rhi/pso_cache.cc",
    "sculper/rhi/null_device.cc",
    "sculper/core/btheme_writer.cc",
    "sculper/tests/test_quality_governor.cc",
]

# The plugin bridge is the part of the tree that is *made* of platform calls, so it is the part where
# "it builds for Windows" is worth something. It is a second program because it brings its own `main`
# (the pipe test) and because a link error here is what a missing transport looks like: the POSIX
# transport defines no symbols under `_WIN32`, so a Windows build without `named_pipe.cc` fails to
# link instead of failing at runtime on a user's machine.
PLUGIN_TESTS = [
    "sculper/plugins/host.cc",
    "sculper/plugins/sandbox.cc",
    "sculper/plugins/isolation.cc",
    "sculper/tests/test_pipe.cc",
]

PLUGIN_TRANSPORT = {
    "pe": [
        "sculper/plugins/named_pipe.cc",
        "sculper/plugins/sandbox_win.cc",
        "sculper/plugins/isolation_win.cc",
    ],
    "elf": ["sculper/plugins/pipe.cc"],
}

# PE machine types, from the Windows headers.
MACHINES = {
    0x8664: "x86-64",
    0xAA64: "ARM64",
    0x014C: "x86",
}


@dataclass(frozen=True)
class Target:
    triple: str
    kind: str          # "pe" or "elf"
    machine: int | None = 0
    extension: str = ""

    @property
    def name(self) -> str:
        return self.triple.replace("-", "_")


TARGETS: tuple[Target, ...] = (
    Target("x86_64-windows-gnu", "pe", 0x8664, ".exe"),
    Target("aarch64-windows-gnu", "pe", 0xAA64, ".exe"),
    Target("x86_64-linux-gnu", "elf"),
)


def display(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


def find_zig() -> str | None:
    """Prefer the pinned wheel inside the venv over whatever happens to be on PATH."""
    candidate = next(VENV.glob("lib/python*/site-packages/ziglang/zig"), None)
    if candidate and candidate.is_file():
        return str(candidate)
    return shutil.which("zig")


def zig_version(zig: str) -> str:
    return subprocess.run([zig, "version"], capture_output=True, text=True, check=False).stdout.strip()


def pe_info(data: bytes) -> dict:
    """Read the fields that say what kind of Windows image this is."""
    if data[:2] != b"MZ":
        raise ValueError("not a PE image (missing MZ)")
    offset = struct.unpack_from("<I", data, 0x3C)[0]
    if data[offset:offset + 4] != b"PE\0\0":
        raise ValueError("not a PE image (missing PE signature)")
    machine, sections = struct.unpack_from("<HH", data, offset + 4)
    optional_size = struct.unpack_from("<H", data, offset + 20)[0]
    magic = struct.unpack_from("<H", data, offset + 24)[0]
    subsystem = struct.unpack_from("<H", data, offset + 24 + 68)[0]
    return {
        "machine": machine,
        "machine_name": MACHINES.get(machine, f"unknown 0x{machine:04x}"),
        "sections": sections,
        "optional_header": optional_size,
        "magic": magic,          # 0x20b = PE32+, 0x10b = PE32
        "subsystem": subsystem,  # 3 = console, 2 = GUI
    }


def elf_info(data: bytes) -> dict:
    if data[:4] != b"\x7fELF":
        raise ValueError("not an ELF image")
    if data[4] != 2:
        raise ValueError("not a 64-bit ELF image")
    machine = struct.unpack_from("<H", data, 18)[0]
    return {"machine": machine, "machine_name": {0x3E: "x86-64", 0xB7: "ARM64"}.get(machine, "?")}


def programs(target: Target) -> list[tuple[str, list[str]]]:
    """The executables this target has to produce, and what goes into each."""
    return [
        ("sculper-core", SOURCES),
        ("plugin-bridge", [*PLUGIN_TESTS, *PLUGIN_TRANSPORT[target.kind]]),
    ]


def build(target: Target, zig: str, out_dir: Path) -> tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    built: list[Path] = []
    for name, sources in programs(target):
        output = out_dir / f"{name}-{target.name}{target.extension}"
        command = [
            zig, "c++",
            "-target", target.triple,
            "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "include"),
            "-o", str(output),
            *[str(ROOT / source) for source in sources],
        ]
        result = subprocess.run(command, capture_output=True, text=True, cwd=ROOT, check=False)
        if result.returncode != 0:
            raise RuntimeError(
                f"{target.triple} / {name} did not build:\n{result.stderr.strip()[:4000]}"
            )
        built.append(output)
    return built[0], built[1]


def verify(target: Target, path: Path) -> list[str]:
    problems: list[str] = []
    data = path.read_bytes()
    if len(data) < 1024:
        problems.append(f"{path.name} looks empty ({len(data)} bytes)")
        return problems
    if target.kind == "pe":
        info = pe_info(data)
        if target.machine is None:
            problems.append(f"{path.name}: {target.triple} declares no PE machine type")
        elif info["machine"] != target.machine:
            problems.append(
                f"{path.name}: machine 0x{info['machine']:04x}, expected "
                f"0x{target.machine:04x} ({MACHINES.get(target.machine)})"
            )
        if info["magic"] != 0x20B:
            problems.append(f"{path.name}: not a PE32+ image (magic 0x{info['magic']:04x})")
        if info["subsystem"] not in (2, 3):
            problems.append(f"{path.name}: unexpected subsystem {info['subsystem']}")
    else:
        info = elf_info(data)
        if info["machine"] != 0x3E:
            problems.append(f"{path.name}: machine 0x{info['machine']:04x}, expected x86-64")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="build and verify every target")
    parser.add_argument("--target", action="append", help="restrict to one triple")
    parser.add_argument("--output", type=Path, default=None,
                        help="output directory (default: out/cross, or a temporary directory)")
    args = parser.parse_args(argv)

    # Arguments are validated before the environment is probed: "there is no zig here" and "that
    # target does not exist" are different answers, and a caller that asked for a typo should not
    # be told to install a compiler. (A fresh checkout without the toolchain returned 1 for a
    # misspelled target for exactly that reason.)
    selected = [t for t in TARGETS if not args.target or t.triple in args.target]
    unknown = set(args.target or []) - {t.triple for t in TARGETS}
    if unknown:
        print(f"error: unknown target(s): {', '.join(sorted(unknown))}", file=sys.stderr)
        return 2
    if not selected:
        print("error: no targets selected", file=sys.stderr)
        return 2

    zig = find_zig()
    if zig is None:
        print(
            "error: no zig found. Run tools/toolchain/bootstrap.sh (ziglang is pinned there).",
            file=sys.stderr,
        )
        return 1

    temporary = args.output is None and not args.check
    out_dir = args.output or (Path(tempfile.mkdtemp()) if temporary else OUT)

    print(f"zig {zig_version(zig)}  ->  {display(out_dir)}")
    failures: list[str] = []
    for target in selected:
        try:
            core, bridge = build(target, zig, out_dir)
        except RuntimeError as error:
            print(f"  {target.triple:<22} FAILED\n{error}")
            failures.append(target.triple)
            continue
        problems = verify(target, core) + verify(target, bridge)
        size = core.stat().st_size + bridge.stat().st_size
        if problems:
            failures.extend(problems)
            for problem in problems:
                print(f"  {target.triple:<22} {problem}")
            continue
        print(f"  {target.triple:<22} ok  {size:>8} bytes  {core.name} + {bridge.name}")

    if failures:
        print(f"\n{len(failures)} problem(s)", file=sys.stderr)
        return 1
    print("\nall targets built and verified (not executed: that needs the target OS)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
