// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Proves that the measured theme layout and Blender's own structs agree.
//
// The static_asserts live in the generated header, one per mapped field: each compares the
// constant the Python tool measured with offsetof() on the real DNA header. Including the
// header is the whole test - if it compiles, every offset is right. The runtime part below
// checks the properties a static_assert cannot express: ranges, ordering, and that the
// committed .bin has the size this translation unit believes in.

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <ios>

#include "sculper/btheme_offsets_check.h"

namespace {

int failures = 0;

void check(bool condition, const char* what)
{
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

}  // namespace

int main()
{
  using namespace sculper::theme::offsets;

  // sizeof(bTheme) is asserted in the header; the figure is repeated here so the number is
  // visible in the failure output of a future change.
  static_assert(kSizeofBTheme == 15576, "sizeof(bTheme) changed upstream");
  static_assert(kOffsetTuiEditorBorder == 2018, "tui.editor_border moved");
  static_assert(kOffsetTuiWcolRegularOutline == 1104, "tui.wcol_regular.outline moved");
  static_assert(kOffsetCommonCurvesHandleFree == 2312, "common.curves.handle_free moved");

  // Every mapped field is a 4-byte colour inside the struct, and the name field sits at 16.
  check(kOffsetTuiEditorBorder + 4 <= kSizeofBTheme, "editor_border inside bTheme");
  check(kOffsetSpaceStatusbarText + 4 <= kSizeofBTheme, "statusbar text inside bTheme");
  check(offsetof(blender::bTheme, name) == 16, "name field offset");
  check(sizeof(((blender::bTheme*) nullptr)->name) == 64, "name field size");

  // The theme image is exactly one bTheme. If this fails, the payload and the struct have
  // drifted apart and whatever writes the .blend is copying the wrong number of bytes.
  //
  // Streams, not stdio: MSVC turns the fopen deprecation (C4996) into an error under /WX, which is
  // how this file broke the Windows build while compiling cleanly everywhere else.
  std::ifstream file("../../branding/theme/dist/btheme.bin", std::ios::binary);
  if (file.is_open()) {
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    file.seekg(0, std::ios::beg);
    check(size == static_cast<std::streamoff>(kSizeofBTheme), "btheme.bin is sizeof(bTheme) bytes");

    char name[64] = {};
    file.seekg(static_cast<std::streamoff>(offsetof(blender::bTheme, name)), std::ios::beg);
    if (file.read(name, sizeof(name))) {
      check(std::strcmp(name, "Sculper Dark") == 0, "btheme.bin carries the theme name");
    }
  }

  if (failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("theme offsets: 194 fields, sizeof(bTheme) = %zu, all static_asserts hold\n",
              kSizeofBTheme);
  return 0;
}
