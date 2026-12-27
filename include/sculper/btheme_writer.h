// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Assemble a theme into the byte layout of Blender's bTheme.
//
// The offsets come from `sculper/btheme_offsets.h`, which is generated from a layout that gcc
// measured on the pinned DNA header - not from arithmetic, and not from a table maintained by
// hand. The assignment table (`sculper/btheme_assignments.h`) carries paths and colours; this
// writer joins the two.
//
// Why a writer in the core at all: Python already produces `branding/theme/dist/btheme.bin`, and
// that file is the reference. The application cannot shell out to Python at runtime, so the same
// bytes have to be producible here - and test_btheme_writer.cc compares both byte for byte. Two
// implementations that agree on every byte are worth more than one implementation and a promise.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <span>

namespace sculper::theme {

/// The size of one bTheme, measured from the pinned DNA. Anything that writes into a .blend
/// must allocate exactly this much.
inline constexpr std::size_t kBThemeSize = 15576;

/// Where the theme name lives inside bTheme (`char name[64]` after the two ListBase pointers).
inline constexpr std::size_t kBThemeNameOffset = 16;
inline constexpr std::size_t kBThemeNameCapacity = 64;

struct WriteResult {
  /// Number of colour fields written.
  std::size_t fields = 0;
  /// Path of the first assignment that could not be placed, or empty. A theme that silently
  /// drops a colour is the failure this whole pipeline exists to prevent.
  std::string_view failed_path{};

  [[nodiscard]] bool ok() const
  {
    return failed_path.empty();
  }
};

/// Fill `image` with the Sculper theme: the name, then every assignment at its measured offset.
///
/// The buffer must be at least kBThemeSize bytes; it is filled with zeros first, so unmapped
/// fields keep the value Blender's defaults would give them rather than leftovers from memory.
/// Returns the number of fields written and, if something could not be placed, the path.
WriteResult write_theme(std::span<std::uint8_t> image, std::string_view theme_name);

/// Write a single colour at an explicit offset. Exposed for tests and for a future writer that
/// wants to place individual fields (undo, theme diffing).
bool write_colour(std::span<std::uint8_t> image, std::size_t offset, std::uint8_t r,
                  std::uint8_t g, std::uint8_t b, std::uint8_t a);

}  // namespace sculper::theme
