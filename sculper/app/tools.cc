// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The tool table, and the lookup that finds a tool's button row in the factory keymaps. The header says
// why this is a keymap and not a flag; this file is a table and four lookups.

#include "tools.h"

#include <cstring>

#include "../shell/input/default_keymaps.h"

namespace sculper::app {

namespace {

using shell::input::Binding;
using shell::input::Key;
using shell::input::Keymap;

// Order is the toolbar's order, and the box tool comes first because it is the active one: a viewport
// that starts in Tweak has no way to subtract with the button until the toolbar exists.
constexpr ToolInfo kTools[] = {
    {Tool::kSelectBox, "Select Box", "builtin.select_box", "3D View Tool: Select Box"},
    {Tool::kTweak, "Tweak", "builtin.select", "3D View Tool: Tweak"},
};

constexpr std::uint32_t kToolCount = sizeof(kTools) / sizeof(kTools[0]);

}  // namespace

const ToolInfo* tool_table() { return kTools; }

std::uint32_t tool_count() { return kToolCount; }

const ToolInfo* tool_info(Tool tool) {
  for (const ToolInfo& info : kTools) {
    if (info.tool == tool) return &info;
  }
  return nullptr;
}

bool tool_from_name(std::string_view name, Tool* tool) {
  if (tool == nullptr) return false;
  for (const ToolInfo& info : kTools) {
    if (name == info.name || name == info.id || name == info.keymap) {
      *tool = info.tool;
      return true;
    }
  }
  return false;
}

Keymap* tool_keymap(Tool tool) {
  const ToolInfo* info = tool_info(tool);
  if (info == nullptr) return nullptr;
  // The factory table is the reference; a tool whose keymap is not in it is a tool this build cannot
  // honour, and the nullptr is how that becomes a refusal in `open` instead of a dead button.
  return shell::input::default_keymaps().find(info->keymap);
}

const Binding* tool_button_row(Tool tool) {
  Keymap* keymap = tool_keymap(tool);
  if (keymap == nullptr) return nullptr;
  // The first left-button row: which *instant* it is bound at (`CLICK` for Tweak, `CLICK_DRAG` for the
  // box) is the reference's business, and it is what makes a click select and a drag draw. The row is
  // returned whole so that a report can quote the value and not only the operator.
  for (std::uint32_t index = 0; index < keymap->size(); ++index) {
    const Binding& binding = keymap->at(index);
    if (binding.key == Key::MouseLeft) return &binding;
  }
  return nullptr;
}

std::string_view tool_operator(Tool tool) {
  const Binding* row = tool_button_row(tool);
  return row == nullptr ? std::string_view{} : row->op;
}

}  // namespace sculper::app
