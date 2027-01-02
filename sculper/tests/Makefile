# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Standalone build for the Sculper core tests. It exists so the CI can verify the core
# logic with nothing but a C++20 compiler, before (and independently of) the full CMake
# build that needs the upstream Blender tree.

CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion
# `override`: die CI reicht eigene `CXXFLAGS` auf der Kommandozeile herein (ASan/UBSan-Build), und
# eine Kommandozeilen-Variable überschreibt jedes `+=` im Makefile. Ohne `override` fände
# `deflate.cc` dort `miniz.h` nicht - genau das ist im ersten CI-Lauf passiert.
override CXXFLAGS += -isystem $(MINIZ)
THREADS  ?= -pthread
# The window backend is Win32; only a Windows build has to link the platform libraries.
WINLIBS  ?=
CORE      = ../core
RHI       = ../rhi
GRAPH     = ../graph
SHELLDIR  = ../shell
GEOMETRY  = ../geometry
SHADING   = ../shading
PLUGINS   = ../plugins
APP       = ../app
RENDER    = ../render
INCLUDE   = ../../include
BUILD     = build
# miniz: der einzige fremde Code, der kompiliert wird. Als `-isystem`, damit seine Header nicht
# gegen unsere `-Werror`-Regeln antreten, und mit `-w` beim Übersetzen, weil fremder Code nicht an
# einer Regel scheitern darf, für die er nicht geschrieben wurde.
MINIZ     = ../../vendor/miniz
DEFLATE   = $(SHELLDIR)/deflate.cc $(BUILD)/miniz.o $(BUILD)/miniz_tdef.o $(BUILD)/miniz_tinfl.o

.PHONY: all test sim core clean

all: test sim core

$(BUILD):
	mkdir -p $(BUILD)

# Die drei Übersetzungsschritte des Kompressors. Getrennt, nicht zusammengelegt: zwei C-Dateien in
# eine Übersetzungseinheit zu kleben ist eine Änderung an fremdem Code, die man später nicht mehr
# sieht.
$(BUILD)/miniz.o: $(MINIZ)/miniz.c $(MINIZ)/miniz.h | $(BUILD)
	$(CXX) -std=c++20 -O2 -w -I$(MINIZ) -c $< -o $@

$(BUILD)/miniz_tdef.o: $(MINIZ)/miniz_tdef.c $(MINIZ)/miniz_tdef.h $(MINIZ)/miniz.h | $(BUILD)
	$(CXX) -std=c++20 -O2 -w -I$(MINIZ) -c $< -o $@

$(BUILD)/miniz_tinfl.o: $(MINIZ)/miniz_tinfl.c $(MINIZ)/miniz_tinfl.h $(MINIZ)/miniz.h | $(BUILD)
	$(CXX) -std=c++20 -O2 -w -I$(MINIZ) -c $< -o $@

$(BUILD)/test_quality_governor: test_quality_governor.cc $(CORE)/quality_governor.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_quality_governor.cc $(CORE)/quality_governor.cc

# The editable mesh: vertices, n-gon polygons, and the loops and edges derived from them. Pure
# topology and arithmetic - no GPU, no window, no file. M5's first piece.
$(BUILD)/test_mesh: test_mesh.cc $(GEOMETRY)/mesh.cc $(GEOMETRY)/mesh.h $(GEOMETRY)/vec3.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_mesh.cc $(GEOMETRY)/mesh.cc

# Triangulation and the render mesh: ear clipping on the face's own plane, two shading modes, one
# buffer layout. Geometry and arithmetic only - no GPU, no window, no file.
$(BUILD)/test_pipeline: test_pipeline.cc $(GEOMETRY)/pipeline.cc $(GEOMETRY)/pipeline.h $(GEOMETRY)/mesh.cc $(GEOMETRY)/mesh.h $(GEOMETRY)/vec3.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_pipeline.cc $(GEOMETRY)/pipeline.cc $(GEOMETRY)/mesh.cc

# The clusterizer and the streaming cut: cluster growth by shared edges, spheres and normal cones,
# then the per-frame page cut and its slot table. Geometry and arithmetic only - no GPU, no window,
# no file, and the frame path allocates nothing.
$(BUILD)/test_cluster: test_cluster.cc $(GEOMETRY)/cluster.cc $(GEOMETRY)/cluster.h $(GEOMETRY)/streaming.h $(GEOMETRY)/pipeline.cc $(GEOMETRY)/pipeline.h $(GEOMETRY)/mesh.cc $(GEOMETRY)/mesh.h $(GEOMETRY)/vec3.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_cluster.cc $(GEOMETRY)/cluster.cc $(GEOMETRY)/pipeline.cc $(GEOMETRY)/mesh.cc

