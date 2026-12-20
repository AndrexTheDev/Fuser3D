// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The JSON writer. The header states why it dumps the shell's data instead of the generated table.

#include "keymap_dump.h"

namespace sculper::shell::input {
namespace {

/// Blender's spelling for the modifier fields, in the order its own `MODIFIER_FIELDS` uses. `hyper`
/// is a separate field in that schema, so it is not in this list.
struct ModifierName {
  ModifierMask bit;
  std::string_view name;
};

constexpr ModifierName kModifierNames[] = {
    {kShift, "shift"},
    {kCtrl, "ctrl"},
    {kAlt, "alt"},
    {kOs, "oskey"},
};

}  // namespace

KeymapDump::KeymapDump(char* buffer, std::size_t capacity)
    : buffer_(buffer), capacity_(buffer == nullptr ? 0 : capacity) {}

void KeymapDump::append(std::string_view text) {
  if (truncated_) return;
  // One byte is kept back for the terminator, so a dump that exactly fills the buffer is still a
  // valid C string. A dump that overflows is marked, never half-written and returned as if whole.
  if (used_ + text.size() + 1 > capacity_) {
    truncated_ = true;
    return;
  }
  for (const char character : text) buffer_[used_++] = character;
  buffer_[used_] = '\0';
}

void KeymapDump::append_escaped(std::string_view text) {
  if (truncated_) return;
  append("\"");
  for (const char character : text) {
    switch (character) {
      case '"': append("\\\""); break;
      case '\\': append("\\\\"); break;
      case '\n': append("\\n"); break;
      case '\r': append("\\r"); break;
      case '\t': append("\\t"); break;
      default:
        // Control characters never appear in a keymap, but a property value is opaque text and
        // could. Emitting them raw would produce a JSON file no parser accepts.
        if (static_cast<unsigned char>(character) < 0x20) {
          constexpr char kHex[] = "0123456789abcdef";
          char escape[7] = {'\\', 'u', '0', '0', '\0', '\0', '\0'};
          escape[4] = kHex[(static_cast<unsigned char>(character) >> 4) & 0x0F];
          escape[5] = kHex[static_cast<unsigned char>(character) & 0x0F];
          append(std::string_view(escape, 6));
        } else {
          append(std::string_view(&character, 1));
        }
    }
  }
  append("\"");
}

void KeymapDump::append_mods(ModifierMask mods) {
  append("[");
  bool first = true;
  for (const ModifierName& entry : kModifierNames) {
    if ((mods & entry.bit) == 0) continue;
    if (!first) append(",");
    append_escaped(entry.name);
    first = false;
  }
  append("]");
}

void KeymapDump::begin(std::string_view producer) {
  append("{\"schema\":1,\"producer\":");
  append_escaped(producer);
  append(",\"keymaps\":{");
}

void KeymapDump::append_binding(const Binding& binding) {
  append("{\"op\":");
  append_escaped(binding.op);
  append(",\"key\":");
  append_escaped(key_name(binding.key));
  append(",\"value\":");
  append_escaped(value_name(binding.value));
  append(",\"mods\":");
  append_mods(binding.mods);
  append(",\"any\":");
  append(binding.any_modifiers ? "true" : "false");
  append(",\"any_mods\":");
  // The factory data never sets this, but a user keymap can, and a dump that dropped it would
  // describe a different keymap than the one the matcher uses.
  append_mods(binding.any_mods);
  append(",\"repeat\":");
  append(binding.accepts_repeat ? "true" : "false");
  append(",\"hyper\":");
  append((binding.mods & kHyper) != 0 ? "true" : "false");
  append(",\"enabled\":");
  append(binding.enabled ? "true" : "false");
  if (!binding.args.empty()) {
    // The properties are already canonical JSON (see `Binding::args`); they are written as a JSON
    // *string* so that the field stays opaque to us and the reader re-parses it once.
    append(",\"args\":");
    append_escaped(binding.args);
  }
  append("}");
}

void KeymapDump::keymap(const Keymap& map) {
  if (!first_keymap_) append(",");
  first_keymap_ = false;
  append_escaped(map.name());
  append(":{\"space_type\":");
  append_escaped(map.space_type());
  append(",\"region_type\":");
  append_escaped(map.region_type());
  append(",\"bindings\":[");
  for (std::uint32_t index = 0; index < map.size(); ++index) {
    if (index > 0) append(",");
    append_binding(map.at(index));
  }
  append("]}");
}

void KeymapDump::end() { append("}}"); }

std::size_t dump_keymaps(const Keymap* const* maps, std::uint32_t count, std::string_view producer,
                         char* buffer, std::size_t capacity) {
  if (maps == nullptr || buffer == nullptr || capacity == 0) return 0;
  KeymapDump dump(buffer, capacity);
  dump.begin(producer);
  for (std::uint32_t index = 0; index < count; ++index) {
    if (maps[index] == nullptr) continue;
    dump.keymap(*maps[index]);
  }
  dump.end();
  if (dump.truncated()) {
    buffer[0] = '\0';
    return 0;
  }
  return dump.size();
}

}  // namespace sculper::shell::input
