// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Read a theme back out of the bTheme bytes.
//
// The writer next door produces the file; this reads it. Both exist for the same reason the writer
// does: the application cannot shell out to Python, and a start that cannot say which theme it is
// running is a start that cannot report a bug. What is here is deliberately not a full bTheme
// implementation - the fields this build assigns, and nothing else:
//
//  * **The bytes are the authority, and the table is the map.** `branding/theme/dist/btheme.bin` is the
//    reference file, `sculper/btheme_assignments.h` names the 194 colours this build sets, and
//    `sculper/btheme_offsets.h` says where they live. The reader joins the same three pieces in the
//    other direction; it does not have a second opinion about where a colour is.
//
//  * **A short file is refused, not padded.** Reading a 15 000-byte theme as if it were 15 576 means
//    every field past the end reads whatever the allocator left there, and the theme that "loads fine"
//    is the one that paints one panel in the wrong colour a month later.
//
//  * **An offset outside the image is a finding, not a crash.** The offsets are generated, and a
//    generator that drifts from the pinned DNA would otherwise be a read past the end of a buffer in
//    the one place nobody fuzzes. `out_of_range` counts them and validation fails.
//
//  * **The name has to end.** `char name[64]` is copied out of a .blend and may not be terminated; a
//    reader that hands the caller a `string_view` into the buffer without checking the terminator is a
//    reader that prints the next 4 KB of a theme into a log.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sculper::theme {

/// The theme name, and how many bytes of it were used. `name` points into the caller's buffer.
struct ThemeIdentity {
  std::string_view name;
  bool terminated = false;  ///< the 64-byte field had a NUL in it
};

enum class ThemeVerdict : std::uint8_t {
  kOk = 0,
  kTooSmall,        ///< fewer bytes than a bTheme
  kNoName,          ///< not even the name field fits
  kNameUnterminated,///< 64 bytes of name with no NUL: not a theme this build wrote
  kWrongName,       ///< a valid theme, but not this application's
  kOutOfRange,      ///< an assignment points outside the image
};

/// The stable name of a verdict, for the log and for the self-check's output.
std::string_view verdict_name(ThemeVerdict verdict);

/// A validated view of a theme image. Holds no copy: the span has to outlive it.
class ThemeView {
 public:
  /// Validates `image` against the assignment table. `expected_name` empty means "any name".
  static ThemeView read(std::span<const std::uint8_t> image, std::string_view expected_name);

  ThemeVerdict verdict() const { return verdict_; }
  bool ok() const { return verdict_ == ThemeVerdict::kOk; }
  const ThemeIdentity& identity() const { return identity_; }

  /// Assignments that resolved to an offset inside the image.
  std::size_t fields() const { return fields_; }
  /// Assignments whose generated offset is outside the image (a drift finding, not a normal state).
  std::size_t out_of_range() const { return out_of_range_; }

  /// The colour of `path`, as written by the writer. False for an unknown path or a bad view.
  bool colour(std::string_view path, std::array<std::uint8_t, 4>* rgba) const;

 private:
  std::span<const std::uint8_t> image_{};
  ThemeVerdict verdict_ = ThemeVerdict::kTooSmall;
  ThemeIdentity identity_{};
  std::size_t fields_ = 0;
  std::size_t out_of_range_ = 0;
};

/// Reads a whole file into `bytes`. `error` names the reason on failure (the OS's words).
bool read_theme_file(const std::string& path, std::vector<std::uint8_t>* bytes,
                     std::string* error);

}  // namespace sculper::theme
