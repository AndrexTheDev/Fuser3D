# Sculper core — buildable without the upstream tree
#
# The full application (M2+) is built from the patched upstream tree via the root
# CMakePresets.json. Everything in this directory must stay buildable *standalone*, because
# it carries the logic that decides whether the product is usable on a weak laptop, and that
# logic must be verifiable in CI on a plain Linux runner without Blender, without a GPU.
#
#   cmake -S sculper -B build-core -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-core
#   ctest --test-dir build-core --output-on-failure
#
# The fast path used by CI (and by this repo's sandbox, which has no CMake) is the plain
# Makefile in tests/: `make -C sculper/tests test`.

cmake_minimum_required(VERSION 3.25)
project(sculper_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  set(SCULPER_WARNINGS /W4 /permissive- /WX)
else()
  set(SCULPER_WARNINGS -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()

add_library(sculper_core STATIC
  core/quality_governor.cc
)
target_include_directories(sculper_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(sculper_core PRIVATE ${SCULPER_WARNINGS})

include(CTest)
if(BUILD_TESTING)
  add_executable(test_quality_governor tests/test_quality_governor.cc)
  target_link_libraries(test_quality_governor PRIVATE sculper_core)
  target_compile_options(test_quality_governor PRIVATE ${SCULPER_WARNINGS})
  add_test(NAME quality_governor COMMAND test_quality_governor)

  add_executable(test_btheme_assignments tests/test_btheme_assignments.cc)
  target_include_directories(test_btheme_assignments PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
  target_compile_options(test_btheme_assignments PRIVATE ${SCULPER_WARNINGS})
  add_test(NAME btheme_assignments COMMAND test_btheme_assignments)

  # The update panel: a view model, tested as text and numbers. It is in the standalone core build
  # because "which fact may this panel show in this state" is a product rule, not a drawing rule.
  add_executable(test_update_surface tests/test_update_surface.cc app/update_surface.cc)
  target_compile_options(test_update_surface PRIVATE ${SCULPER_WARNINGS})
  add_test(NAME update_surface COMMAND test_update_surface)

  add_executable(governor_sim tests/governor_sim.cc)
  target_link_libraries(governor_sim PRIVATE sculper_core)
  target_compile_options(governor_sim PRIVATE ${SCULPER_WARNINGS})
  # The simulation is a gate, not only a report: it fails if the controller pumps.
  add_test(NAME governor_simulation COMMAND governor_sim)
endif()
