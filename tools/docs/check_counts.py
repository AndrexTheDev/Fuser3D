#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the check numbers in the documentation identical to the ones the tests print.

The project quotes its own test counts in three places: the C++ row of the quality table in
`docs/10-qa-ci.md`, the total in `README.md`, and the per-suite note in `docs/08-roadmap.md`.
Every one of those numbers is a claim, and all of them have been wrong at least once - a suite
that gained sixteen checks kept its old number for a fortnight because nothing was comparing
them. A percentage that nobody can check is a slogan; a test count is the same thing.

So this compares the *printed* count of every built test binary with the documented one:

    python3 tools/docs/check_counts.py                  # check, exit 1 on drift
    python3 tools/docs/check_counts.py --write          # rewrite the numbers from a real run
    python3 tools/docs/check_counts.py --build-dir build # where the binaries are
    python3 tools/docs/check_counts.py --report         # print what was measured

The binaries are located through `SCULPER_TEST_BUILD_DIR`, `--build-dir`, or the usual suspects
(`sculper/tests/build` for make, `build` for CMake). A missing binary is a failure, not a skip:
"the number could not be verified" and "the number is right" are different statements, and this
file exists to keep them apart.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / "sculper" / "tests"
QA_DOC = ROOT / "docs" / "10-qa-ci.md"
README = ROOT / "README.md"
ROADMAP = ROOT / "docs" / "08-roadmap.md"

# Binary name -> the label the quality table uses for it. Order is the order in the document,
# which is also the order the suites were written in.
LABELS: tuple[tuple[str, str], ...] = (
    ("test_quality_governor", "Governor"),
    ("test_mesh", "Geometrie/Mesh"),
    ("test_pipeline", "Geometrie/Pipeline"),
    ("test_cluster", "Geometrie/Cluster"),
    ("test_lod", "Geometrie/LOD"),
    ("test_shading", "Shading/Material"),
    ("test_plugins", "Plugins/Host"),
    ("test_pipe", "Plugins/Pipe"),
    ("test_supervisor", "Plugins/Watchdog"),
    ("test_sandbox", "Plugins/Sandbox"),
    ("test_isolation", "Plugins/Isolation"),
    ("test_device_profile", "Geräteklassifikation"),
    ("test_residency", "Residency"),
    ("test_pso_cache", "PSO-Cache"),
    ("test_null_device", "Headless-Gerät"),
    ("test_frame_graph", "Frame-Graph"),
    ("test_barriers", "Barrieren"),
    ("test_transients", "Transienten"),
    ("test_submit", "Submission"),
    ("test_schedule", "Scheduling"),
    ("test_async_frame", "Frame-Pipeline"),
    ("test_overlay", "Overlay"),
    ("test_gpu_timing", "GPU-Timing"),
    ("test_renderer", "Draw-Layer"),
    ("test_text", "Text"),
    ("test_keymap", "Eingabe/Keymaps"),
    ("test_dispatch", "Eingabe/Gesten"),
    ("test_scaling", "Skalierung"),
    ("test_reflow", "Skalierung/Reflow"),
    ("test_editor_layout", "Skalierung/Editor-Layout"),
    ("test_outliner", "Outliner"),
    ("test_properties", "Properties"),
    ("test_viewport", "Viewport"),
    ("test_nodes", "Nodes"),
    ("test_timeline", "Timeline"),
    ("test_raster", "TrueType"),
    ("test_ttf_font", "Text/Font-Adapter"),
    ("test_sdf", "Text/SDF"),
    ("test_platform", "Eingabe/Plattform"),
    ("test_ime", "Eingabe/IME"),
    ("test_tablet", "Eingabe/Tablet"),
    ("test_ndof", "Eingabe/3D-Maus"),
    ("test_default_keymaps", "Eingabe/Standard-Keymaps"),
    ("test_btheme_assignments", "Theme-Zuordnung"),
    ("test_btheme_writer", "Theme-Writer"),
    ("test_update_surface", "Update-Oberfläche"),
    ("test_fsr", "Upscaling"),
    ("test_tri_index", "Dreiecksindex"),
    ("test_plugin_profile", "Plugin-Profil"),
    ("test_file_broker", "Datei-Broker"),
    ("test_launcher", "Plugin-Start"),
    ("test_session", "Plugin-Sitzung"),
    ("test_plugin_check", "Plugin-Prüfung"),
    ("test_descriptor", "Plugin-Deskriptor"),
    ("test_surface", "Fläche und Farbe"),
    ("test_application", "Anwendung"),
    ("test_platform_window", "Fenster"),
    ("test_headless", "Headless"),
    # The 3D side an agent reaches without a GPU: the OBJ reader, the rasteriser and the scene.
    ("test_obj", "OBJ-Leser"),
    ("test_cpu_raster", "Software-Rasterizer"),
    ("test_scene", "Szene"),
    ("test_inspect", "Bild als Text"),
    ("test_deflate", "Deflate"),
    ("test_app", "Selbstprüfung"),
)