# The LOD chain: vertex clustering, a measured error per level, and the page tree the streaming cut
# already understands. Build-time code - it allocates, and it never runs in a frame.
$(BUILD)/test_lod: test_lod.cc $(GEOMETRY)/cluster_lod.cc $(GEOMETRY)/cluster_lod.h $(GEOMETRY)/tri_index.cc $(GEOMETRY)/tri_index.h $(GEOMETRY)/cluster.cc $(GEOMETRY)/cluster.h $(GEOMETRY)/streaming.h $(GEOMETRY)/pipeline.cc $(GEOMETRY)/pipeline.h $(GEOMETRY)/mesh.cc $(GEOMETRY)/mesh.h $(GEOMETRY)/vec3.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_lod.cc $(GEOMETRY)/cluster_lod.cc $(GEOMETRY)/tri_index.cc $(GEOMETRY)/cluster.cc $(GEOMETRY)/pipeline.cc $(GEOMETRY)/mesh.cc

# The material model, its 64-byte uniform block and the BRDF - on the CPU, because a normalisation
# that is wrong is wrong in the equation and not in the driver. No GPU, no window, no file.
$(BUILD)/test_shading: test_shading.cc $(SHADING)/material.cc $(SHADING)/material.h $(GEOMETRY)/vec3.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_shading.cc $(SHADING)/material.cc

# The plugin protocol and the host's call table: frames, capability checks before a send, call ids
# that are never reused, and timeouts decided by the caller's clock. Bytes and arithmetic only - the
# process boundary is the next piece, and it is the one that needs a real pipe.
$(BUILD)/test_plugins: test_plugins.cc $(PLUGINS)/host.cc $(PLUGINS)/host.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_plugins.cc $(PLUGINS)/host.cc

# The process boundary: a real child process on the other end of a pipe. plugin_echo is the minimal
# plugin (announces itself, answers every call with the payload + 1, exits on EOF); test_pipe starts
# it for real. POSIX only - the Windows bridge is a named-pipe file that does not exist yet.
$(BUILD)/plugin_echo: plugin_echo.cc $(PLUGINS)/host.cc $(PLUGINS)/host.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ plugin_echo.cc $(PLUGINS)/host.cc

$(BUILD)/test_pipe: test_pipe.cc $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_echo | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_pipe.cc $(PLUGINS)/pipe.cc $(PLUGINS)/isolation.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc

# The watchdog: what to do about a plugin that is alive and silent. The state machine is driven by a
# scripted link (every millisecond written down) and then by a real child process stopped with
# SIGSTOP - alive, holding its pipe, never answering again.
$(BUILD)/test_supervisor: test_supervisor.cc $(PLUGINS)/supervisor.cc $(PLUGINS)/supervisor.h $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_echo | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_supervisor.cc $(PLUGINS)/supervisor.cc $(PLUGINS)/pipe.cc $(PLUGINS)/isolation.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc

# The sandbox: a real plugin that really misbehaves (allocates, writes, spins, opens descriptors) and
# is stopped by the kernel. rlimits, not a jail - see sculper/plugins/sandbox.h for what is open.
$(BUILD)/plugin_greedy: plugin_greedy.cc $(PLUGINS)/host.cc $(PLUGINS)/host.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ plugin_greedy.cc $(PLUGINS)/host.cc

$(BUILD)/test_sandbox: test_sandbox.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_greedy | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_sandbox.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/pipe.cc $(PLUGINS)/isolation.cc $(PLUGINS)/host.cc

# The second sandbox: what a plugin may reach. The tests fork, put the policy in force, and then
# really open, really create and really `socket()` - with the same three operations done unconfined in
# the parent first, so a denial cannot be an accident of a missing file.
$(BUILD)/test_isolation: test_isolation.cc $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_echo | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_isolation.cc $(PLUGINS)/isolation.cc $(PLUGINS)/pipe.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc

# Device classification follows the hardware-lab table in docs/04 §5.1; porting it to a machine
# without a GPU is the point - the rules are plain arithmetic, not driver queries.
$(BUILD)/test_device_profile: test_device_profile.cc $(CORE)/device_profile.cc $(CORE)/device_profile.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_device_profile.cc $(CORE)/device_profile.cc

# The shell's draw layer: quads, batching, damage. Its tests compare command streams rather than
# pixels, which is the only way to see that a screen costs three draw calls and not three hundred.
$(BUILD)/test_renderer: test_renderer.cc $(SHELLDIR)/renderer.cc $(SHELLDIR)/renderer.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_renderer.cc $(SHELLDIR)/renderer.cc

# Text: decoding, the atlas shelf packer and the wrap loop, against a synthetic fixed-width font.
# No rasteriser: the pen, the baseline and the line breaks are checked as numbers, so the same test
# can later run against a real font without changing an expectation.
$(BUILD)/test_text: test_text.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_text.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/renderer.cc

$(BUILD)/test_keymap: test_keymap.cc $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/keymap.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_keymap.cc $(SHELLDIR)/input/keymap.cc

$(BUILD)/test_scaling: test_scaling.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_scaling.cc $(SHELLDIR)/scaling.cc

