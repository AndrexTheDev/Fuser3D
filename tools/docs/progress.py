#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""How far along is the application? Answer with evidence, not with a feeling.

A percentage is only worth something if somebody can argue with it. This module makes the
argument explicit:

  * Effort weight comes from the roadmap itself - weeks x team from the overview table in
    docs/08. A milestone that takes 16 weeks with five people is 80 person-weeks, and
    "residency bookkeeping exists" is a small slice of that, not a sixth of it.
  * A deliverable counts as done only when the file that embodies it exists. No self-assessment,
    no "mostly there": every item names a path, and a path either exists or it does not.
  * The weights inside a milestone have to add up to the roadmap's weeks x team. If a milestone
    grows a deliverable, the sum stops matching and `--check` fails, which is the moment to
    decide whether the roadmap or the estimate is wrong.

What this deliberately does not measure: whether the code is *good*, whether the plan is right,
or whether G1 (legal review) has happened. It measures how much of the described application
exists. The number is therefore a floor for effort spent, not a promise of quality.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ROADMAP = ROOT / "docs" / "08-roadmap.md"


@dataclass(frozen=True)
class Deliverable:
    """One line of work, with the artifacts that prove it exists."""

    name: str
    weight: float
    probes: tuple[str, ...]
    note: str = ""

    def done(self, root: Path) -> bool:
        # `all([])` is True, so a deliverable that names no artifact at all would count as done the
        # moment it was written into the plan. Nothing proves nothing: an empty list is never done.
        return bool(self.probes) and all((root / probe).exists() for probe in self.probes)


@dataclass
class Milestone:
    id: str
    title: str
    weeks: int
    team: int
    deliverables: list[Deliverable] = field(default_factory=list)

    @property
    def weight(self) -> float:
        return float(self.weeks * self.team)

    @property
    def estimated(self) -> float:
        return float(sum(item.weight for item in self.deliverables))

    def done_weight(self, root: Path) -> float:
        return float(sum(item.weight for item in self.deliverables if item.done(root)))

    def percent(self, root: Path) -> float:
        return 100.0 * self.done_weight(root) / self.weight if self.weight else 0.0


