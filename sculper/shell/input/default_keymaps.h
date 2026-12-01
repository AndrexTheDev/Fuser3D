// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The factory keymaps: Blender's own, as `Keymap` objects the shell can dispatch through.
//
// `sdna/keymap-5.2.json` is the pinned reference (280 keymaps, 3.095 bindings), and
// `default_keymaps.inc` is that reference in the C++ vocabulary. This file is the step between the
// table and the shell: it builds real `Keymap` objects with fixed storage, and it therefore
// exercises the same `add()`, the same `kMaxBindings` and the same duplicate detection that a user's
// edited keymap goes through. If the loader drops a binding because a table was too small, that is a
// number here and a difference in `keymap_dump.cc`, not a shortcut that silently stops working.
//
// Two things the reference forced into the design:
//
//   * **A keymap has a scope.** Blender's are bound to an editor (`space_type`: `VIEW_3D`,
//     `OUTLINER`, or `EMPTY` for the global ones) and a region (`WINDOW`, `UI`, `PREVIEW`,
//     `TEMPORARY`). 280 keymaps cannot all be active at once - `KeymapStack` holds 16 - so the
//     registry is the whole set and `select()` builds the stack for the editor in front of the user.
//     A `Window` keymap firing inside a text field is exactly the class of bug this prevents.
//   * **`any` is not a wildcard mask.** 309 bindings say `any=True`, which means "regardless of
//     modifiers, including none". `Binding::any_mods` requires at least one of its bits to be held,
//     which is a different rule, so the factory data uses `Binding::any_modifiers`.
//
// Everything here is sized at compile time: `DefaultKeymaps` is one object with ~200 KB of storage,
// built once at startup, and the frame path only ever reads from it.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "keymap.h"

namespace sculper::shell::input {

/// The factory keymaps, built from the generated table.
class DefaultKeymaps {
 public:
  /// What the reference says, spelled out so a test can compare without reading the JSON.
  static constexpr std::uint32_t kKeymapCount = 280;
  static constexpr std::uint32_t kBindingCount = 3095;
  static constexpr std::uint32_t kEmptyKeymaps = 21;
  static constexpr std::uint32_t kOperatorCount = 1160;

  DefaultKeymaps();

  DefaultKeymaps(const DefaultKeymaps&) = delete;
  DefaultKeymaps& operator=(const DefaultKeymaps&) = delete;

  std::uint32_t size() const { return kKeymapCount; }
  Keymap& at(std::uint32_t index) { return *keymaps_[index]; }
  const Keymap& at(std::uint32_t index) const { return *keymaps_[index]; }

  /// Bindings the loader could not place, summed over every keymap. A non-zero value means the
  /// table and `Keymap::kMaxBindings` disagree, which the test treats as a failure.
  std::uint32_t dropped() const;
  /// Bindings that share key, modifiers and value inside one keymap: they are unreachable after the
  /// first, so the reference having any would be a bug worth knowing about.
  std::uint32_t duplicates() const;
  /// Every binding in the registry, for a dump or a diff.
  std::uint32_t binding_count() const;

  /// The keymap with that name, or nullptr. Names are unique - `KeymapStack::push` refuses a
  /// duplicate - so a lookup by name is unambiguous.
  Keymap* find(std::string_view name);
  const Keymap* find(std::string_view name) const;

  /// Every keymap that applies in one context, in reference order: the ones whose scope matches,
  /// plus the global ones (`EMPTY`). Writes at most `capacity` pointers and *returns the total*, so a
  /// caller with a small array learns what it did not get.
  ///
  /// 183 keymaps match `VIEW_3D`/`WINDOW`, which is the reason this is a query and not a stack:
  /// `KeymapStack` holds 16 and is a *priority* structure, not a registry. Blender's model is the
  /// same - a context activates a handful of keymaps (the global one, the editor's, the active
  /// tool's, and a modal one on top), it does not push all 183.
  std::uint32_t matching(std::string_view space_type, std::string_view region_type,
                         Keymap** out, std::uint32_t capacity) const;

  /// The stack Blender would have active for one editor: the global `Window` keymap first (highest
  /// priority), then the editor's own keymap - the first one registered with exactly this space and
  /// region, which is `3D View` for `VIEW_3D`, `Outliner` for `OUTLINER`, `Text` for `TEXT_EDITOR`.
  /// Tool keymaps are not included: they are activated by the tool, not by the editor.
  ///
  /// `stack` is emptied first. Returns the number of keymaps pushed.
  std::uint32_t default_stack_for(std::string_view space_type, std::string_view region_type,
                                  KeymapStack& stack);

  /// Push the named keymaps in the given order, names being priority. Returns how many were pushed;
  /// `missing` receives the number of names the registry does not know, because a typo in a keymap
  /// name is a shortcut that silently stops working.
  std::uint32_t build_stack(const std::string_view* names, std::uint32_t count, KeymapStack& stack,
                            std::uint32_t* missing = nullptr);

  /// Empty the stack. Exposed because `KeymapStack` has no `clear()` by design: removing by name is
  /// the only way out, so that a stack cannot be emptied behind a keymap's back.
  static void clear(KeymapStack& stack);

 private:
  std::array<std::optional<Keymap>, kKeymapCount> keymaps_;
  std::array<Binding, kBindingCount> storage_;
  std::array<std::uint32_t, kKeymapCount> dropped_ = {};
};

/// The process-wide factory keymaps, built on first use. One instance, because it is ~200 KB of
/// read-only data and because two copies could disagree after a user edit.
DefaultKeymaps& default_keymaps();

}  // namespace sculper::shell::input