$(BUILD)/test_default_keymaps: test_default_keymaps.cc $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/default_keymaps.h $(SHELLDIR)/input/default_keymaps.inc $(SHELLDIR)/input/keymap_dump.cc $(SHELLDIR)/input/keymap_dump.h $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/keymap.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_default_keymaps.cc $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/keymap_dump.cc $(SHELLDIR)/input/keymap.cc

# The factory keymaps and their JSON dump: the diff against sdna/keymap-5.2.json runs on this.
$(BUILD)/test_tablet: test_tablet.cc $(SHELLDIR)/input/tablet.cc $(SHELLDIR)/input/tablet.h $(SHELLDIR)/input/platform_events.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/input/keymap.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_tablet.cc $(SHELLDIR)/input/tablet.cc $(SHELLDIR)/input/platform_events.cc $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/scaling.cc

$(BUILD)/test_ndof: test_ndof.cc $(SHELLDIR)/input/ndof.cc $(SHELLDIR)/input/ndof.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_ndof.cc $(SHELLDIR)/input/ndof.cc

# Pens and 3D mice: pressure, tilt, the palm, and the dead zone that lets the viewport idle.
$(BUILD)/test_ime: test_ime.cc $(SHELLDIR)/input/ime.cc $(SHELLDIR)/input/ime.h $(SHELLDIR)/input/keymap.h $(SHELLDIR)/scaling.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_ime.cc $(SHELLDIR)/input/ime.cc

# The IME: composition, dead keys, candidate placement. No platform header, no window.
$(BUILD)/test_platform: test_platform.cc $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/input/platform_events.cc $(SHELLDIR)/input/platform_events.h $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/keymap.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_platform.cc $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/input/platform_events.cc $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/scaling.cc

# The platform seam: Win32 messages and X11 events to `Event`. Needs the key tables and the scaler.
$(BUILD)/test_reflow: test_reflow.cc $(SHELLDIR)/scaling_reflow.cc $(SHELLDIR)/scaling_reflow.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_reflow.cc $(SHELLDIR)/scaling_reflow.cc $(SHELLDIR)/scaling.cc

# The editor relayout: five editors, seven scales, and the rectangles they produce. No window and no
# GPU - a 250 % layout is arithmetic over a logical rectangle.
$(BUILD)/test_editor_layout: test_editor_layout.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/reflow_draw.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_editor_layout.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/renderer.cc

# TrueType: the tables, the outlines, the flattening and the scanline rasteriser. The font is
# written by the test itself (ttf_builder.h), so no font file and no licence question.
$(BUILD)/test_raster: test_raster.cc ttf_builder.h $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/raster.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_raster.cc $(SHELLDIR)/text/raster.cc

# A font file as a `Font`: metrics, the glyph cache, the atlas, and what a refusal looks like. Needs
# the layout stack and the display list on top of the rasteriser, plus the same builder-written font.
$(BUILD)/test_ttf_font: test_ttf_font.cc ttf_builder.h $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/text/ttf_font.h $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_ttf_font.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/renderer.cc

# Signed distance fields: exact on a straight edge, bounded at a corner, and a sampler that is the
# reference the shader has to match. Needs the rasteriser (the truth the field is built from) and the
# adapter (a real glyph's coverage).
$(BUILD)/test_sdf: test_sdf.cc ttf_builder.h $(SHELLDIR)/text/sdf.cc $(SHELLDIR)/text/sdf.h $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_sdf.cc $(SHELLDIR)/text/sdf.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/renderer.cc

# The Outliner: ten thousand rows, one window of them, and a hit test that has to agree with the draw.
# Needs the text stack because the labels are laid out with it, and the relayout because the layer id
# comes from the editor enum.
$(BUILD)/test_outliner: test_outliner.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/outliner_draw.h $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/reflow_draw.h $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_outliner.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/renderer.cc

# The Properties editor: panels of rows, one or two columns, and a hit test that is the same layout
# as the draw. Needs the text stack (labels go through it) and the scaler.
$(BUILD)/test_properties: test_properties.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/properties_draw.h $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_properties.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/renderer.cc

# The Viewport editor: header strip, axis gizmo, selection cursor and object handles. Same layout for
# the draw and the hit test; needs the text stack and the scaler like the other editor codes.
$(BUILD)/test_viewport: test_viewport.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_viewport.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/renderer.cc

# The Node editor: a canvas with a camera - pan, zoom, boxes, sockets, curves. Same layout for the
# draw and the hit test; needs the text stack and the scaler like the other editor codes.
$(BUILD)/test_nodes: test_nodes.cc $(SHELLDIR)/editors/nodes_draw.cc $(SHELLDIR)/editors/nodes_draw.h $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_nodes.cc $(SHELLDIR)/editors/nodes_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/renderer.cc

# The Timeline: a ruler, a channel column, keys and the playhead. Frame to pixel and back is the
# contract; needs the text stack and the scaler like the other editor codes.
$(BUILD)/test_timeline: test_timeline.cc $(SHELLDIR)/editors/timeline_draw.cc $(SHELLDIR)/editors/timeline_draw.h $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/font.h $(SHELLDIR)/scaling.cc $(SHELLDIR)/scaling.h $(SHELLDIR)/renderer.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_timeline.cc $(SHELLDIR)/editors/timeline_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/renderer.cc

