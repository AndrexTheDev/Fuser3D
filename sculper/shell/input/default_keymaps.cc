// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Building the factory keymaps from the generated table. The header states why the table exists and
// why a keymap carries a scope; this file is the loop.

#include "default_keymaps.h"

// The generated table declares its own namespaces (`sculper::shell::input::generated`), so it is
// included at file scope rather than inside one.
#include "default_keymaps.inc"

namespace sculper::shell::input {

namespace {

/// A keymap applies in a context when its scope matches, or when the scope is `EMPTY` - Blender's
/// "this is a global keymap" and the reason `Window` reaches every editor.
bool scope_matches(std::string_view wanted, std::string_view actual) {
  return actual == wanted || actual == "EMPTY";
}

}  // namespace

DefaultKeymaps::DefaultKeymaps() {
  for (std::uint32_t index = 0; index < generated::kDefaultKeymapCount; ++index) {
    const generated::DefaultKeymapRow& row = generated::kDefaultKeymaps[index];
    keymaps_[index].emplace(row.name, storage_.data() + row.first, row.count);
    keymaps_[index]->set_scope(row.space_type, row.region_type);
    for (std::uint32_t offset = 0; offset < row.count; ++offset) {
      const generated::DefaultBindingRow& source = generated::kDefaultBindings[row.first + offset];
      Binding binding;
      binding.key = source.key;
      binding.mods = source.mods;
      binding.any_mods = 0;  // the factory data never uses a wildcard mask; `any_modifiers` instead
      binding.any_modifiers = source.any_modifiers;
      binding.value = source.value;
      binding.accepts_repeat = source.accepts_repeat;
      binding.enabled = true;
      binding.op = source.op;
      binding.args = source.args;
      // `add()` refuses an empty operator or a `Key::None`; a generated row with either is a
      // generator bug that would otherwise vanish silently. Counted, not ignored.
      if (!keymaps_[index]->add(binding)) ++dropped_[index];
    }
  }
}

std::uint32_t DefaultKeymaps::dropped() const {
  std::uint32_t total = 0;
  for (const std::uint32_t count : dropped_) total += count;
  return total;
}

std::uint32_t DefaultKeymaps::duplicates() const {
  std::uint32_t total = 0;
  for (const std::optional<Keymap>& keymap : keymaps_) {
    if (keymap.has_value()) total += keymap->duplicates();
  }
  return total;
}

std::uint32_t DefaultKeymaps::binding_count() const {
  std::uint32_t total = 0;
  for (const std::optional<Keymap>& keymap : keymaps_) {
    if (keymap.has_value()) total += keymap->size();
  }
  return total;
}

Keymap* DefaultKeymaps::find(std::string_view name) {
  for (std::optional<Keymap>& keymap : keymaps_) {
    if (keymap.has_value() && keymap->name() == name) return &*keymap;
  }
  return nullptr;
}

const Keymap* DefaultKeymaps::find(std::string_view name) const {
  for (const std::optional<Keymap>& keymap : keymaps_) {
    if (keymap.has_value() && keymap->name() == name) return &*keymap;
  }
  return nullptr;
}

std::uint32_t DefaultKeymaps::matching(std::string_view space_type,
                                       std::string_view region_type, Keymap** out,
                                       std::uint32_t capacity) const {
  std::uint32_t total = 0;
  for (const std::optional<Keymap>& keymap : keymaps_) {
    if (!keymap.has_value()) continue;
    if (!scope_matches(space_type, keymap->space_type())) continue;
    if (!scope_matches(region_type, keymap->region_type())) continue;
    if (out != nullptr && total < capacity) out[total] = const_cast<Keymap*>(&*keymap);
    ++total;
  }
  return total;
}

void DefaultKeymaps::clear(KeymapStack& stack) {
  while (stack.size() > 0) stack.remove(stack.at(0).name());
}

std::uint32_t DefaultKeymaps::default_stack_for(std::string_view space_type,
                                                std::string_view region_type,
                                                KeymapStack& stack) {
  clear(stack);
  std::uint32_t pushed = 0;
  // The global keymap first: F1, Ctrl+Z and the space switcher are reachable from every editor, and
  // an editor keymap that binds the same key wins because it is pushed later in priority order -
  // which is the wrong way round, so the global one goes first.
  if (Keymap* global = find("Window"); global != nullptr) {
    if (stack.push(*global)) ++pushed;
  }
  for (const std::optional<Keymap>& keymap : keymaps_) {
    if (!keymap.has_value()) continue;
    if (keymap->name() == "Window") continue;
    if (keymap->space_type() != space_type) continue;
    if (keymap->region_type() != region_type) continue;
    // The first exact match is the editor's base keymap (`3D View`, `Outliner`, `Text`, ...); the
    // rest of the matching keymaps belong to tools or to gizmos and are activated by those.
    if (stack.push(const_cast<Keymap&>(*keymap))) ++pushed;
    break;
  }
  return pushed;
}

std::uint32_t DefaultKeymaps::build_stack(const std::string_view* names, std::uint32_t count,
                                          KeymapStack& stack, std::uint32_t* missing) {
  std::uint32_t pushed = 0;
  std::uint32_t unknown = 0;
  for (std::uint32_t index = 0; index < count; ++index) {
    Keymap* keymap = find(names[index]);
    if (keymap == nullptr || stack.size() >= KeymapStack::kMaxKeymaps) {
      ++unknown;
      continue;
    }
    if (stack.push(*keymap)) ++pushed;
  }
  if (missing != nullptr) *missing = unknown;
  return pushed;
}

DefaultKeymaps& default_keymaps() {
  static DefaultKeymaps instance;
  return instance;
}

}  // namespace sculper::shell::input