# The weights below are the estimate. Each one is a guess at how much of a milestone's effort a
# deliverable represents - the *sum* per milestone is not a guess, it is weeks x team from the
# roadmap, and `--check` enforces that.
PLAN: tuple[Milestone, ...] = (
    Milestone("M0", "Research & Architektur", 3, 2, [
        Deliverable("Dokumente 00-12", 4.0, (
            "docs/00-executive-summary.md", "docs/01-recherche-blender-baseline.md",
            "docs/02-strategie-optionen.md", "docs/03-architektur.md",
            "docs/04-performance-playbook.md", "docs/05-ui-design-system.md",
            "docs/06-kompatibilitaetskontrakt.md", "docs/07-recht-lizenz-marke.md",
            "docs/08-roadmap.md", "docs/09-risiken.md", "docs/10-qa-ci.md",
            "docs/11-rebranding.md", "docs/12-signierung.md",
        )),
        Deliverable("Performance-Budgets", 1.0, ("bench/budgets.yaml",)),
        Deliverable("Logo-Konzept", 1.0, ("branding/logo-spezifikation.md",)),
    ]),
    Milestone("M1", "Fork-Bootstrap & Rebrand", 6, 3, [
        Deliverable("Upstream gepinnt + Presets", 1.0, (
            "tools/build/upstream.lock.json", "CMakePresets.json",
        )),
        Deliverable("Rebrand-Runbook + Gates", 1.5, (
            "tools/rebrand/rebrand.py", "docs/11-rebranding.md",
        )),
        Deliverable("Theme-Pipeline bis in Bytes", 2.5, (
            "tools/theme/write_btheme.py", "branding/theme/dist/btheme.bin",
        )),
        Deliverable("Fork-Bootstrap: Upstream-Baum baut als Sculper", 9.0,
                    ("sculper/fork/README.md",), "braucht den Blender-Baum"),
        # Split like the shader and FSR above, and for the same reason: the theme half is provable on
        # this machine - the application reads back what its own writer produced, and a tokens change
        # that was not regenerated fails the self-check - while the parity half needs the upstream bpy
        # SDK, which is not in this tree.
        Deliverable("Erster Start: Theme aktiv + Selbstprüfung", 2.0, (
            "sculper/app/main.cc",
            "sculper/app/self_check.cc",
            "include/sculper/btheme_reader.h",
            "sculper/tests/test_app.cc",
        )),
        Deliverable("Erster Start: Parität intakt (bpy-SDK)", 2.0,
                    ("sculper/app/parity_check.cc",), "braucht den Fork-Build"),
    ]),
    Milestone("M2", "Kompatibilitäts- & Perf-Harness", 8, 4, [
        Deliverable("SDNA-Paritätsgate + Referenz", 4.0, (
            "tools/compat/sdna_hash.py", "sdna/ref-5.2.json",
        )),
        Deliverable("bpy-API-Oberfläche + Diff", 3.0, (
            "tools/compat/bpy_surface.py", "sdna/bpy-api-5.2.json",
        )),
        Deliverable("Performance-Vertrag + Harness", 3.0, (
            "bench/check_budgets.py", "bench/run_bench.py",
        )),
        Deliverable("CI-Gates", 2.0, (".github/workflows/quality.yml",)),
        Deliverable("Blenders Python-Testsuite im CI", 7.0, ("tests/python/README.md",)),
        Deliverable("Add-on-Korpus (40)", 6.0, ("tests/addons/corpus.json",)),
        Deliverable("Exporter-Golden-Files", 7.0, ("tests/exporters/golden.json",)),
    ]),
    Milestone("M3", "Sculper RHI + Residency", 16, 5, [
        Deliverable("Residency-Buchhaltung", 5.0, ("sculper/core/residency.h",)),
        Deliverable("Geräteklassifikation + Safe Mode", 3.0, ("sculper/core/device_profile.h",)),
        Deliverable("RHI-Kontrakt + Headless-Backend", 10.0, (
            "sculper/rhi/device.h", "sculper/rhi/null_device.cc",
        )),
        Deliverable("Vulkan-Backend", 20.0, ("sculper/rhi/vulkan/device_vulkan.cc",)),
        Deliverable("D3D12-Backend", 20.0, ("sculper/rhi/d3d12/device_d3d12.cc",)),
        Deliverable("GL-Fallback", 6.0, ("sculper/rhi/gl/device_gl.cc",)),
        Deliverable("PSO-Cache + Vorwärmen", 10.0, ("sculper/rhi/pso_cache.h",)),
        Deliverable("GPU-Timing/Instrumentierung", 6.0, ("sculper/rhi/gpu_timing.h",)),
    ]),
    Milestone("M4", "Sculper Graph + Quality-Governor", 12, 5, [
        Deliverable("Quality-Governor", 8.0, ("sculper/core/quality_governor.h",)),
        Deliverable("Frame-Graph: Reihenfolge, Culling, Zyklen", 8.0, ("sculper/graph/graph.h",)),
        Deliverable("Barrieren-Planung", 5.0, ("sculper/graph/execute.h",)),
        Deliverable("Pass-Ausführung über die RHI", 7.0, ("sculper/graph/submit.h",)),
        Deliverable("Transiente Ressourcen + Aliasing", 5.0, ("sculper/graph/transient.h",)),
        Deliverable("Budgetbewusste Einplanung", 12.0, ("sculper/graph/schedule.h",)),
        Deliverable("Entkopplung vom UI-Thread", 10.0, ("sculper/graph/async_frame.h",)),
        Deliverable("Performance-Overlay", 5.0, ("sculper/app/overlay.h",)),
    ]),
    Milestone("M5", "Sculper Geometry + Shading v1", 20, 7, [
        # Split, because the pipeline is four pieces that can be proven one at a time. The 40 weeks
        # do not move: 8 for the topology, 14 for triangulation and the render mesh, 18 for the
        # clusterizer and streaming. A single probe would credit all four the moment one existed.
        Deliverable("Geometrie-Pipeline: Topologie (Loops, Kanten, Normale)", 8.0, (
            "sculper/geometry/vec3.h",
            "sculper/geometry/mesh.h",
            "sculper/geometry/mesh.cc",
            "sculper/tests/test_mesh.cc",
        )),
        Deliverable("Geometrie-Pipeline: Triangulierung + Render-Mesh", 14.0, (
            "sculper/geometry/pipeline.h",
            "sculper/geometry/pipeline.cc",
            "sculper/tests/test_pipeline.cc",
        )),
        # The two pieces above are complete; the remaining 18 weeks are the clusterizer and the
        # streaming, which need a budget target (M5's exit criterion) to be measurable at all.
        Deliverable("Geometrie-Pipeline: Clusterizer + Streaming", 18.0, (
            "sculper/geometry/cluster.h",
            "sculper/geometry/cluster.cc",
            "sculper/geometry/streaming.h",
            "sculper/tests/test_cluster.cc",
        )),
        # Split, like the Draw-Layer in M6 and for the same reason: the roadmap's "Shading v1 (35)"
        # is a material model plus a shader, and only the first half can be proven without a GPU.
        Deliverable("Shading: Materialmodell + CPU-BRDF", 20.0, (
            "sculper/shading/material.h",
            "sculper/shading/material.cc",
            "sculper/tests/test_shading.cc",
        )),
        Deliverable("Shading: Shader + Golden-Images", 15.0, ("sculper/shading/pbr.hlsl",)),
        # Split like the shader above: the roadmap's 15 weeks are a filter and the proof that it is
        # sharp without ringing. The arithmetic over pixels is the part a test can settle today; the
        # GPU path and its golden images need the build slot. Crediting all 15 for a header would be
        # the kind of number this file exists to avoid.
        Deliverable("FSR-Upscaling: CPU-Referenz + Messung", 9.0, (
            "sculper/render/fsr.h",
            "sculper/render/fsr.cc",
            "sculper/render/image.cc",
            "sculper/tests/test_fsr.cc",
        )),
        Deliverable("FSR-Upscaling: GPU-Pfad + Golden-Images", 6.0, ("sculper/render/fsr.hlsl",)),
        Deliverable("Cluster-LOD", 25.0, (
            "sculper/geometry/cluster_lod.h",
            "sculper/geometry/cluster_lod.cc",
            "sculper/tests/test_lod.cc",
        )),
        Deliverable("Zielmarke 5 Mio. Tri @30 fps", 25.0, ("bench/results/m5/target.json",)),
    ]),
    Milestone("M6", "Sculper Shell (UI-Draw)", 20, 6, [
        Deliverable("Theme-System (Tokens bis Bytes)", 8.0, (
            "branding/theme/dist/btheme.bin", "include/sculper/btheme_offsets.h",
        )),
        # Split in two, because the roadmap's "Draw-Layer (60)" is a foundation plus every
        # editor's draw code, and only the first part can be finished without the editors -
        # crediting all 60 with one header would be the kind of number this file exists to avoid.
        # The 20 weeks of "Draw-Layer" are split in two, because a command list that nobody turns into
        # pixels is half a promise: 14 weeks for the list itself (ids, damage, batching), and 6 for the
        # consumer that makes the output visible on a machine with no GPU at all. The sum stays 20 and
        # the other 100 weeks of M6 do not move.
        Deliverable("Draw-Layer: Befehlsliste, Batching, Damage", 14.0,
                    ("sculper/shell/renderer.h", "sculper/shell/renderer.cc")),
        # The reference renderer for agents without a GPU, and the only place in this tree where a
        # triangle becomes a pixel: perspective-correct, depth-buffered, one light, OBJ in. It is what
        # makes `view.render` in the headless stream a picture instead of a claim.
        Deliverable("Headless-3D: Software-Rasterizer (Dreiecke, Tiefe, Licht, OBJ)", 6.0, (
            "sculper/render/cpu_raster.h", "sculper/render/cpu_raster.cc",
            "sculper/render/scene.h", "sculper/render/scene.cc",
            "sculper/geometry/obj.h", "sculper/geometry/obj.cc",
            "sculper/tests/test_cpu_raster.cc", "sculper/tests/test_scene.cc",
            "sculper/tests/test_obj.cc",
        )),
        # Split again, and for the same reason: the Outliner is one editor out of five, so it is
        # credited on its own and the other four stay open. The 40 weeks do not move; a single
        # header would have credited all five editors the moment the first one existed.
        Deliverable("Draw-Layer: Editor-Codes - Outliner (Zeilen, Sichtbarkeit, Hit-Test)", 10.0, (
            "sculper/shell/editors/outliner_draw.h", "sculper/shell/editors/outliner_draw.cc",
            "sculper/tests/test_outliner.cc",
        )),
        # Split again, because Properties is one editor out of the four that were left: the panels,
        # the widget kinds and the hit test are done, the viewport overlays, the node editors and the
        # timeline are not. 10 + 20 = 30, the 40 weeks of the editor codes do not move.
        Deliverable("Draw-Layer: Editor-Codes - Properties (Panels, Widgets, zwei Spalten)", 10.0, (
            "sculper/shell/editors/properties_draw.h",
            "sculper/shell/editors/properties_draw.cc",
            "sculper/tests/test_properties.cc",
        )),
        # Split once more: the viewport overlays are the third editor out of five and they are the
        # largest of the three that were left - a header strip, the axis gizmo, the selection cursor
        # and the object handles all live in one pass. 8 of the 20 weeks are earned here, the node
        # editors and the timeline keep the remaining 12. The 40 weeks of the editor codes still do
        # not move: 10 + 10 + 8 + 12 = 40.
        Deliverable("Draw-Layer: Editor-Codes - Viewport (Kopfzeile, Gizmo, Cursor, Handles)", 8.0, (
            "sculper/shell/editors/viewport_draw.h",
            "sculper/shell/editors/viewport_draw.cc",
            "sculper/tests/test_viewport.cc",
        )),
        # And once more: the node editor is the fourth of the five, and the first with a camera -
        # pan, zoom, boxes, sockets and bezier links - which is why it takes 7 of the remaining 12
        # weeks. The timeline keeps 5. 10 + 10 + 8 + 7 + 5 = 40, the editor codes do not move.
        Deliverable("Draw-Layer: Editor-Codes - Node-Editor (Kamera, Sockets, Kurven)", 7.0, (
            "sculper/shell/editors/nodes_draw.h",
            "sculper/shell/editors/nodes_draw.cc",
            "sculper/tests/test_nodes.cc",
        )),
        Deliverable("Draw-Layer: Editor-Codes - Timeline (Lineal, Kanäle, Keys, Playhead)", 5.0, (
            "sculper/shell/editors/timeline_draw.h",
            "sculper/shell/editors/timeline_draw.cc",
            "sculper/tests/test_timeline.cc",
        )),
        # Text/Fonts is split for the same reason as the draw layer: decoding, packing and line
        # breaking are finished and proven, the rasteriser is not written at all. The 20 weeks
        # stay the same; the credit follows the files.
        Deliverable("Text/Fonts: UTF-8, Atlas-Packer, Umbruch + Ausrichtung", 8.0,
                    ("sculper/shell/text/font.h", "sculper/shell/text/font.cc",
                     "sculper/tests/test_text.cc")),
        # The last 12 weeks of Text/Fonts, in the order they can be proven: the reader and the
        # rasteriser are arithmetic over a byte buffer, the glyph cache needs a Font behind them,
        # and the distance field needs a shader to be worth anything.
        Deliverable("Text/Fonts: TrueType - Tabellen, Outlines, Rasterung", 8.0, (
            "sculper/shell/text/raster.h", "sculper/shell/text/raster.cc",
            "sculper/tests/test_raster.cc", "sculper/tests/ttf_builder.h",
        )),
        # The cache and the atlas in one class, because the layout asks for metrics *and* regions
        # for every glyph of every label: without a cache a glyph is rasterised two or three times
        # per frame. A glyph that does not fit keeps its advance - a hole of the right width.
        Deliverable("Text/Fonts: Glyph-Cache + Font-Adapter", 2.0, (
            "sculper/shell/text/ttf_font.h", "sculper/shell/text/ttf_font.cc",
            "sculper/tests/test_ttf_font.cc",
        )),
        # The last two weeks of Text/Fonts. A field is built from coverage, so it inherits a
        # rasteriser that is checked against analytic areas; the sampler is the reference a shader
        # has to match, and it runs on the CPU because the repo has no shader language yet.
        Deliverable("Text/Fonts: SDF-Atlas", 2.0, (
            "sculper/shell/text/sdf.h", "sculper/shell/text/sdf.cc",
            "sculper/tests/test_sdf.cc",
        )),
        # Split like the draw layer and the text stack: the keymap *mechanism* is finished and
        # verified against the reference, the platform event sources are not written at all. The
        # 17 weeks stay the same; the credit follows the files.
        Deliverable("Eingabe + Keymaps: Kern (Events, Matching, Stack, Gesten)", 5.0, (
            "sculper/shell/input/keymap.h", "sculper/shell/input/dispatch.h",
            "sculper/tests/test_keymap.cc", "sculper/tests/test_dispatch.cc",
        )),
        # The other 3 weeks of the original 8: the factory keymaps themselves and the dump that
        # proves they are Blender's. Split out because "the mechanism exists" and "the data is
        # identical to the reference" are two different claims, and only the second can be diffed.
        Deliverable("Eingabe + Keymaps: Standard-Keymaps + Dump-Abgleich", 3.0, (
            "sculper/shell/input/default_keymaps.h", "sculper/shell/input/keymap_dump.h",
            "sculper/tests/test_default_keymaps.cc", "sdna/keymap-5.2.json",
            "tools/compat/keymap_dump.py", "tools/compat/gen_default_keymaps.py",
        )),
        # Split like the others: the arithmetic is finished and proven at all seven scales, the
        # per-monitor switch and the re-layout of every editor are not written. 15 weeks stay 15.
        Deliverable("DPI-Skalierung: Kern (Faktoren, Snap, Verteilung, Monitore)", 6.0, (
            "sculper/shell/scaling.h", "sculper/tests/test_scaling.cc",
        )),
        Deliverable("DPI-Skalierung: Per-Monitor-Wechsel (Plan, Hysterese, Klemmung)", 4.0,
                    ("sculper/shell/scaling_reflow.h", "sculper/tests/test_reflow.cc")),
        Deliverable("DPI-Skalierung: Neu-Layout aller Editoren beim Skalierungswechsel", 5.0,
                    ("sculper/shell/editors/reflow_draw.cc",)),
        # The 9 weeks of "platform event sources" are now three deliverables: the two platform
        # translations (finished), IME and tablets (not written). Sum unchanged.
        Deliverable("Plattform-Ereignisquellen: Win32/X11 auf den gemeinsamen Event-Typ", 4.0,
                    ("sculper/shell/input/platform_events.h", "sculper/tests/test_platform.cc")),
        Deliverable("Eingabemethoden (IME): Komposition, Kandidatenfenster, Dead Keys", 2.5,
                    ("sculper/shell/input/ime.h", "sculper/tests/test_ime.cc")),
        Deliverable("Tablets, Stifte und 3D-Mäuse (NDOF): Druck, Neigung, Radierer", 2.5, (
            "sculper/shell/input/tablet.h", "sculper/shell/input/ndof.h",
            "sculper/tests/test_tablet.cc", "sculper/tests/test_ndof.cc",
        )),
    ]),
    Milestone("M7", "Plugin-Host, Installer, Signierung", 14, 5, [
        Deliverable("MSIX-Identität + Assets", 7.0, (
            "packaging/msix/AppxManifest.xml", "tools/packaging/msix.py",
        )),
        Deliverable("Signierkette (ohne Zertifikat)", 6.0, (
            "tools/packaging/sign.py", "tools/packaging/release.py",
        )),
        Deliverable("Release-Job", 5.0, (".github/workflows/release.yml",)),
        # Split: the protocol, the call table and the refusals are arithmetic over bytes and are
        # proven by a test with two arrays. The process boundary needs a real child, a real pipe and
        # a watchdog, and it is not built here - so it does not count here.
        Deliverable("Plugin-Protokoll + Call-Table", 18.0, (
            "sculper/plugins/host.h", "sculper/plugins/host.cc",
            "sculper/tests/test_plugins.cc",
        )),
        # The bridge, split by what one machine can prove: a POSIX child process on two pipes is
        # testable here (and its call cost is measured), while the Windows named-pipe bridge, a
        # watchdog for a plugin that is alive but silent, and a sandbox for what it may touch are not.
        Deliverable("Plugin-Pipe + Kindprozess-Start (POSIX)", 4.5, (
            "sculper/plugins/pipe.h", "sculper/plugins/pipe.cc",
            "sculper/tests/test_pipe.cc", "sculper/tests/plugin_echo.cc",
        )),
        # The sequence as an object: start, read the HELLO, negotiate, and only then call. It was
        # written five times by hand across `test_pipe`, `test_launcher` and `test_supervisor`, which
        # is why it counts on its own - the deadlines (announcement, call) and the idempotent close
        # only exist across those four parts and had no test that could fail.
        Deliverable("Plugin-Session: Startsequenz, Deadlines, Close", 0.5, (
            "sculper/plugins/session.h", "sculper/plugins/session.cc",
            "sculper/tests/test_session.cc",
        )),
        # The watchdog is provable on this machine (a child stopped with SIGSTOP is alive and silent
        # without any hardware), so it counts; the Windows bridge and the sandbox do not.
        Deliverable("Plugin-Watchdog + Neustart (POSIX)", 4.0, (
            "sculper/plugins/supervisor.h", "sculper/plugins/supervisor.cc",
            "sculper/tests/test_supervisor.cc",
        )),
        # The sandbox is testable here because rlimits are the kernel's, not Windows'. File-system and
        # network isolation, and the same numbers in a Windows job object, are not.
        Deliverable("Plugin-Sandbox: rlimits (POSIX)", 1.5, (
            "sculper/plugins/sandbox.h", "sculper/plugins/sandbox.cc",
            "sculper/tests/test_sandbox.cc", "sculper/tests/plugin_greedy.cc",
        )),
        # The Windows bridge is a file of its own and it is testable in the one way this machine can
        # test it: it has to compile and link under the Windows ABI for two architectures, and the
        # pipe suite runs on the Windows runner. What is *not* there is the second half of the item -
        # the same numbers as a job object, and a plugin that may not read every file the user can
        # read. That is 0.5 and it stays open.
        Deliverable("Plugin-Bridge Win32 (Named Pipes, Handle-Vererbung)", 1.0, (
            "sculper/plugins/named_pipe.cc",
        )),
        # The job object is the Windows answer to rlimits and is testable where Windows is: the
        # runner executes the same suite, which asks the kernel for a memory budget, a CPU budget and
        # "one process only". What is left is the isolation neither platform has: a plugin may still
        # read every file the user can read and open a socket.
        # Split 0.2 / 0.3 by size, not by convenience: the job object is one file with one mapping
        # table, the isolation is a second sandbox on two platforms.
        Deliverable("Job-Objekt-Zahlen (Windows)", 0.2, (
            "sculper/plugins/sandbox_win.cc",
        )),
        Deliverable("Datei-/Netz-Isolation", 0.3, (
            "sculper/plugins/isolation.cc",
        )),
        # The installer and the updater, split by what is proven and what is not. The script's
        # invariants are checked and mutated in tests, and the real Inno compiler builds it on a
        # Windows runner - but signing it, installing on a foreign machine and uninstalling again is
        # a manual runbook, and it is not counted here.
        Deliverable("Installer (Inno Setup) + Prüfung", 5.0, (
            "packaging/installer/setup.iss", "packaging/installer/identity.json",
            "tools/packaging/installer.py", "tools/packaging/test_installer.py",
        )),
        # Channels, version ordering, verified downloads, state and rollback target: all decided in
        # Python and all tested. The signature check is *built* here and run on Windows; the update
        # UI and delta updates do not exist.
        Deliverable("Updater: Kanäle, Prüfsumme, Rollback", 6.0, (
            "tools/packaging/updater.py", "tools/packaging/test_updater.py",
        )),
        # The difference format itself: encoder, decoder and the updater's use of it - all provable
        # here, because a patch is bytes. What is not: streaming patches for multi-gigabyte assets.
        Deliverable("Delta-Updates (Format + Updater)", 2.0, (
            "tools/packaging/delta.py", "tools/packaging/test_delta.py",
        )),
        # Chains are the part that makes the format usable across a release history: hops between
        # neighbouring builds, a shortest-path search in the updater, and a declared result for every
        # hop so that an intermediate state is never the one thing nobody checks. All of it is bytes
        # and arithmetic over bytes, so all of it is provable here - including the way the generator
        # and the updater are tested against each other. What is not: streaming a chain over a
        # multi-gigabyte asset.
        Deliverable("Delta-Ketten über mehrere Versionen", 1.0, (
            "tools/packaging/delta_set.py", "tools/packaging/test_delta_set.py",
        )),
        # The AppContainer: prepared by the parent, attached at creation, proven by the child's own
        # token and by a file it may not open. The per-plugin profile now exists as a derivation that
        # narrows the shared default (all 31 capability sets checked); what is still missing is the
        # picker broker a plugin would need to ask for a path, and that is not part of these weeks.
        Deliverable("AppContainer-Isolation (Windows)", 1.5, (
            "sculper/plugins/isolation_win.cc",
        )),
        # macOS was the last platform with a sentence instead of a mechanism. `sandbox_init` with an
        # SBPL profile is deprecated and still the only unprivileged self-confinement there is.
        Deliverable("Isolation macOS (sandbox_init, SBPL)", 1.0, (
            "sculper/plugins/isolation.cc",
        )),
        # The signature check was the one item in this milestone whose proof needed Windows: the tool
        # is `signtool` and the trust store is Windows'. It runs there now, on the installer the CI
        # builds - signed with a throwaway certificate and accepted, with appended bytes and unsigned
        # both refused - through the updater's own code path, with `signtool` on PATH.
        Deliverable("Signaturprüfung ausgeführt (Windows, Wegwerf-Zertifikat)", 1.0, (
            "tools/packaging/signature_probe.py", "tools/packaging/test_signature_probe.py",
            ".github/workflows/quality.yml",
        )),
        # The update panel is a view model, not a dialog: which fact may be shown in which state, a
        # progress that only moves forward, "ready" only with a verified signature, and the buttons that
        # would actually work. That half is text and numbers, so it is provable here; the drawing side
        # reuses the shell's draw layer and adds no rule of its own.
        Deliverable("Update-Oberfläche (Panel als View-Modell)", 1.0, (
            "sculper/app/update_surface.h", "sculper/app/update_surface.cc",
            "sculper/tests/test_update_surface.cc",
        )),
        # The install/uninstall runbook, executed on a fresh Windows runner: silent install into an
        # empty directory, every promise the script makes checked, silent uninstall, and the counter
        # check that settings survive while everything installed is gone. What that run found - the
        # `InstallDir`/`Version` values outliving the installation - is fixed in the script.
        Deliverable("Installieren/Deinstallieren ausgeführt (frischer Runner)", 1.0, (
            "packaging/installer/setup.iss", ".github/workflows/quality.yml",
        )),
        # What is left: a machine this repository does not own, and the Store submission.
        Deliverable("Fremde Maschine + Store-Einreichung", 2.5, (
            "tools/packaging/test_installer_windows.py",
        )),
    ]),
    Milestone("M8", "Parity-Hardening & 1.0 LTS", 12, 8, [
        Deliverable("Parity-Hardening", 40.0, ("bench/results/m8/parity.json",)),
        Deliverable("Zwei Upstream-Syncs", 20.0, ("docs/upstream-syncs.md",)),
        Deliverable("Performance-Hardening", 20.0, ("bench/results/m8/perf.json",)),
        Deliverable("LTS-Dokumentation", 16.0, ("docs/lts/README.md",)),
    ]),
)