# The dispatcher needs the keymap: it stamps gestures and hands them to the stack.
$(BUILD)/test_dispatch: test_dispatch.cc $(SHELLDIR)/input/dispatch.cc $(SHELLDIR)/input/dispatch.h $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/keymap.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_dispatch.cc $(SHELLDIR)/input/dispatch.cc $(SHELLDIR)/input/keymap.cc

# The theme table is generated (tools/theme/map_btheme.py); compiling it here proves the
# generator emits valid C++, not just valid-looking text.
$(BUILD)/test_btheme_assignments: test_btheme_assignments.cc $(INCLUDE)/sculper/btheme_assignments.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_btheme_assignments.cc

# The theme offsets are generated from a compiler-measured layout and checked here against
# Blender's own DNA header: every mapped field is one static_assert, so a drift between the
# layout reference and the real structs stops the build.
$(BUILD)/test_btheme_offsets: test_btheme_offsets.cc $(INCLUDE)/sculper/btheme_offsets_check.h $(INCLUDE)/sculper/btheme_offsets.h ../../sdna/upstream/DNA_theme_types.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -I../../sdna/upstream -o $@ test_btheme_offsets.cc

# The C++ writer must reproduce branding/theme/dist/btheme.bin byte for byte; the reference is
# built by tools/theme/write_btheme.py.
$(BUILD)/test_btheme_writer: test_btheme_writer.cc $(CORE)/btheme_writer.cc $(INCLUDE)/sculper/btheme_writer.h $(INCLUDE)/sculper/btheme_offsets.h $(INCLUDE)/sculper/btheme_assignments.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_btheme_writer.cc $(CORE)/btheme_writer.cc

# The residency manager is pure bookkeeping over a fixed table: no driver, no allocation, so the
# policy that "never OOMs" is testable on a machine with 0 bytes of VRAM.
$(BUILD)/test_residency: test_residency.cc $(CORE)/residency.cc $(CORE)/residency.h $(CORE)/device_profile.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_residency.cc $(CORE)/residency.cc

# The pipeline cache is a table and a state machine; the driver half (creating the pipeline) is
# not here. That is the point: eviction, deferral and the persistent blob can be tested on a
# machine that cannot compile a single shader.
$(BUILD)/test_pso_cache: test_pso_cache.cc $(RHI)/pso_cache.cc $(RHI)/pso_cache.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_pso_cache.cc $(RHI)/pso_cache.cc

# The headless device is where residency and the pipeline cache meet. It draws nothing, which is
# exactly why it can run on every machine in CI and why the numbers are comparable between runs.
$(BUILD)/test_null_device: test_null_device.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_null_device.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc

# Order, culling and refusal rules of the frame graph. No GPU, no passes that draw: what runs and
# in which order is decided here, and that decision is what the latency budget depends on.
$(BUILD)/test_frame_graph: test_frame_graph.cc $(GRAPH)/graph.cc $(GRAPH)/graph.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_frame_graph.cc $(GRAPH)/graph.cc

# Barriers: read-after-read must be free, write-after-write must not, and a resource that was never
# used needs nothing. All three decisions are arithmetic over tracked state.
$(BUILD)/test_barriers: test_barriers.cc $(GRAPH)/execute.cc $(GRAPH)/execute.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_barriers.cc $(GRAPH)/execute.cc

# Transient resources: the claim is a budget claim, so the test runs against the headless device
# and compares what a frame asked for with what it reserved.
$(BUILD)/test_transients: test_transients.cc $(GRAPH)/transient.cc $(GRAPH)/transient.h $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_transients.cc $(GRAPH)/transient.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc

# Submission: order, barriers, transient textures and the backend's right to refuse, in one loop.
# This is the first test that needs all four graph files at once - which is the point of the file.
$(BUILD)/test_submit: test_submit.cc $(GRAPH)/submit.cc $(GRAPH)/submit.h $(GRAPH)/transient.cc $(GRAPH)/execute.cc $(GRAPH)/graph.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_submit.cc $(GRAPH)/submit.cc $(GRAPH)/transient.cc $(GRAPH)/execute.cc $(GRAPH)/graph.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc

# Budget-aware scheduling: which optional passes fit, that a consumer is never admitted without its
# producer, and that a budget too small for the image is reported instead of hidden.
$(BUILD)/test_schedule: test_schedule.cc $(GRAPH)/schedule.cc $(GRAPH)/schedule.h $(GRAPH)/submit.cc $(GRAPH)/transient.cc $(GRAPH)/execute.cc $(GRAPH)/graph.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_schedule.cc $(GRAPH)/schedule.cc $(GRAPH)/submit.cc $(GRAPH)/transient.cc $(GRAPH)/execute.cc $(GRAPH)/graph.cc $(RHI)/null_device.cc $(RHI)/device.cc $(RHI)/pso_cache.cc $(CORE)/residency.cc $(CORE)/device_profile.cc