# Suites that prove something with static asserts instead of a counter. They are built and run
# like the others, they just print no number - so they cannot be part of the sum either.
NO_COUNT = {"test_btheme_offsets"}

BUILD_CANDIDATES = ("sculper/tests/build", "build", "build-core", "out")

COUNT_PATTERN = re.compile(r"(\d+)\s+checks?")


@dataclass
class Measured:
    name: str
    checks: int | None
    output: str = ""
    error: str = ""


def test_sources() -> list[str]:
    """Every `test_*.cc` is a suite; `governor_sim.cc` is a simulation, not a test."""
    return sorted(path.stem for path in TESTS.glob("test_*.cc"))


def find_build_dir(explicit: Path | None) -> Path | None:
    if explicit is not None:
        return explicit if explicit.is_dir() else None
    from_env = os.environ.get("SCULPER_TEST_BUILD_DIR")
    if from_env:
        candidate = Path(from_env)
        return candidate if candidate.is_dir() else None
    for relative in BUILD_CANDIDATES:
        candidate = ROOT / relative
        if candidate.is_dir() and any(candidate.glob("test_*")):
            return candidate
    return None


# SIGKILL, once as the shell reports it (128 + 9) and once as Python reports a signal (-9). A suite
# that was *killed* did not fail a check, and a gate that cannot tell the two apart gets rerun until it
# is green - which is the same as being off. Everything else (1, 2, SIGSEGV as 139) is reported at
# once: a crash is a bug, and a bug does not improve on a second run.
KILLED_BY_THE_OS: tuple[int, ...] = (137, -9)


def run_suite(binary: Path, attempts: int = 2) -> Measured:
    result: Measured | None = None
    for attempt in range(attempts):
        try:
            completed = subprocess.run(
                [str(binary)], capture_output=True, text=True, timeout=300, check=False
            )
        except (OSError, subprocess.TimeoutExpired) as failure:
            # Not `error`: PEP 3110 deletes the name bound by `except ... as` at the end of the block,
            # and the variable of the same name below is used after it.
            return Measured(binary.name, None, error=str(failure))
        output = completed.stdout + completed.stderr
        matches = COUNT_PATTERN.findall(output)
        checks = int(matches[-1]) if matches else None
        killed = completed.returncode in KILLED_BY_THE_OS
        error = ""
        if killed:
            error = "killed by the OS (SIGKILL) on every attempt"
        elif completed.returncode != 0:
            error = f"exited {completed.returncode}"
        result = Measured(binary.name, checks, output=output, error=error)
        if killed and attempt + 1 < attempts:
            continue  # the runner's memory, not a check that drifted: run it once more
        return result
    assert result is not None
    return result


def measure(build_dir: Path) -> tuple[list[Measured], list[str]]:
    problems: list[str] = []
    measured: list[Measured] = []
    sources = test_sources()
    known = {name for name, _ in LABELS} | NO_COUNT
    for name in sorted(known - set(sources)):
        problems.append(f"{name}: listed as a suite but sculper/tests/{name}.cc is gone")
    for name in sources:
        if name not in known:
            problems.append(f"{name}: not in the label table - add it here and to docs/10")
    for name, _ in LABELS:
        binary = build_dir / name
        if not binary.is_file():
            problems.append(f"{name}: not built in {build_dir}")
            continue
        result = run_suite(binary)
        if result.error:
            problems.append(f"{name}: {result.error}")
        if result.checks is None:
            problems.append(f"{name}: printed no check count")
        measured.append(result)
    return measured, problems