def roadmap_milestones(path: Path = ROADMAP) -> dict[str, tuple[int, int]]:
    """Milestone id -> (weeks, team) from the overview table. G1 has no team and is skipped."""
    found: dict[str, tuple[int, int]] = {}
    pattern = re.compile(
        r"^\|\s*\*\*(M\d)\*\*\s*\|[^|]*\|\s*(\d+)\s*(?:Wo|Weeks)\s*\|\s*(\d+)\s*\|"
    )
    for line in path.read_text(encoding="utf-8").splitlines():
        match = pattern.match(line)
        if match:
            found[match.group(1)] = (int(match.group(2)), int(match.group(3)))
    return found


def weight_mismatches(path: Path = ROADMAP) -> list[str]:
    """Milestones whose deliverable weights do not add up to weeks x team."""
    roadmap = roadmap_milestones(path)
    problems: list[str] = []
    for milestone in PLAN:
        expected = roadmap.get(milestone.id)
        if expected is None:
            problems.append(f"{milestone.id}: not in the roadmap table")
            continue
        weeks, team = expected
        if (weeks, team) != (milestone.weeks, milestone.team):
            problems.append(
                f"{milestone.id}: roadmap says {weeks} weeks x {team}, estimate says "
                f"{milestone.weeks} x {milestone.team}"
            )
        if abs(milestone.estimated - milestone.weight) > 1e-9:
            problems.append(
                f"{milestone.id}: deliverables sum to {milestone.estimated:g}, "
                f"roadmap says {milestone.weight:g}"
            )
    return problems