# The one test that needs a real thread: the frame pipeline is a state machine, and the worker that
# drives it must be shown to run somewhere else. -pthread, because std::thread without it links on
# some systems and crashes on others.
$(BUILD)/test_async_frame: test_async_frame.cc $(GRAPH)/async_frame.cc $(GRAPH)/async_frame.h | $(BUILD)
	$(CXX) $(CXXFLAGS) $(THREADS) -I$(INCLUDE) -o $@ test_async_frame.cc $(GRAPH)/async_frame.cc

# The overlay is text: what each detail level prints, the percentile window, and that a long number
# truncates instead of writing past the line.
$(BUILD)/test_overlay: test_overlay.cc ../app/overlay.cc ../app/overlay.h $(CORE)/device_profile.cc $(RHI)/device.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_overlay.cc ../app/overlay.cc $(CORE)/device_profile.cc $(RHI)/device.cc

# The update panel as a view model: which facts it may show in which state, progress that only moves
# forward, "ready" only with a verified signature, and the buttons that would actually work. Text and
# numbers only - no window, no GPU, no allocation.
$(BUILD)/test_update_surface: test_update_surface.cc $(APP)/update_surface.cc $(APP)/update_surface.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_update_surface.cc $(APP)/update_surface.cc

# The CPU reference of the upscaler: no shift, no drift, a constant stays constant, no halo, and the
# claim "sharper than bilinear" as a measured number against an analytic ground truth. Arithmetic over
# pixels - no GPU, no window, no file.
$(BUILD)/test_fsr: test_fsr.cc $(RENDER)/fsr.cc $(RENDER)/fsr.h $(RENDER)/image.cc $(RENDER)/image.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_fsr.cc $(RENDER)/fsr.cc $(RENDER)/image.cc

# The triangle index: the same distance as the loop over every triangle, at a fraction of the work.
# The suite compares against the brute force and asserts equality, then counts what the query tested.
$(BUILD)/test_tri_index: test_tri_index.cc $(GEOMETRY)/tri_index.cc $(GEOMETRY)/tri_index.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_tri_index.cc $(GEOMETRY)/tri_index.cc

# The per-plugin profile: what a manifest earns, over all 31 grantable capability sets rather than
# the three examples somebody thought of.
$(BUILD)/test_plugin_profile: test_plugin_profile.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/plugin_profile.h $(PLUGINS)/file_broker.cc $(PLUGINS)/file_broker.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/host.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_plugin_profile.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/isolation.cc

# The file broker: the host owns the dialog, the plugin owns a request that carries no path.
$(BUILD)/test_file_broker: test_file_broker.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/file_broker.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_file_broker.cc $(PLUGINS)/file_broker.cc

# The launcher: a refused plan never reaches spawn, and a real plugin starts under the plan's policy.
# The session: what a host holds. `test_pipe`, `test_launcher` and `test_supervisor` each rebuild the
# same start sequence (spawn -> read HELLO -> handshake) by hand before they can test anything; the
# session is that sequence once, and this test checks the promises that only exist across it - one
# order, a deadline on the announcement, a deadline on the call, and a close that can be called twice.
$(BUILD)/test_session: test_session.cc $(PLUGINS)/session.cc $(PLUGINS)/session.h $(PLUGINS)/launcher.cc $(PLUGINS)/launcher.h $(PLUGINS)/plugin_profile.cc $(PLUGINS)/plugin_profile.h $(PLUGINS)/file_broker.cc $(PLUGINS)/file_broker.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_echo | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_session.cc $(PLUGINS)/session.cc $(PLUGINS)/launcher.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/isolation.cc $(PLUGINS)/pipe.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc

$(BUILD)/test_launcher: test_launcher.cc $(PLUGINS)/launcher.cc $(PLUGINS)/launcher.h $(PLUGINS)/plugin_profile.cc $(PLUGINS)/plugin_profile.h $(PLUGINS)/file_broker.cc $(PLUGINS)/file_broker.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_echo | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_launcher.cc $(PLUGINS)/launcher.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/isolation.cc $(PLUGINS)/pipe.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc

# The program: the theme reader plus `--self-check`, and every way the theme file can be wrong.
$(BUILD)/test_app: test_app.cc ../app/self_check.cc ../app/self_check.h $(CORE)/btheme_reader.cc $(CORE)/btheme_writer.cc $(INCLUDE)/sculper/btheme_reader.h $(INCLUDE)/sculper/btheme_writer.h $(SHELLDIR)/text/raster.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_app.cc ../app/self_check.cc $(CORE)/btheme_reader.cc $(CORE)/btheme_writer.cc $(SHELLDIR)/text/raster.cc

