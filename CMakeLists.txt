# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Core-only build. This is deliberately *not* the Blender build: it compiles the parts of
# Sculper that exist without the upstream tree (the quality governor, the generated theme
# tables), so they can be built and tested on any machine with a C++20 compiler - Linux, macOS,
# Windows, a CI runner with nothing installed but CMake.
#
# The full application build stays in the upstream CMake tree; this file is the floor beneath
# it. If a change breaks C++20 or the generated headers, it breaks here first.
#
#   cmake -S . -B build -G Ninja
#   cmake --build build
#   ctest --test-dir build --output-on-failure

cmake_minimum_required(VERSION 3.24)

project(SculperCore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(SCULPER_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

# Warnings are part of the contract, not a preference: the code that survives a -Wconversion
# build does not quietly truncate frame budgets to ints.
add_library(sculper_warnings INTERFACE)
if(MSVC)
  target_compile_options(sculper_warnings INTERFACE /W4 /permissive-)
  if(SCULPER_WARNINGS_AS_ERRORS)
    target_compile_options(sculper_warnings INTERFACE /WX)
  endif()
else()
  # -Wconversion is in the set on purpose: the Makefile in sculper/tests has always built with it,
  # so a CMake build without it was a second, weaker contract under the same name. Clang's version
  # of the flag also implies -Wsign-conversion, which is where the first real finding came from.
  target_compile_options(sculper_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
  if(SCULPER_WARNINGS_AS_ERRORS)
    target_compile_options(sculper_warnings INTERFACE -Werror)
  endif()
endif()

find_package(Threads REQUIRED)

# The one vendored component that is compiled rather than read: miniz (MIT, `vendor/miniz/`,
# pinned with hashes in its MANIFEST). It is its own target for one reason - warnings. Our
# `-Werror` contract is a contract for code we write; somebody else's C code does not have to
# satisfy it, and a warning that gets patched away is a warning nobody sees. The headers come in as
# system headers, so their warnings are suppressed as well.
add_library(sculper_miniz STATIC
  vendor/miniz/miniz.c
  vendor/miniz/miniz_tdef.c
  vendor/miniz/miniz_tinfl.c
)
target_include_directories(sculper_miniz SYSTEM PUBLIC vendor/miniz)
# Upstream ships C; the project is CXX-only, so the same files are compiled as C++ - which miniz
# supports (`extern "C"` in every header).
set_source_files_properties(
  vendor/miniz/miniz.c vendor/miniz/miniz_tdef.c vendor/miniz/miniz_tinfl.c
  PROPERTIES LANGUAGE CXX)
if(MSVC)
  target_compile_options(sculper_miniz PRIVATE /w)
else()
  target_compile_options(sculper_miniz PRIVATE -w)
endif()

add_library(sculper_core STATIC
  sculper/core/quality_governor.cc
  sculper/core/device_profile.cc
  sculper/core/residency.cc
  sculper/graph/graph.cc
  sculper/graph/execute.cc
  sculper/graph/transient.cc
  sculper/graph/submit.cc
  sculper/graph/schedule.cc
  sculper/graph/async_frame.cc
  sculper/app/overlay.cc
  # The update panel is a view model: which fact it may show in which state, a progress that only
  # moves forward, "ready" only with a verified signature. Text and numbers, no window.
  sculper/app/update_surface.cc
  # The upscaler is arithmetic over pixels, so it builds everywhere - and it is the reference the GPU
  # path is measured against.
  sculper/render/image.cc
  sculper/render/fsr.cc
  # The CPU rasteriser: triangles, a 1/z depth buffer, one directional light. It is what makes a
  # headless run produce a *model* instead of a list of draw commands, on a machine with no GPU at all
  # - the reason `view.render` can promise the same PNG everywhere.
  sculper/render/cpu_raster.cc
  # A scene on top of it: primitives with the normals their shape has, a camera, a light, and the
  # supersampling that turns a 320-pixel preview into something a human recognises.
  sculper/render/scene.cc
  sculper/render/obj_write.cc
  # OBJ in: the format every tool writes and a script can print. The reader refuses by name - a bad
  # index drops a face and counts it, a NaN vertex keeps its slot.
  sculper/geometry/obj.cc
  sculper/geometry/tri_index.cc
  sculper/rhi/gpu_timing.cc
  sculper/rhi/device.cc
  sculper/rhi/pso_cache.cc
  sculper/rhi/null_device.cc
  sculper/core/btheme_writer.cc
  # The Shell's draw layer is pure bookkeeping - rectangles, batching, damage - so it builds
  # everywhere, including the platforms without a GPU that this core build targets.
  sculper/shell/renderer.cc
  # Text is the same kind of bookkeeping: UTF-8 decoding, atlas packing and line breaking are
  # arithmetic over glyph metrics, and the metrics come from the font, not from a GPU.
  sculper/shell/text/font.cc
  # The TrueType reader: SFNT tables, outlines, flattening, scanline coverage. Arithmetic over a
  # byte buffer - no font file is needed to build it, and the test writes its own font.
  sculper/shell/text/raster.cc
  # The seam between the two: one pixel size, one atlas page, one glyph cache. Still arithmetic -
  # the only thing it needs from outside is a buffer to write pixels into.
  sculper/shell/text/ttf_font.cc
  # Distance fields: two distance grids, two sweeps and a sampler. Pure arithmetic over a bitmap,
  # so it is testable without a GPU even though a shader is what will read it.
  sculper/shell/text/sdf.cc
  # Keymaps are data plus a lookup: no window, no platform, no clock. That is the point - the
  # default keymaps have to be dumpable and diffable against Blender's own (document 06), which is
  # only possible when dispatch is a table instead of a switch.
  sculper/shell/input/keymap.cc
  # The dispatcher turns pointer sequences into gestures (click, double click, drag), so
  # the six keymap values are decidable without a clock inside the matcher.
  sculper/shell/input/dispatch.cc
  # UI scaling: factors, pixel snapping, remainder distribution. Arithmetic, so it builds
  # and is verified without a display, a DPI query or a GPU.
  sculper/shell/scaling.cc
  # The editor relayout: the five editors' chrome at any scale, plus the damage a scale change
  # implies. Arithmetic over logical rectangles, so it builds without a window system.
  sculper/shell/editors/reflow_draw.cc
  # The editable mesh, M5's first piece: n-gon polygons, the loops and edges derived from them, and
  # the reports that keep bad input from reaching the renderer. Topology and arithmetic - no GPU.
  sculper/geometry/mesh.cc
  # Triangulation and the render mesh: ear clipping on the face's own plane, two shading modes and
  # one buffer layout. Geometry and arithmetic only.
  sculper/geometry/pipeline.cc
  # The clusterizer: cluster growth over shared edges, spheres and normal cones - the unit a GPU can
  # cull one at a time. Geometry and arithmetic only.
  sculper/geometry/cluster.cc
  # The LOD chain: vertex clustering, a measured error per level, and the page tree streaming reads.
  # Build-time code; it allocates, and it is not on the frame path.
  sculper/geometry/cluster_lod.cc
  # The material model and the BRDF: linear-light parameters, the 64-byte uniform block and the
  # equations a shader has to mirror. Pure arithmetic - it builds and runs without a GPU.
  sculper/shading/material.cc
  # The plugin protocol and the host's call table: the frame format, the capability check that
  # happens before a send, and the call ids that keep a late answer away from the next caller.
  sculper/plugins/host.cc
  # The process boundary: a plugin runs as a child process on two pipes. This is the portable link
  # plus the POSIX transport (fork/exec); the Windows transport is `named_pipe.cc`, added below only
  # where it exists, because handle lists and CreateProcessW are a different set of failure modes.
  sculper/plugins/pipe.cc
  # The watchdog: silence detection, backoff and quarantine for a plugin that is alive and has stopped
  # talking. The decisions are a state machine; the I/O lives behind `PluginLink`.
  sculper/plugins/supervisor.cc
  # The sandbox: the limits a plugin may cost. The same numbers on both platforms, enforced by two
  # different mechanisms - rlimits set inside the child on POSIX, a job object on Windows
  # (`sandbox_win.cc`). What Windows cannot express is reported, not implied.
  sculper/plugins/sandbox.cc
  # The second sandbox: what a plugin may reach. Landlock and a seccomp filter on Linux, and a
  # refusal with a sentence on the platforms where nothing unprivileged exists (`isolation_win.cc`).
  sculper/plugins/isolation.cc
  # The policy a plugin earns from its manifest - narrows the shared default, never adds to it.
  sculper/plugins/plugin_profile.cc
  # The one door in the allowlist: the user picks the file, the plugin gets a handle.
  sculper/plugins/file_broker.cc
  # The one call that starts a plugin: policy in, process out, refusal without a process.
  sculper/plugins/launcher.cc
  # The sequence as an object: start, read the announcement, negotiate, then call - with a deadline
  # on the announcement and on the call.
  sculper/plugins/session.cc
  # The program's own self-check and the theme reader it needs: what `sculper --self-check` proves
  # without a window.
  sculper/app/self_check.cc
  # A plugin's descriptor file: one format, read strictly, every refusal a sentence.
  sculper/plugins/descriptor.cc
  # The pixel stage and the application: a frame that exists without a GPU.
  sculper/shell/surface.cc
  # A frame read as text: the channel an agent without a PNG has.
  sculper/shell/inspect.cc
  # Deflate, from a vendored compressor: what turns a 1.6 MB PNG into 27 KiB.
  sculper/shell/deflate.cc
  sculper/shell/paint.cc
  sculper/shell/platform_window.cc
  sculper/app/application.cc
  # The gesture: a press, some motion and a release become one of three answers. It is separate from
  # `application.cc` because the transitions are the part worth testing without a window - and because
  # the Makefile in `sculper/tests` and this list are two places a new file must appear in, which is
  # exactly the mistake this comment is here to prevent (found in CI on MSVC, not by gcc).
  sculper/app/gesture.cc
  # The verbs a keymap row can name, and the table of the three this build has. Separate from the
  # keymap data on purpose: the data says what a key *means*, this says what the build can *do*, and
  # the gap between the two is a count (`refused`) instead of a silent no-op.
  sculper/app/operators.cc
  # Orbit, pan and zoom: what a middle-button drag does to a camera. Pure arithmetic over a camera and
  # two pixels, so a test can check that ninety pixels are exactly thirty-six degrees - no window.
  sculper/app/modal.cc
  sculper/app/history.cc
  sculper/app/tools.cc
  sculper/app/view_nav.cc
  # The queue between the platform and the loop: motion is state (it coalesces), a full queue drops the
  # newcomer instead of the oldest, and a focus loss voids what is queued. Its storage is inside the
  # object, so draining it allocates nothing.
  sculper/shell/input/event_queue.cc
  sculper/app/headless.cc
  # `sculper --plugin-check`: the same session the editor will hold, reachable from the binary.
  sculper/app/plugin_check.cc
  sculper/core/btheme_reader.cc
  # The Outliner's draw pass: a flat row model, a visible window computed with two divisions, and a
  # hit test that shares its arithmetic with the draw. No window, no GPU, no font file.
  sculper/shell/editors/outliner_draw.cc
  # The second editor code: panels of label/value rows in one or two columns. No GPU, no theme -
  # the layout is one function that the draw pass and the hit test both call.
  sculper/shell/editors/properties_draw.cc
  # The third editor code: the viewport's own furniture - header strip, axis gizmo, selection
  # cursor, object handles - with the hit test in the same order as the draw.
  sculper/shell/editors/viewport_draw.cc
  # The fourth editor code: a canvas with a camera - pan, zoom, boxes, sockets and the curves
  # between them. The projection is one function, and its inverse is tested against it.
  sculper/shell/editors/nodes_draw.cc
  # The fifth and last editor code: one dimension of time - a ruler, a channel column, keys and the
  # playhead. Frame to pixel is one function, and its inverse is what the tests check.
  sculper/shell/editors/timeline_draw.cc
  # The reflow decision: what happens to a window when the monitor under it changes its
  # scale. Also arithmetic - the hysteresis and the clamping are testable without a window.
  sculper/shell/scaling_reflow.cc
  # The platform seam: Win32 messages and X11 events become one `Event`. Pure functions over
  # structs the platform fills, which is what makes the translation testable without a window.
  sculper/shell/input/platform_events.cc
  # Input methods: the composition state, dead keys and where the candidate list goes.
  sculper/shell/input/ime.cc
  # Pens and 3D mice: pressure normalisation, tilt, palm rejection, and the six-axis dead zone.
  # Units and thresholds, which is what a test can prove without the hardware.
  sculper/shell/input/tablet.cc
  sculper/shell/input/ndof.cc
  # The factory keymaps (generated from sdna/keymap-5.2.json) and the JSON dump the reference diff
  # runs on. Both are data paths: fixed storage, no allocation while an event is dispatched.
  sculper/shell/input/default_keymaps.cc
  sculper/shell/input/keymap_dump.cc
)
# Windows is the release platform, and "the release platform cannot start a plugin" was true for as
# long as this file did not exist. The two transports are compiled one at a time - the split is in the
# sources, not in an `#if` inside a single file, so a reader looking for one does not wade through the
# other.
if(WIN32)
  target_sources(sculper_core PRIVATE sculper/plugins/named_pipe.cc sculper/plugins/sandbox_win.cc
                                sculper/plugins/isolation_win.cc)
endif()

target_include_directories(sculper_core PUBLIC include)
target_link_libraries(sculper_core PUBLIC sculper_warnings Threads::Threads)
target_link_libraries(sculper_core PRIVATE sculper_miniz)

# The window backend is Win32: GDI for the device bitmap, user32 for the messages. Everywhere else the
# same source compiles to a refusal, and the libraries do not exist to link.
if(WIN32)
  target_link_libraries(sculper_core PUBLIC user32 gdi32)
endif()

enable_testing()

# Tests live next to the code they test (sculper/tests) and are registered here.
function(sculper_test name)
  add_executable(${name} sculper/tests/${name}.cc)
  target_link_libraries(${name} PRIVATE sculper_core)
  # The tests resolve repository-relative paths (the theme payload, for instance), so they run
  # from the directory they were written for rather than from the build tree.
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/sculper/tests")
endfunction()

sculper_test(test_quality_governor)
sculper_test(test_mesh)
sculper_test(test_pipeline)
sculper_test(test_cluster)
sculper_test(test_lod)
sculper_test(test_shading)
sculper_test(test_plugins)
# The pipe tests start a real child process, so the minimal plugin is built next to them.
add_executable(plugin_echo sculper/tests/plugin_echo.cc)
target_link_libraries(plugin_echo PRIVATE sculper_core)
sculper_test(test_pipe)
add_dependencies(test_pipe plugin_echo)
sculper_test(test_supervisor)
add_dependencies(test_supervisor plugin_echo)
add_executable(plugin_greedy sculper/tests/plugin_greedy.cc)
target_link_libraries(plugin_greedy PRIVATE sculper_core)
sculper_test(test_sandbox)
add_dependencies(test_sandbox plugin_greedy)

# The access half of the sandbox: a forked child that really opens, really creates, really sockets.
sculper_test(test_isolation)
add_dependencies(test_isolation plugin_echo)
sculper_test(test_device_profile)
sculper_test(test_residency)
sculper_test(test_pso_cache)
sculper_test(test_null_device)
sculper_test(test_frame_graph)
sculper_test(test_barriers)
sculper_test(test_transients)
sculper_test(test_submit)
sculper_test(test_schedule)
sculper_test(test_async_frame)
sculper_test(test_overlay)
sculper_test(test_update_surface)
sculper_test(test_fsr)
sculper_test(test_tri_index)
sculper_test(test_plugin_profile)
sculper_test(test_file_broker)
sculper_test(test_launcher)
add_dependencies(test_launcher plugin_echo)
sculper_test(test_session)
add_dependencies(test_session plugin_echo)
sculper_test(test_surface)
sculper_test(test_application)
sculper_test(test_platform_window)
sculper_test(test_headless)
sculper_test(test_obj)
sculper_test(test_cpu_raster)
sculper_test(test_scene)
sculper_test(test_inspect)
sculper_test(test_deflate)
sculper_test(test_descriptor)
sculper_test(test_plugin_check)
add_dependencies(test_plugin_check plugin_echo)
sculper_test(test_app)

# The program. It has no window yet; `--self-check` is what it can prove.
add_executable(sculper_app sculper/app/main.cc)
target_link_libraries(sculper_app PRIVATE sculper_core)
set_target_properties(sculper_app PROPERTIES OUTPUT_NAME sculper)
sculper_test(test_gpu_timing)
sculper_test(test_btheme_assignments)
sculper_test(test_btheme_writer)
sculper_test(test_renderer)
sculper_test(test_text)
sculper_test(test_keymap)
sculper_test(test_dispatch)
sculper_test(test_scaling)
sculper_test(test_reflow)
sculper_test(test_editor_layout)
sculper_test(test_outliner)
sculper_test(test_properties)
sculper_test(test_viewport)
sculper_test(test_nodes)
sculper_test(test_timeline)
sculper_test(test_raster)
sculper_test(test_ttf_font)
sculper_test(test_sdf)
sculper_test(test_platform)
sculper_test(test_ime)
sculper_test(test_tablet)
sculper_test(test_ndof)
sculper_test(test_default_keymaps)

# The offsets test compares generated constants with Blender's own DNA header, which is vendored
# rather than built. Compiling it here means the check runs on every platform, not just Linux.
add_executable(test_btheme_offsets sculper/tests/test_btheme_offsets.cc)
# No warnings-as-errors here: this translation unit includes Blender's DNA header, and its
# warnings are upstream's to fix. Our own code keeps the strict flags.
target_link_libraries(test_btheme_offsets PRIVATE sculper_warnings)
set_source_files_properties(sculper/tests/test_btheme_offsets.cc PROPERTIES COMPILE_OPTIONS
  "$<$<CXX_COMPILER_ID:GNU,Clang>:-Wno-error>")
target_include_directories(test_btheme_offsets PRIVATE
  include
  sdna/upstream
)
add_test(NAME test_btheme_offsets COMMAND test_btheme_offsets)
set_tests_properties(test_btheme_offsets PROPERTIES
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/sculper/tests")

# The governor simulation is a benchmark harness, not a test: it prints a budget report.
add_executable(governor_sim sculper/tests/governor_sim.cc)
target_link_libraries(governor_sim PRIVATE sculper_core)