# The §1.1 table in the roadmap. Writing it by hand is how it said 30,7 % while the tool said 35,9 %:
# a claimed number that no run produces is a number that rots. `--write` derives the rows from the
# plan and `--check` compares them, so the table is a measurement and not a memory.
TABLE_ROW = re.compile(
    r"^\|\s*(M\d)\s*\|\s*(?P<title>[^|]+?)\s*\|\s*(?P<weight>\d+)\s*\|\s*"
    r"(?P<done>[\d,]+)\s*\|\s*\*\*(?P<percent>[\d,]+)\s*%\*\*\s*\|$"
)
TABLE_TOTAL = re.compile(
    r"^\|\s*\|\s*\*\*gesamt\*\*\s*\|\s*\*\*(?P<weight>\d+)\*\*\s*\|\s*"
    r"\*\*(?P<done>[\d,]+)\*\*\s*\|\s*\*\*(?P<percent>[\d,]+)\s*%\*\*\s*\|$"
)


def german(value: float, places: int = 1) -> str:
    """German decimal comma, because the table sits in a German document."""
    return f"{value:.{places}f}".replace(".", ",")


def parse_documented(line: str) -> tuple[float, float, float] | None:
    """(weight, done, percent) from a §1.1 row, or None for a line that is not one."""
    match = TABLE_TOTAL.match(line)
    if match:
        return (float(match.group("weight")), float(match.group("done").replace(",", ".")),
                float(match.group("percent").replace(",", ".")))
    match = TABLE_ROW.match(line)
    if match:
        return (float(match.group("weight")), float(match.group("done").replace(",", ".")),
                float(match.group("percent").replace(",", ".")))
    return None