# The binary itself, so `make app` and a CI job can run it end to end. `--plugin-check` is the second
# thing it can do without a window: start a plugin under its plan, negotiate, call it once, stop it.
$(BUILD)/sculper_app: ../app/main.cc ../app/self_check.cc ../app/plugin_check.cc ../app/plugin_check.h ../app/application.cc ../app/application.h ../app/gesture.cc ../app/operators.cc ../app/operators.h ../app/view_nav.cc ../app/tools.cc ../app/modal.cc ../app/history.cc ../app/view_nav.h ../app/tools.h ../app/modal.h ../app/history.h $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/default_keymaps.h ../app/gesture.h $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/input/platform_events.cc $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/event_queue.h ../app/headless.cc ../app/headless.h $(SHELLDIR)/renderer.cc $(SHELLDIR)/surface.cc $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/platform_window.cc $(RENDER)/cpu_raster.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(CORE)/btheme_reader.cc $(CORE)/btheme_writer.cc $(PLUGINS)/session.cc $(PLUGINS)/launcher.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/isolation.cc $(PLUGINS)/pipe.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc $(PLUGINS)/descriptor.cc $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(THREADS) -I$(INCLUDE) -o $@ ../app/main.cc ../app/self_check.cc ../app/plugin_check.cc ../app/application.cc ../app/gesture.cc ../app/operators.cc ../app/view_nav.cc ../app/tools.cc ../app/modal.cc ../app/history.cc $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/input/platform_events.cc $(SHELLDIR)/input/keymap.cc ../app/headless.cc $(SHELLDIR)/renderer.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/scaling.cc $(SHELLDIR)/platform_window.cc $(RENDER)/cpu_raster.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(WINLIBS) $(CORE)/btheme_reader.cc $(CORE)/btheme_writer.cc $(PLUGINS)/session.cc $(PLUGINS)/launcher.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/isolation.cc $(PLUGINS)/pipe.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc $(PLUGINS)/descriptor.cc

# The pixel stage: a surface, a rounded fill, and the sink that paints a plan. The frame a GPU backend
# would produce, produced once without one - and the hash that makes a golden frame possible.
# Der Kompressor selbst: Rundreise über ein Megabyte, Zlib-Rahmen (CMF/FLG/Adler-32, hier
# nachgerechnet), gleiche Bytes bei gleicher Eingabe, und jede kaputte Eingabe als Satz.
$(BUILD)/test_deflate: test_deflate.cc $(SHELLDIR)/deflate.cc $(SHELLDIR)/deflate.h $(BUILD)/miniz.o $(BUILD)/miniz_tdef.o $(BUILD)/miniz_tinfl.o | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_deflate.cc $(SHELLDIR)/deflate.cc $(BUILD)/miniz.o $(BUILD)/miniz_tdef.o $(BUILD)/miniz_tinfl.o

$(BUILD)/test_surface: test_surface.cc $(SHELLDIR)/surface.cc $(SHELLDIR)/surface.h $(SHELLDIR)/paint.cc $(SHELLDIR)/paint.h $(SHELLDIR)/renderer.cc $(SHELLDIR)/renderer.h $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_surface.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/renderer.cc

# The application end to end: theme, layout, frame, resize, and the same bytes twice.
$(BUILD)/test_application: test_application.cc ../app/application.cc ../app/application.h ../app/gesture.cc ../app/operators.cc ../app/operators.h ../app/view_nav.cc ../app/tools.cc ../app/modal.cc ../app/history.cc ../app/view_nav.h ../app/tools.h ../app/modal.h ../app/history.h $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/keymap.h $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/default_keymaps.h ../app/gesture.h $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/input/event_queue.h $(SHELLDIR)/renderer.cc $(SHELLDIR)/surface.cc $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/scaling.cc $(RENDER)/cpu_raster.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(CORE)/btheme_reader.cc $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_application.cc ../app/application.cc ../app/gesture.cc ../app/operators.cc ../app/view_nav.cc ../app/tools.cc ../app/modal.cc ../app/history.cc $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/renderer.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/scaling.cc $(RENDER)/cpu_raster.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(CORE)/btheme_reader.cc

# The window: an open one on Windows, a sentence everywhere else. No display needed - the test
# never looks at what a compositor did, only at what the API answered.

$(BUILD)/test_headless: test_headless.cc ../app/headless.cc ../app/headless.h ../app/application.cc ../app/application.h ../app/gesture.cc ../app/operators.cc ../app/operators.h ../app/view_nav.cc ../app/tools.cc ../app/modal.cc ../app/history.cc ../app/view_nav.h ../app/tools.h ../app/modal.h ../app/history.h $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/keymap.h $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/default_keymaps.h ../app/gesture.h $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/input/event_queue.h $(SHELLDIR)/renderer.cc $(SHELLDIR)/surface.cc $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/scaling.cc $(RENDER)/cpu_raster.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(CORE)/btheme_reader.cc ../app/self_check.cc $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_headless.cc ../app/headless.cc ../app/self_check.cc ../app/application.cc ../app/gesture.cc ../app/operators.cc ../app/view_nav.cc ../app/tools.cc ../app/modal.cc ../app/history.cc $(SHELLDIR)/input/keymap.cc $(SHELLDIR)/input/default_keymaps.cc $(SHELLDIR)/input/event_queue.cc $(SHELLDIR)/renderer.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/paint.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/editors/reflow_draw.cc $(SHELLDIR)/editors/outliner_draw.cc $(SHELLDIR)/editors/properties_draw.cc $(SHELLDIR)/editors/viewport_draw.cc $(SHELLDIR)/text/font.cc $(SHELLDIR)/text/raster.cc $(SHELLDIR)/text/ttf_font.cc $(SHELLDIR)/scaling.cc $(RENDER)/cpu_raster.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(CORE)/btheme_reader.cc $(CORE)/btheme_writer.cc

