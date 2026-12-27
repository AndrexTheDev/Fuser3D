// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sculper/btheme_writer.h"

#include <algorithm>
#include <cstring>

#include "sculper/btheme_assignments.h"
#include "sculper/btheme_offsets.h"

namespace sculper::theme {

namespace {

/// A colour is four bytes, no padding, so a sector of the image is a valid Colour.
struct Colour {
  std::uint8_t r, g, b, a;
};

static_assert(sizeof(Colour) == 4, "an RGBA colour must be four bytes");

}  // namespace

bool write_colour(std::span<std::uint8_t> image, std::size_t offset, std::uint8_t r,
                  std::uint8_t g, std::uint8_t b, std::uint8_t a)
{
  if (offset > image.size() || image.size() - offset < sizeof(Colour)) {
    return false;
  }
  const Colour colour{r, g, b, a};
  std::memcpy(image.data() + offset, &colour, sizeof(Colour));
  return true;
}

WriteResult write_theme(std::span<std::uint8_t> image, std::string_view theme_name)
{
  WriteResult result;

  if (image.size() < kBThemeSize) {
    result.failed_path = "<image too small>";
    return result;
  }

  std::fill(image.begin(), image.begin() + kBThemeSize, std::uint8_t{0});

  // The name field is a fixed-size char array; a longer name is refused rather than truncated,
  // because a truncated theme name is a theme nobody can find in the list again.
  if (theme_name.size() >= kBThemeNameCapacity) {
    result.failed_path = "<theme name too long>";
    return result;
  }
  std::memcpy(image.data() + kBThemeNameOffset, theme_name.data(), theme_name.size());

  for (const BThemeAssignment& assignment : kBThemeAssignments) {
    const std::size_t offset = offsets::offset_of(assignment.path);
    if (offset == offsets::kNpos) {
      result.failed_path = assignment.path;
      return result;
    }
    if (!write_colour(image, offset, assignment.r, assignment.g, assignment.b, assignment.a)) {
      result.failed_path = assignment.path;
      return result;
    }
    // The generated layout is absolute from the start of bTheme; a field that reaches past
    // sizeof(bTheme) means the layout reference and the assignment table disagree.
    if (offset + sizeof(Colour) > kBThemeSize) {
      result.failed_path = assignment.path;
      return result;
    }
    ++result.fields;
  }
  return result;
}

}  // namespace sculper::theme