def documented_table(path: Path = ROADMAP) -> tuple[dict[str, tuple[float, float, float]],
                                                     tuple[float, float, float] | None]:
    """What the roadmap's §1.1 table claims: per milestone and for the total."""
    per_milestone: dict[str, tuple[float, float, float]] = {}
    total: tuple[float, float, float] | None = None
    for line in path.read_text(encoding="utf-8").splitlines():
        values = parse_documented(line)
        if values is None:
            continue
        match = TABLE_ROW.match(line)
        if match:
            per_milestone[match.group(1)] = values
        else:
            total = values
    return per_milestone, total


def table_drift(path: Path = ROADMAP, summary: dict | None = None) -> list[str]:
    """Rows of the §1.1 table that disagree with a fresh computation."""
    claimed, claimed_total = documented_table(path)
    measured = summary if summary is not None else summarise()
    problems: list[str] = []
    for milestone in measured["milestones"]:
        row = claimed.get(milestone["id"])
        if row is None:
            problems.append(f"{milestone['id']}: missing from the §1.1 table")
            continue
        weight, done, percent = row
        if weight != milestone["weight"]:
            problems.append(f"{milestone['id']}: table says weight {weight:g}, "
                            f"the plan says {milestone['weight']:g}")
        if abs(done - milestone["done"]) > 0.05 or abs(percent - milestone["percent"]) > 0.05:
            problems.append(f"{milestone['id']}: table says {done:g} ({percent:g} %), "
                            f"measured {milestone['done']:g} ({milestone['percent']:g} %)")
    if claimed_total is None:
        problems.append("the §1.1 table has no total row")
    else:
        weight, done, percent = claimed_total
        if weight != measured["total_weight"]:
            problems.append(f"total: table says weight {weight:g}, measured {measured['total_weight']:g}")
        if abs(done - measured["done_weight"]) > 0.05 or abs(percent - measured["percent"]) > 0.05:
            problems.append(f"total: table says {done:g} ({percent:g} %), "
                            f"measured {measured['done_weight']:g} ({measured['percent']:g} %)")
    return problems


