// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The tools: the keymaps that own the left mouse button.
//
// A viewport has one pointer and two keymaps that both want it. The editor keymap (`3D View`) binds
// the middle and right buttons, the wheel and the numpad views; the left button belongs to whichever
// *tool* is active, and the tool's keymap sits in front of the editor's. That is the whole reason this
// file exists: until now the left button was the application's own (`if (event.key != MouseLeft)
// dispatch`), which worked and was untrue - the reference says the button is a row in
// `3D View Tool: Tweak` or `3D View Tool: Select Box`, and a row is data.
//
// Nothing here is copied out of the reference by hand. A tool is a *name* and a *keymap name*; the
// operator a tool's button invokes is read back out of the factory table (`tool_operator`), which is why
// a mistyped keymap name is a test failure and not a button that silently does nothing:
//
//   Tool::kTweak      -> "3D View Tool: Tweak"      -> LMB(CLICK)      -> view3d.select
//   Tool::kSelectBox  -> "3D View Tool: Select Box" -> LMB(CLICK_DRAG) -> view3d.select_box
//
// Two decisions:
//
//   * **A tool is a keymap, not a flag.** `Tool` has no "mode" of its own and the application has no
//     switch over it: arming a tool pushes that keymap at the front of the stack and disarming it takes
//     it out again. The button's meaning then comes from the same resolver as every other key, with
//     the same refusal for an operator this build does not have.
//   * **The default tool is Select Box**, because that is what a drag draws in Blender: the four rows
//     of `3D View Tool: Select Box` are the four verbs of a band (`NEW`, `ADD`, `SUB`, `AND`), and the
//     modifiers are in the rows rather than in our arithmetic. Tweak is the other one, and it is the
//     one `B` hands the pointer to for a single gesture.

#pragma once

#include <cstdint>
#include <string_view>

#include "../shell/input/keymap.h"

namespace sculper::app {

/// The tools this build can hand the pointer to. A tool without a keymap in the factory table cannot
/// be named here: `tool_keymap` would answer nullptr and `open` refuses.
enum class Tool : std::uint8_t { kSelectBox = 0, kTweak };

/// What a tool is: its display name, the factory keymap that carries its rows and the id Blender's
/// toolbar knows it by (`builtin.select_box`, `builtin.select`).
struct ToolInfo {
  Tool tool;
  const char* name;    ///< "Select Box", "Tweak" - the words the toolbar shows
  const char* id;      ///< "builtin.select_box", "builtin.select" - the reference's name for the tool
  const char* keymap;  ///< "3D View Tool: Select Box" - where the tool's rows live
};

/// The table, in the order the toolbar lists them. `tool_count()` does not include a terminator.
const ToolInfo* tool_table();
std::uint32_t tool_count();
const ToolInfo* tool_info(Tool tool);

/// Accepts the display name ("Select Box"), the keymap name ("3D View Tool: Select Box") and the id
/// ("builtin.select_box"), exactly - a tool is a vocabulary entry, and a fuzzy match would make
/// `builtin.select` and `builtin.select_box` the same tool on the days it felt like it.
bool tool_from_name(std::string_view name, Tool* tool);

/// The factory keymap a tool's rows live in, or nullptr. Borrowed from `default_keymaps()`.
shell::input::Keymap* tool_keymap(Tool tool);

/// The operator the tool's left button invokes, read out of that keymap: the first `MouseLeft` row,
/// which is `view3d.select_box` for Select Box and `view3d.select` for Tweak. Empty when the keymap has
/// no left-button row at all - a tool with no button is not a tool, and the caller refuses it.
std::string_view tool_operator(Tool tool);

/// The row `tool_operator` read, for a report: which key value (`CLICK_DRAG`, `CLICK`) makes the tool
/// a tool. Nullptr when there is none.
const shell::input::Binding* tool_button_row(Tool tool);

}  // namespace sculper::app