$(BUILD)/test_platform_window: test_platform_window.cc $(SHELLDIR)/platform_window.cc $(SHELLDIR)/platform_window.h $(SHELLDIR)/surface.cc $(SHELLDIR)/surface.h $(SHELLDIR)/renderer.cc $(SHELLDIR)/renderer.h $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_platform_window.cc $(SHELLDIR)/platform_window.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/renderer.cc $(WINLIBS)

# The descriptor format: what a plugin author writes, and every way the reader refuses it. No process,
# no policy - just the file and the sentences a typo earns.
$(BUILD)/test_descriptor: test_descriptor.cc $(PLUGINS)/descriptor.cc $(PLUGINS)/descriptor.h $(PLUGINS)/host.cc $(PLUGINS)/host.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_descriptor.cc $(PLUGINS)/descriptor.cc $(PLUGINS)/host.cc

# The plugin check as a test: the parsing (all six names, a typo, an empty list) and the four verdicts
# a script branches on - accepted with one call answered, refused by the plan, refused by the
# handshake because the plugin claimed more than it was granted, and a program that is not a plugin.
$(BUILD)/test_plugin_check: test_plugin_check.cc ../app/plugin_check.cc ../app/plugin_check.h $(PLUGINS)/descriptor.cc $(PLUGINS)/descriptor.h $(PLUGINS)/session.cc $(PLUGINS)/session.h $(PLUGINS)/launcher.cc $(PLUGINS)/launcher.h $(PLUGINS)/plugin_profile.cc $(PLUGINS)/plugin_profile.h $(PLUGINS)/file_broker.cc $(PLUGINS)/file_broker.h $(PLUGINS)/isolation.cc $(PLUGINS)/isolation.h $(PLUGINS)/pipe.cc $(PLUGINS)/pipe.h $(PLUGINS)/sandbox.cc $(PLUGINS)/sandbox.h $(PLUGINS)/host.cc $(PLUGINS)/host.h $(BUILD)/plugin_echo | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_plugin_check.cc ../app/plugin_check.cc $(PLUGINS)/session.cc $(PLUGINS)/launcher.cc $(PLUGINS)/plugin_profile.cc $(PLUGINS)/file_broker.cc $(PLUGINS)/isolation.cc $(PLUGINS)/pipe.cc $(PLUGINS)/sandbox.cc $(PLUGINS)/host.cc $(PLUGINS)/descriptor.cc

app: $(BUILD)/sculper_app

# GPU timing: results arrive late, sometimes never, and a stamp that runs backwards must not become
# a fast frame. All of it is arithmetic over a slot ring, so it runs on a machine with no GPU.
$(BUILD)/test_gpu_timing: test_gpu_timing.cc $(RHI)/gpu_timing.cc $(RHI)/gpu_timing.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_gpu_timing.cc $(RHI)/gpu_timing.cc

$(BUILD)/governor_sim: governor_sim.cc $(CORE)/quality_governor.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ governor_sim.cc $(CORE)/quality_governor.cc

# The OBJ reader: what every tool can write, read without guessing at indices.
$(BUILD)/test_obj: test_obj.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(GEOMETRY)/obj.h $(GEOMETRY)/vec3.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_obj.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc

# The CPU rasteriser: triangles, a 1/z depth buffer and one light, with no GPU anywhere in the path.
$(BUILD)/test_cpu_raster: test_cpu_raster.cc $(RENDER)/cpu_raster.cc $(RENDER)/cpu_raster.h $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(SHELLDIR)/surface.cc $(SHELLDIR)/renderer.cc $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_cpu_raster.cc $(RENDER)/cpu_raster.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/renderer.cc

# The scene: primitives with the winding and normals their shape has, plus the render path.
$(BUILD)/test_inspect: test_inspect.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/inspect.h $(SHELLDIR)/surface.cc $(SHELLDIR)/renderer.cc $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_inspect.cc $(SHELLDIR)/inspect.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/renderer.cc

$(BUILD)/test_scene: test_scene.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(RENDER)/cpu_raster.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(SHELLDIR)/surface.cc $(SHELLDIR)/renderer.cc $(DEFLATE) | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_scene.cc $(RENDER)/scene.cc $(RENDER)/obj_write.cc $(RENDER)/cpu_raster.cc $(GEOMETRY)/obj.cc $(GEOMETRY)/mesh.cc $(SHELLDIR)/surface.cc $(DEFLATE) $(SHELLDIR)/renderer.cc