def write_table(path: Path = ROADMAP, summary: dict | None = None) -> list[str]:
    """Rewrites the §1.1 rows from a fresh computation; returns the lines that changed."""
    measured = summary if summary is not None else summarise()
    by_id = {milestone["id"]: milestone for milestone in measured["milestones"]}
    changed: list[str] = []
    rows: list[str] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        milestone_match = TABLE_ROW.match(line)
        total_match = TABLE_TOTAL.match(line)
        if milestone_match:
            milestone = by_id.get(milestone_match.group(1))
            if milestone is None:
                rows.append(line)
                continue
            new = (f"| {milestone['id']} | {milestone['title']} | {milestone['weight']:.0f} | "
                   f"{german(milestone['done'])} | **{german(milestone['percent'])} %** |")
            if new != line:
                changed.append(new)
            rows.append(new)
        elif total_match:
            new = (f"| | **gesamt** | **{measured['total_weight']:.0f}** | "
                   f"**{german(measured['done_weight'])}** | **{german(measured['percent'])} %** |")
            if new != line:
                changed.append(new)
            rows.append(new)
        else:
            rows.append(line)
    path.write_text("\n".join(rows) + "\n", encoding="utf-8")
    return changed


def summarise(root: Path = ROOT) -> dict:
    milestones = []
    total_weight = 0.0
    total_done = 0.0
    for milestone in PLAN:
        done = milestone.done_weight(root)
        total_weight += milestone.weight
        total_done += done
        milestones.append({
            "id": milestone.id,
            "title": milestone.title,
            "weight": milestone.weight,
            "done": round(done, 2),
            "percent": round(milestone.percent(root), 1),
            "items": [
                {
                    "name": item.name,
                    "weight": item.weight,
                    "done": item.done(root),
                    "probes": list(item.probes),
                }
                for item in milestone.deliverables
            ],
        })
    return {
        "total_weight": total_weight,
        "done_weight": round(total_done, 2),
        "percent": round(100.0 * total_done / total_weight, 1) if total_weight else 0.0,
        "milestones": milestones,
    }


