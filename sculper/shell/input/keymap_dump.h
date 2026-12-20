// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Writing the shell's keymaps out as JSON, so they can be compared with Blender's.
//
// This is the second half of the promise in document 06: the reference says what Blender's factory
// keymaps are, `default_keymaps.h` turns that into `Keymap` objects, and this file writes those
// objects back out *without looking at the table they came from*. If the loader dropped a binding,
// reordered two of them, or lost a property, the difference appears here - which is why the diff
// runs against the shell's own data structures rather than against the generated include.
//
// The writer appends into a fixed buffer: no allocation, no `<sstream>`, no locale. A dump that does
// not fit is *truncated and flagged*, never silently cut in the middle of a string that a parser
// would then read as something else - a truncated dump must be an error, not a different keymap.
//
// The schema is the one in `sdna/keymap-5.2.json`, with our names for the keys (`LMB` rather than
// `LEFTMOUSE`); `tools/compat/keymap_dump.py --cpp` translates and compares.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "keymap.h"

namespace sculper::shell::input {

/// Appends one `{"schema":1,...}` document describing a set of keymaps.
class KeymapDump {
 public:
  KeymapDump(char* buffer, std::size_t capacity);

  /// Opens the document. `producer` is what ends up in the `producer` field: the tool or program
  /// that wrote the dump, so a diff of two dumps says where each came from.
  void begin(std::string_view producer);
  /// Writes one keymap. Its name, space and region come from the `Keymap` itself.
  void keymap(const Keymap& map);
  /// Closes the document.
  void end();

  std::size_t size() const { return used_; }
  /// The buffer was too small: what is in it is a prefix, and the caller must not read it as JSON.
  bool truncated() const { return truncated_; }

 private:
  void append(std::string_view text);
  void append_escaped(std::string_view text);
  void append_mods(ModifierMask mods);
  void append_binding(const Binding& binding);

  char* buffer_;
  std::size_t capacity_;
  std::size_t used_ = 0;
  bool truncated_ = false;
  bool first_keymap_ = true;
};

/// Convenience: dump `count` keymaps into `buffer`, terminated with a NUL when there is room.
/// Returns the number of bytes of JSON written, or 0 when the document did not fit.
std::size_t dump_keymaps(const Keymap* const* maps, std::uint32_t count, std::string_view producer,
                         char* buffer, std::size_t capacity);

}  // namespace sculper::shell::input
