// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The C++ writer must produce exactly the bytes Python produced.
//
// branding/theme/dist/btheme.bin is the reference: tools/theme/write_btheme.py builds it from
// the tokens and the measured layout, and CI checks that file against its generator. Here the
// same 15.576 bytes are assembled by the C++ code that will eventually run inside the
// application, and compared byte for byte. A difference is not a style question - one of the two
// would corrupt a neighbouring field in a real .blend.
//
// Run: make -C sculper/tests test   (or ctest)

#include <sculper/btheme_assignments.h>
#include <sculper/btheme_offsets.h>
#include <sculper/btheme_writer.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* what, int line) {
  ++g_checks;
  if (!condition) {
    std::printf("  FAIL (line %d): %s\n", line, what);
    ++g_failures;
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

/// Read the reference bytes with streams, not stdio: MSVC deprecates fopen (C4996) and this file
/// builds with warnings as errors on Windows, where the deprecation is a hard error.
bool read_into(const char* path, std::vector<std::uint8_t>& data) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    return false;
  }
  data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  if (!file.eof() && file.fail()) {
    data.clear();
    return false;
  }
  return true;
}

/// The reference image, wherever the test was started from.
///
/// It used to be one relative path and a `note: skipping` when the file was not there - which made
/// a run from the repository root report two fewer checks and *still exit 0*. A test that passes
/// because it could not find its input is worse than a failing test: CI would have gone green if
/// `ctest` ever stopped setting the working directory. Now the paths are tried in order and a
/// missing reference is a failure, because the file is committed and its absence means the
/// checkout is broken, not that the comparison is optional.
std::vector<std::uint8_t> read_reference(bool& found) {
  const char* candidates[] = {
      "../../branding/theme/dist/btheme.bin",     // CMake and make run from sculper/tests
      "branding/theme/dist/btheme.bin",           // from the repository root
      "../branding/theme/dist/btheme.bin",        // from a build directory next to sculper/
      "../../../branding/theme/dist/btheme.bin",  // from build/sculper/tests
  };
  for (const char* path : candidates) {
    std::vector<std::uint8_t> data;
    if (read_into(path, data)) {
      found = true;
      return data;
    }
  }
  found = false;
  return {};
}

}  // namespace

int main() {
  using namespace sculper::theme;

  // The layout reference and the hand-written constants have to agree before anything is
  // written; the static asserts in btheme_offsets_check.h cover the DNA side, this covers ours.
  CHECK(kBThemeSize == offsets::kSizeofBTheme);
  CHECK(kBThemeNameOffset == 16);

  std::vector<std::uint8_t> image(kBThemeSize, 0xAA);  // 0xAA so zeroing is observable
  const WriteResult result = write_theme(image, "Sculper Dark");
  CHECK(result.ok());
  CHECK(result.fields == kBThemeAssignments.size());
  CHECK(result.fields == 194);

  // The name sits in its field, null-terminated by the zero fill.
  char name[kBThemeNameCapacity] = {};
  std::memcpy(name, image.data() + kBThemeNameOffset, kBThemeNameCapacity);
  CHECK(std::strcmp(name, "Sculper Dark") == 0);

  // Everything outside the 194 colours and the name field stays zero: no leftovers, no stray
  // writes. This is what makes an unmapped field fall back to Blender's default.
  std::array<bool, kBThemeSize> covered{};
  for (std::size_t i = 0; i < kBThemeNameCapacity; ++i) {
    covered[kBThemeNameOffset + i] = true;
  }
  std::set<std::size_t> offsets;
  for (const BThemeAssignment& assignment : kBThemeAssignments) {
    const std::size_t offset = offsets::offset_of(assignment.path);
    CHECK(offset != offsets::kNpos);
    CHECK(offset + 4 <= kBThemeSize);
    // Two fields may not share a start; the Python side asserts the same thing.
    CHECK(offsets.insert(offset).second);
    for (std::size_t i = 0; i < 4; ++i) {
      covered[offset + i] = true;
    }
    CHECK(image[offset + 0] == assignment.r);
    CHECK(image[offset + 1] == assignment.g);
    CHECK(image[offset + 2] == assignment.b);
    CHECK(image[offset + 3] == assignment.a);
  }
  std::size_t stray = 0;
  for (std::size_t i = 0; i < kBThemeSize; ++i) {
    if (!covered[i] && image[i] != 0) {
      ++stray;
    }
  }
  CHECK(stray == 0);

  // Refusals: too small a buffer, an over-long name, an unknown path.
  std::vector<std::uint8_t> tiny(16, 0);
  CHECK(!write_theme(tiny, "Sculper Dark").ok());
  std::vector<std::uint8_t> buffer(kBThemeSize, 0);
  const std::string long_name(64, 'x');
  CHECK(!write_theme(buffer, long_name).ok());
  CHECK(!write_colour(buffer, kBThemeSize - 2, 0, 0, 0, 0));
  CHECK(write_colour(buffer, kBThemeSize - 4, 1, 2, 3, 4));
  CHECK(offsets::offset_of("no.such.field") == offsets::kNpos);

  // The real comparison: byte for byte against the Python artefact.
  bool found = false;
  const std::vector<std::uint8_t> reference = read_reference(found);
  CHECK(found);  // a committed artefact that cannot be found is a broken checkout
  if (found) {
    CHECK(reference.size() == kBThemeSize);
    std::size_t first_difference = kBThemeSize;
    for (std::size_t i = 0; i < std::min(reference.size(), image.size()); ++i) {
      if (reference[i] != image[i]) {
        first_difference = i;
        break;
      }
    }
    if (first_difference != kBThemeSize) {
      std::printf("  first difference at byte %zu: python=%u c++=%u\n", first_difference,
                  static_cast<unsigned>(reference[first_difference]),
                  static_cast<unsigned>(image[first_difference]));
    }
    CHECK(first_difference == kBThemeSize);
  }

  if (g_failures != 0) {
    std::printf("%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("theme writer: %d checks, %zu fields, %zu bytes identical to the reference\n",
              g_checks, result.fields, image.size());
  return 0;
}