def render(summary: dict) -> str:
    lines = [f"{'ID':4s} {'Meilenstein':38s} {'Gewicht':>8s} {'fertig':>8s} {'%':>6s}"]
    for milestone in summary["milestones"]:
        lines.append(
            f"{milestone['id']:4s} {milestone['title'][:38]:38s} "
            f"{milestone['weight']:8.0f} {milestone['done']:8.1f} {milestone['percent']:6.1f}"
        )
        for item in milestone["items"]:
            mark = "x" if item["done"] else " "
            lines.append(f"     [{mark}] {item['name']} ({item['weight']:g})")
    lines.append("")
    lines.append(
        f"{'':4s} {'gesamt':38s} {summary['total_weight']:8.0f} "
        f"{summary['done_weight']:8.1f} {summary['percent']:6.1f}"
    )
    lines.append("")
    lines.append("Gewicht = Personenwochen aus docs/08; [x] = die genannten Dateien existieren.")
    lines.append("Nicht gemessen: Qualität des Codes, G1 (Rechtsprüfung), Richtigkeit des Plans.")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--json", action="store_true", help="machine-readable output")
    parser.add_argument("--check", action="store_true",
                        help="verify that the estimate still matches the roadmap and the §1.1 table")
    parser.add_argument("--write", action="store_true",
                        help="rewrite the §1.1 table in the roadmap from a fresh computation")
    arguments = parser.parse_args(argv)

    if arguments.write:
        for line in write_table():
            print(f"wrote: {line}")
        print(f"§1.1 table matches the plan ({len(PLAN)} milestones, "
              f"{summarise()['percent']:.1f} %)")
        return 0

    problems = weight_mismatches()
    if arguments.check:
        problems.extend(table_drift())
    if arguments.check:
        for problem in problems:
            print(f"MISMATCH {problem}")
        if problems:
            return 1
        print(f"estimate matches the roadmap ({len(PLAN)} milestones)")
        return 0

    if arguments.json:
        print(json.dumps(summarise(), indent=1, ensure_ascii=False))
    else:
        print(render(summarise()))
    for problem in problems:
        print(f"\nMISMATCH {problem}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