test: $(BUILD)/test_quality_governor $(BUILD)/test_mesh $(BUILD)/test_pipeline $(BUILD)/test_cluster $(BUILD)/test_lod $(BUILD)/test_shading $(BUILD)/test_plugins $(BUILD)/test_pipe $(BUILD)/test_supervisor $(BUILD)/test_sandbox $(BUILD)/test_isolation $(BUILD)/test_device_profile $(BUILD)/test_residency $(BUILD)/test_pso_cache $(BUILD)/test_null_device $(BUILD)/test_frame_graph $(BUILD)/test_barriers $(BUILD)/test_transients $(BUILD)/test_submit $(BUILD)/test_schedule $(BUILD)/test_async_frame $(BUILD)/test_overlay $(BUILD)/test_gpu_timing $(BUILD)/test_renderer $(BUILD)/test_text $(BUILD)/test_btheme_assignments $(BUILD)/test_btheme_offsets $(BUILD)/test_btheme_writer $(BUILD)/test_keymap $(BUILD)/test_dispatch $(BUILD)/test_scaling $(BUILD)/test_reflow $(BUILD)/test_editor_layout $(BUILD)/test_outliner $(BUILD)/test_properties $(BUILD)/test_viewport $(BUILD)/test_nodes $(BUILD)/test_timeline $(BUILD)/test_raster $(BUILD)/test_ttf_font $(BUILD)/test_sdf $(BUILD)/test_platform $(BUILD)/test_ime $(BUILD)/test_tablet $(BUILD)/test_ndof $(BUILD)/test_default_keymaps $(BUILD)/test_update_surface $(BUILD)/test_fsr $(BUILD)/test_tri_index $(BUILD)/test_plugin_profile $(BUILD)/test_file_broker $(BUILD)/test_launcher $(BUILD)/test_session $(BUILD)/test_descriptor $(BUILD)/test_plugin_check $(BUILD)/test_surface $(BUILD)/test_application $(BUILD)/test_platform_window $(BUILD)/test_headless $(BUILD)/test_app $(BUILD)/test_obj $(BUILD)/test_cpu_raster $(BUILD)/test_scene $(BUILD)/test_inspect $(BUILD)/test_deflate
	./$(BUILD)/test_quality_governor
	./$(BUILD)/test_mesh
	./$(BUILD)/test_pipeline
	./$(BUILD)/test_cluster
	./$(BUILD)/test_lod
	./$(BUILD)/test_shading
	./$(BUILD)/test_plugins
	./$(BUILD)/test_pipe
	./$(BUILD)/test_supervisor
	./$(BUILD)/test_sandbox
	./$(BUILD)/test_isolation
	./$(BUILD)/test_device_profile
	./$(BUILD)/test_residency
	./$(BUILD)/test_pso_cache
	./$(BUILD)/test_null_device
	./$(BUILD)/test_frame_graph
	./$(BUILD)/test_barriers
	./$(BUILD)/test_transients
	./$(BUILD)/test_submit
	./$(BUILD)/test_schedule
	./$(BUILD)/test_async_frame
	./$(BUILD)/test_overlay
	./$(BUILD)/test_gpu_timing
	./$(BUILD)/test_renderer
	./$(BUILD)/test_text
	./$(BUILD)/test_keymap
	./$(BUILD)/test_dispatch
	./$(BUILD)/test_scaling
	./$(BUILD)/test_reflow
	./$(BUILD)/test_editor_layout
	./$(BUILD)/test_outliner
	./$(BUILD)/test_properties
	./$(BUILD)/test_viewport
	./$(BUILD)/test_nodes
	./$(BUILD)/test_timeline
	./$(BUILD)/test_raster
	./$(BUILD)/test_ttf_font
	./$(BUILD)/test_sdf
	./$(BUILD)/test_platform
	./$(BUILD)/test_ime
	./$(BUILD)/test_tablet
	./$(BUILD)/test_ndof
	./$(BUILD)/test_default_keymaps
	./$(BUILD)/test_update_surface
	./$(BUILD)/test_fsr
	./$(BUILD)/test_tri_index
	./$(BUILD)/test_plugin_profile
	./$(BUILD)/test_file_broker
	./$(BUILD)/test_launcher
	./$(BUILD)/test_session
	./$(BUILD)/test_surface
	./$(BUILD)/test_application
	./$(BUILD)/test_platform_window
	./$(BUILD)/test_headless
	./$(BUILD)/test_obj
	./$(BUILD)/test_cpu_raster
	./$(BUILD)/test_scene
	./$(BUILD)/test_inspect
	./$(BUILD)/test_deflate
	./$(BUILD)/test_descriptor
	./$(BUILD)/test_plugin_check
	./$(BUILD)/test_app
	./$(BUILD)/test_btheme_assignments
	./$(BUILD)/test_btheme_offsets
	./$(BUILD)/test_btheme_writer

sim: $(BUILD)/governor_sim
	./$(BUILD)/governor_sim

clean:
	rm -rf $(BUILD)
