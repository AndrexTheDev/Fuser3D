// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sculper/btheme_reader.h"

#include <cstring>
#include <exception>
#include <filesystem>
#include <system_error>
#include <fstream>
#include <iterator>

#include "sculper/btheme_assignments.h"
#include "sculper/btheme_offsets.h"
#include "sculper/btheme_writer.h"

namespace sculper::theme {

std::string_view verdict_name(ThemeVerdict verdict) {
  switch (verdict) {
    case ThemeVerdict::kOk:
      return "ok";
    case ThemeVerdict::kTooSmall:
      return "fewer bytes than a bTheme";
    case ThemeVerdict::kNoName:
      return "the image is too small to hold the name field";
    case ThemeVerdict::kNameUnterminated:
      return "the name field has no terminator in its 64 bytes";
    case ThemeVerdict::kWrongName:
      return "a valid theme, but not this application's";
    case ThemeVerdict::kOutOfRange:
      return "an assignment points outside the image";
  }
  return "unknown verdict";
}

ThemeView ThemeView::read(std::span<const std::uint8_t> image, std::string_view expected_name) {
  ThemeView view;
  view.image_ = image;

  if (image.size() < kBThemeSize) {
    view.verdict_ = ThemeVerdict::kTooSmall;
    return view;
  }
  if (image.size() < kBThemeNameOffset + kBThemeNameCapacity) {
    view.verdict_ = ThemeVerdict::kNoName;
    return view;
  }

  // The name is copied out of a .blend and is not required to be terminated there; a reader that
  // trusts it would print whatever follows in the buffer.
  const char* name = reinterpret_cast<const char*>(image.data() + kBThemeNameOffset);
  std::size_t length = 0;
  while (length < kBThemeNameCapacity && name[length] != '\0') ++length;
  view.identity_.terminated = length < kBThemeNameCapacity;
  view.identity_.name = std::string_view(name, length);
  if (!view.identity_.terminated) {
    view.verdict_ = ThemeVerdict::kNameUnterminated;
    return view;
  }
  if (!expected_name.empty() && view.identity_.name != expected_name) {
    view.verdict_ = ThemeVerdict::kWrongName;
    return view;
  }

  // Every assignment this build knows about, checked against the image it was generated for.
  for (const BThemeAssignment& assignment : kBThemeAssignments) {
    const std::size_t offset = offsets::offset_of(assignment.path);
    if (offset == offsets::kNpos || offset > image.size() || image.size() - offset < 4) {
      ++view.out_of_range_;
      continue;
    }
    ++view.fields_;
  }
  if (view.out_of_range_ != 0) {
    view.verdict_ = ThemeVerdict::kOutOfRange;
    return view;
  }

  view.verdict_ = ThemeVerdict::kOk;
  return view;
}

bool ThemeView::colour(std::string_view path, std::array<std::uint8_t, 4>* rgba) const {
  if (!ok() || rgba == nullptr) return false;
  const std::size_t offset = offsets::offset_of(path);
  if (offset == offsets::kNpos || offset > image_.size() || image_.size() - offset < 4) {
    return false;
  }
  std::memcpy(rgba->data(), image_.data() + offset, 4);
  return true;
}

bool read_theme_file(const std::string& path, std::vector<std::uint8_t>* bytes,
                     std::string* error) {
  if (bytes == nullptr) {
    if (error != nullptr) *error = "no destination for the theme bytes";
    return false;
  }
  // A directory is refused by name, before the stream is opened. Linux throws out of the stream's
  // `underflow`, macOS and Windows open it and hand back zero bytes - three behaviours, one sentence.
  std::error_code kind_error;
  if (std::filesystem::is_directory(path, kind_error)) {
    if (error != nullptr) *error = "cannot read " + path + ": it is a directory";
    return false;
  }

  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    if (error != nullptr) *error = "cannot open " + path;
    return false;
  }
  // A directory opens and then throws from the stream's own `underflow` on the first read
  // (`std::__ios_failure` on libstdc++), so "open ok" is not "readable": the read is the check, and a
  // self-check that dies with an uncaught exception instead of printing a sentence is not one.
  try {
    bytes->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  } catch (const std::exception& failure) {
    if (error != nullptr) *error = "cannot read " + path + ": " + failure.what();
    return false;
  }
  if (file.bad()) {
    if (error != nullptr) *error = "cannot read " + path;
    return false;
  }
  return true;
}

}  // namespace sculper::theme