def de(number: int) -> str:
    """1249 -> 1.249. The documents are German, so the thousands separator is a dot."""
    return f"{number:,}".replace(",", ".")


def expected_row(measured: list[Measured]) -> str:
    by_name = {result.name: result.checks for result in measured}
    # A loop rather than a comprehension: mypy does not narrow `by_name[name]` from a `.get()`
    # check, and `de(None)` would be a crash waiting for the first suite that stops printing a count.
    parts: list[str] = []
    for name, label in LABELS:
        checks = by_name.get(name)
        if name in NO_COUNT or checks is None:
            continue
        parts.append(f"{label} {de(checks)}")
    return f"{de(sum(r.checks or 0 for r in measured))} Checks ({', '.join(parts)})"


def documented(document: Path, pattern: re.Pattern[str]) -> re.Match[str] | None:
    return pattern.search(document.read_text(encoding="utf-8"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", type=Path, default=None, help="where the test binaries are")
    parser.add_argument("--check", action="store_true", help="compare and exit 1 on drift")
    parser.add_argument("--write", action="store_true", help="rewrite the documented numbers")
    parser.add_argument("--report", action="store_true", help="print what was measured")
    arguments = parser.parse_args(argv)

    build_dir = find_build_dir(arguments.build_dir)
    if build_dir is None:
        print("error: no build directory with test binaries found; run `make -C sculper/tests test` "
              "first or pass --build-dir", file=sys.stderr)
        return 2
    measured, problems = measure(build_dir)
    row = expected_row(measured)

    if arguments.report or not (arguments.check or arguments.write):
        for result in measured:
            print(f"  {result.name:<26} {result.checks if result.checks else '-':>6}")
        print(f"  {'total':<26} {sum(r.checks or 0 for r in measured):>6}")

    if arguments.write:
        total = sum(r.checks or 0 for r in measured)
        by_name = {result.name: result.checks for result in measured}
        qa = QA_DOC.read_text(encoding="utf-8")
        QA_DOC.write_text(re.sub(r"\| C\+\+-Kern \| [^|]+ \|", f"| C++-Kern | {row} |", qa),
                          encoding="utf-8")
        for document, pattern, replacement in (
            (README, re.compile(r"\d[\d.]* C\+\+-Checks"), f"{de(total)} C++-Checks"),
            (ROADMAP, re.compile(r"Batches über Farbe/Radius/Layer mit Scissor\. \d+ Checks"),
             "Batches über Farbe/Radius/Layer mit Scissor. "
             f"{by_name.get('test_renderer', 0)} Checks"),
        ):
            text = document.read_text(encoding="utf-8")
            # "The file did not change" is not "the pattern did not match": a suite whose number
            # stayed the same leaves the text identical, and the old check called that a problem -
            # which is a false alarm on every second run, i.e. exactly the kind of noise that
            # teaches people to ignore a gate.
            if pattern.search(text) is None:
                problems.append(f"{document.name}: the number pattern no longer matches")
                continue
            document.write_text(pattern.sub(replacement, text, count=1), encoding="utf-8")
        for problem in problems:
            print(f"problem: {problem}", file=sys.stderr)
        print(f"wrote: {row}")
        return 1 if problems else 0

    for problem in problems:
        print(f"problem: {problem}", file=sys.stderr)

    total = sum(r.checks or 0 for r in measured)
    qa_match = documented(QA_DOC, re.compile(r"\| C\+\+-Kern \| ([^|]+) \|"))
    if qa_match is None:
        problems.append("docs/10-qa-ci.md: the C++-Kern row is gone")
    elif qa_match.group(1).strip() != row:
        problems.append(f"{QA_DOC.name}: documents '{qa_match.group(1).strip()}', "
                        f"measured '{row}'")
    readme_match = documented(README, re.compile(r"(\d[\d.]*) C\+\+-Checks"))
    if readme_match is None:
        problems.append(f"{README.name}: no C++ check total")
    elif readme_match.group(1) != de(total):
        problems.append(
            f"{README.name}: documents {readme_match.group(1)} C++ checks, measured {total}")

    if problems:
        for problem in problems:
            print(f"drift: {problem}", file=sys.stderr)
        print(f"\n{len(problems)} problem(s); `--write` updates the documents from a real run",
              file=sys.stderr)
        return 1
    print(f"check counts match the documentation ({total} checks, {len(measured)} suites)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
