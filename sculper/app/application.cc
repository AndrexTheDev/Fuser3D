// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.h"

#include "sculper/theme_tokens.h"
#include "../shell/input/default_keymaps.h"

#include <algorithm>
#include <cstring>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace sculper::app {
namespace {

using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::Rgba;
using sculper::shell::Rect;
using sculper::shell::Scaler;
using sculper::shell::editors::Area;
using sculper::shell::editors::EditorKind;
using sculper::shell::editors::Layout;
using sculper::shell::editors::Palette;
using sculper::shell::editors::PlacedArea;
using sculper::shell::editors::layout_areas;

/// The smallest window that can hold three editors. Below this the layout would start dropping
/// headers and sidebars, and a "window" that is all chrome is a failure the user should read, not
/// discover by resizing.
constexpr std::int32_t kMinWidth = 640;
constexpr std::int32_t kMinHeight = 400;

/// The colour a selected object's silhouette is drawn in - the same amber the overlay uses for a
/// selected handle, so the mark inside the picture and the mark on the frame say the same thing.
constexpr shell::Rgba kSelectionColour{255, 170, 40, 255};

/// The chrome: a top bar with the menu row, a status bar, and three editors between them. Logical
/// units, so the same numbers hold at every scale.
constexpr float kTopBar = 28.0f;
constexpr float kStatusBar = 22.0f;
constexpr float kOutlinerWidth = 280.0f;
constexpr float kPropertiesWidth = 320.0f;

consteval Rgba rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
  return Rgba{r, g, b, a};
}

/// The scene the first window shows. Not a file format, not an editor model: eight rows that make the
/// Outliner and the Properties editor something other than an empty ground, so that a frame shows
/// what the passes actually draw. The moment there is a document, this array is what it replaces.
struct SampleRow {
  const char* name;
  std::uint8_t depth;
  sculper::shell::editors::ItemType type;
  bool has_children;
  bool expanded;
  bool selected;
  bool active;
};

constexpr SampleRow kSampleScene[] = {
    {"Scene", 0, sculper::shell::editors::ItemType::kCollection, true, true, false, false},
    {"Cube", 1, sculper::shell::editors::ItemType::kMesh, false, true, true, true},
    {"Camera", 1, sculper::shell::editors::ItemType::kCamera, false, true, false, false},
    {"Sun", 1, sculper::shell::editors::ItemType::kLight, false, true, false, false},
    {"Collection", 1, sculper::shell::editors::ItemType::kCollection, true, true, false, false},
    {"Sphere", 2, sculper::shell::editors::ItemType::kObject, false, true, false, false},
    {"Empty", 2, sculper::shell::editors::ItemType::kEmpty, false, true, false, false},
};

constexpr sculper::shell::editors::PropertyRow kTransformRows[] = {
    {"Location X", "0.00 m", sculper::shell::editors::PropertyKind::kFloat, 1, false, false, 0.5f, false},
    {"Location Y", "0.00 m", sculper::shell::editors::PropertyKind::kFloat, 2, false, false, 0.5f, false},
    {"Location Z", "1.20 m", sculper::shell::editors::PropertyKind::kFloat, 3, true, false, 0.62f, false},
    {"Rotation Z", "45\u00b0", sculper::shell::editors::PropertyKind::kEnum, 4, false, false, 0.25f, false},
    {"Scale", "1.00", sculper::shell::editors::PropertyKind::kFloat, 5, false, false, 0.10f, false},
};

constexpr sculper::shell::editors::PropertyRow kMaterialRows[] = {
    {"Base Colour", "#8FE04C", sculper::shell::editors::PropertyKind::kColor, 16, false, false, -1.0f, false},
    {"Roughness", "0.42", sculper::shell::editors::PropertyKind::kFloat, 17, false, false, 0.42f, false},
    {"Metallic", "0.00", sculper::shell::editors::PropertyKind::kFloat, 18, false, true, 0.0f, false},
    {"Visible", "", sculper::shell::editors::PropertyKind::kBool, 19, false, false, -1.0f, true},
};

/// A theme colour or a fallback. The fallback is not "we do not care": it is what the shell looked
/// like before a theme existed, and a missing token is a drift finding the self-check reports
/// separately - so the frame still renders and the picture still means something.
Rgba theme_colour(const sculper::theme::ThemeView& view, const char* path, Rgba fallback) {
  std::array<std::uint8_t, 4> value{};
  if (!view.ok() || !view.colour(path, &value)) return fallback;
  return Rgba{value[0], value[1], value[2], value[3]};
}

/// Which of the three palettes belongs to an editor kind. The three editors this window shows, and a
/// fallback for the others.
std::size_t palette_slot(EditorKind kind) {
  switch (kind) {
    case EditorKind::kOutliner:
      return 0;
    case EditorKind::kViewport:
      return 1;
    case EditorKind::kProperties:
      return 2;
    default:
      return 0;
  }
}

/// A point of the picture's pixels as a window pixel: the blit scales the picture into the viewport's
/// image rect, so the inverse is the same rectangle read backwards. Both directions live here so that
/// `pick` cannot disagree with the overlay about where an object is.
sculper::shell::Point window_point_of_image_pixel(const sculper::shell::Rect& rect,
                                                 const shell::Surface& image, float px, float py) {
  const float sx = static_cast<float>(rect.x) +
                   (px + 0.5f) * static_cast<float>(rect.w) / static_cast<float>(image.width());
  const float sy = static_cast<float>(rect.y) +
                   (py + 0.5f) * static_cast<float>(rect.h) / static_cast<float>(image.height());
  return sculper::shell::Point{static_cast<std::int32_t>(sx), static_cast<std::int32_t>(sy)};
}

}  // namespace

const char* modal_op_name(ModalOp op) {
  switch (op) {
    case ModalOp::kGesture:
      return "gesture";
    case ModalOp::kTranslate:
      return "translate";
    case ModalOp::kRotate:
      return "rotate";
    case ModalOp::kScale:
      return "scale";
    case ModalOp::kRedoLast:
      return "redo_last";
    case ModalOp::kNone:
      break;
  }
  return "none";
}

const char* transform_kind_name(TransformKind kind) {
  switch (kind) {
    case TransformKind::kRotate:
      return "rotate";
    case TransformKind::kScale:
      return "resize";
    case TransformKind::kTranslate:
      break;
  }
  return "translate";
}

bool Application::setup_keymaps(std::string* reason) {
  using shell::input::Binding;
  using shell::input::Key;
  using shell::input::KeyValue;

  keymaps_ = shell::input::KeymapStack();
  user_bindings_ = {};
  user_keymap_.emplace("Sculper", user_bindings_.data(),
                       static_cast<std::uint32_t>(user_bindings_.size()));
  user_keymap_->set_scope("EMPTY", "WINDOW");
  // Two rows, and each has a reason the reference cannot supply for *this* build.
  //
  // The first: Blender has no global Escape binding. Escape is the `CANCEL` entry of whichever modal
  // keymap is on top, and this build has no modals - so the honest row says `sculper.gesture_cancel`, a
  // name that cannot be mistaken for Blender's.
  Binding cancel;
  cancel.key = Key::Escape;
  cancel.value = KeyValue::Press;
  cancel.op = operator_name(Operator::kGestureCancel);
  // The second: `Shift+N` is `mesh.normals_make_consistent` in the reference's `Mesh` keymap, and `Mesh`
  // is edit mode - a layer this build does not have, because it has no edit mode at all. Key and verb are
  // the reference's; the operator behind the row is ours and narrower (it derives the normals from the
  // winding, it does not flip faces to make them consistent), because a row naming an operator this build
  // does not have would be a hole with a name.
  Binding normals;
  normals.key = Key::N;
  normals.mods = shell::input::kShift;
  normals.value = KeyValue::Press;
  normals.op = operator_name(Operator::kRecalculateNormals);
  // The `Home` row this keymap carried for one step (`sculper.view_reset`) is gone and stays gone: a
  // binding of our own that the reference *can* express - `Home -> view3d.view_all` frames everything,
  // `Numpad0 -> view3d.view_camera` is the way back to the scene's own camera - is one that should not
  // exist. Neither row above can be expressed that way: one has no reference binding at all, the other
  // sits in a layer that is missing here.
  if (!user_keymap_->add(cancel) || !user_keymap_->add(normals)) {
    if (reason != nullptr) *reason = "the shell's own keymap refused one of its two rows";
    return false;
  }
  if (!keymaps_.push(*user_keymap_)) {
    if (reason != nullptr) *reason = "the keymap stack is full before the factory keymaps are in it";
    return false;
  }
  // The reference's own order, most specific first: the editor in front of the user, then the mode's
  // global keymap, then `Window`, which is Blender's global one and the last to be asked. A stack that
  // is missing one of these is a whole class of keys that stops working silently, so it is a refusal.
  // `Object Mode` is where the reference keeps A / Alt+A / Ctrl+I; `Object Non-modal` is the small
  // per-mode keymap next to it. Both are `EMPTY`/`WINDOW` in the data, which is Blender's way of saying
  // "this keymap belongs to the window, gated by the mode the editor is in".
  // ... and the tool's keymap in front of the editor's, because the left button is the tool's: `3D View
  // Tool: Select Box` binds it as `CLICK_DRAG`, and `3D View` only claims the right button. The tool
  // layer is rebuilt by `set_tool`, which is the only thing that moves it.
  if (!push_tool_layer(tool_, reason)) return false;
  const std::string_view wanted[] = {"3D View", "Object Mode", "Object Non-modal", "Window"};
  std::uint32_t missing = 0;
  sculper::shell::input::DefaultKeymaps& factory = sculper::shell::input::default_keymaps();
  factory.build_stack(wanted, 4, keymaps_, &missing);
  if (missing != 0) {
    if (reason != nullptr) {
      *reason = "the factory keymaps are missing " + std::to_string(missing) +
                " of the 4 that make the 3D view's stack";
    }
    return false;
  }
  // ... and the reference's `Screen` layer *behind* `Window`, which is where its own hierarchy puts it
  // (`KM_HIERARCHY` in `bpy_extras/keyconfig_utils.py` lists `Window` above `Screen`): the screen-wide
  // commands - undo, redo, fullscreen, render - are the last thing asked, and nothing this build binds
  // in `Sculper`, `3D View`, `Object Mode` or `Window` shares a chord with them.
  if (!build_screen_keymap(reason)) return false;
  if (!keymaps_.push(*screen_keymap_)) {
    if (reason != nullptr) *reason = "the keymap stack is full before `Screen` is in it";
    return false;
  }
  if (!build_modal_keymap(reason)) return false;
  if (!build_transform_modal(reason)) return false;
  const std::uint32_t dropped = factory.dropped();
  if (dropped != 0) {
    if (reason != nullptr) {
      *reason = "the factory keymap table lost " + std::to_string(dropped) +
                " bindings on the way into the keymaps";
    }
    return false;
  }
  return true;
}

bool Application::push_tool_layer(Tool tool, std::string* reason) {
  using shell::input::Keymap;
  const ToolInfo* info = tool_info(tool);
  Keymap* tool_map = tool_keymap(tool);
  if (info == nullptr || tool_map == nullptr) {
    if (reason != nullptr) *reason = "the factory keymaps have no 3D view tool to put the pointer in";
    return false;
  }
  // A tool whose button names an operator this build does not have would be a button that does nothing
  // and says nothing: that is the state the whole operator table exists to avoid, so it is a refusal
  // here, once, with the operator's name in the sentence.
  if (find_operator(tool_operator(tool)) == Operator::kNone) {
    if (reason != nullptr) {
      *reason = std::string("the ") + info->name + " tool's button is " +
                std::string(tool_operator(tool)) + ", which this build does not have";
    }
    return false;
  }
  // Out with the old, in with the new, and the shell's own rows back in front of it. `raise` is the
  // reason the stack removes by name: a tool layer cannot be left behind behind someone's back.
  for (std::uint32_t index = 0; index < tool_count(); ++index) {
    const ToolInfo& other = tool_table()[index];
    if (other.tool != tool) keymaps_.remove(other.keymap);
  }
  keymaps_.remove(info->keymap);
  if (!keymaps_.push(*tool_map) || !keymaps_.raise(info->keymap)) {
    if (reason != nullptr) *reason = "the keymap stack refused the tool's keymap";
    return false;
  }
  // The popup sits between the shell's own rows and the tool while it is open: `W` has to reach
  // `wm.tool_set_by_id` and not whatever the tool's keymap would have said about it.
  if (toolbar_open_ && !keymaps_.raise("Toolbar Popup")) {
    if (reason != nullptr) *reason = "the keymap stack lost the toolbar popup";
    return false;
  }
  if (user_keymap_.has_value() && !keymaps_.raise(user_keymap_->name())) {
    if (reason != nullptr) *reason = "the keymap stack lost the shell's own keymap";
    return false;
  }
  // ... and the modal map in front of even that while a drag is open: `Esc` during a band is the modal's
  // `CANCEL`, and it has to be the first answer the stack gives.
  // The adjust panel rides on the same six rows as the move - it *is* a transform the user is
  // adjusting - while a band has its own map.
  const bool transform_modal =
      modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale ||
      modal_ == ModalOp::kRedoLast;
  if (modal_ != ModalOp::kNone && !keymaps_.raise(transform_modal
                                                    ? std::string_view("Sculper Transform")
                                                    : std::string_view("Sculper Modal"))) {
    if (reason != nullptr) *reason = "the keymap stack lost the modal keymap";
    return false;
  }
  return true;
}

void Application::refresh_toolbar_rows() {
  using shell::input::Binding;
  for (std::uint32_t index = 0; index < toolbar_row_count_; ++index) {
    const std::string_view label(toolbar_labels_[index].data());
    Tool tool = Tool::kSelectBox;
    const bool known = tool_from_name(label, &tool) && tool_info(tool) != nullptr &&
                       find_operator(tool_operator(tool)) != Operator::kNone;
    toolbar_rows_[index].available = known;
    toolbar_rows_[index].active = known && tool == tool_;
  }
}

bool Application::open_toolbar(std::string* reason) {
  using shell::input::Binding;
  using shell::input::Keymap;
  Keymap* popup = shell::input::default_keymaps().find("Toolbar Popup");
  if (popup == nullptr) {
    if (reason != nullptr) *reason = "the factory keymaps have no `Toolbar Popup` to open";
    return false;
  }
  // The rows are the keymap's rows: every binding that invokes `wm.tool_set_by_id`, with the tool id it
  // names. Nothing here decides what a toolbar lists - the reference does, and a tool this build does
  // not have stays in the list with its id and no halo.
  toolbar_row_count_ = 0;
  for (std::uint32_t index = 0; index < popup->size() && toolbar_row_count_ < kToolbarRows; ++index) {
    const Binding& binding = popup->at(index);
    if (binding.op != "wm.tool_set_by_id") continue;
    std::string_view id;
    if (!read_string_arg(binding.args, "name", &id)) continue;
    char key[24] = {};
    format_binding(binding, key, sizeof(key));
    // `format_binding` appends the value in parentheses for CLICK and CLICK_DRAG rows; a popup lists
    // keys, and these rows are presses, so the plain spelling is what the column shows.
    const std::string_view key_text(key);
    const std::size_t paren = key_text.find('(');
    const std::size_t key_length = std::min(paren == std::string_view::npos ? key_text.size() : paren,
                                            toolbar_keys_[toolbar_row_count_].size() - 1);
    std::memcpy(toolbar_keys_[toolbar_row_count_].data(), key_text.data(), key_length);
    toolbar_keys_[toolbar_row_count_][key_length] = '\0';
    // The label is the tool's own name when this build has the tool, and the reference's id when it does
    // not: a dimmed row that says `builtin.transform` is telling the truth about what is missing, and a
    // row that says "Move" would claim a tool that is not here.
    Tool known_tool = Tool::kSelectBox;
    const bool known = tool_from_name(id, &known_tool);
    const std::string_view text = known ? std::string_view(tool_info(known_tool)->name) : id;
    auto& label = toolbar_labels_[toolbar_row_count_];
    const std::size_t label_length = std::min(text.size(), label.size() - 1);
    std::memcpy(label.data(), text.data(), label_length);
    label[label_length] = '\0';
    toolbar_rows_[toolbar_row_count_].key = toolbar_keys_[toolbar_row_count_].data();
    toolbar_rows_[toolbar_row_count_].label = label.data();
    ++toolbar_row_count_;
  }
  if (toolbar_row_count_ == 0) {
    if (reason != nullptr) *reason = "`Toolbar Popup` names no tool this build can read";
    return false;
  }
  refresh_toolbar_rows();
  // Into the stack first, then in front: `push_tool_layer` is where the order is written down (shell,
  // popup, tool, editor, ...), and it can only raise a keymap that is in the stack.
  if (!keymaps_.push(*popup)) {
    if (reason != nullptr) *reason = "the keymap stack already had a `Toolbar Popup` in it";
    return false;
  }
  toolbar_open_ = true;
  if (!push_tool_layer(tool_, reason)) {
    toolbar_open_ = false;
    keymaps_.remove("Toolbar Popup");
    return false;
  }
  return true;
}

bool Application::close_toolbar() {
  if (!toolbar_open_) return false;
  toolbar_open_ = false;
  keymaps_.remove("Toolbar Popup");
  if (user_keymap_.has_value()) keymaps_.raise(user_keymap_->name());
  return true;
}

bool Application::build_modal_keymap(std::string* reason) {
  using shell::input::Binding;
  using shell::input::Keymap;
  const Keymap* standard = shell::input::default_keymaps().find("Standard Modal Map");
  if (standard == nullptr) {
    if (reason != nullptr) *reason = "the factory keymaps have no `Standard Modal Map` to copy";
    return false;
  }
  modal_keymap_.emplace("Sculper Modal", modal_bindings_.data(),
                        static_cast<std::uint32_t>(modal_bindings_.size()));
  modal_keymap_->set_scope("EMPTY", "WINDOW");
  modal_rows_skipped_ = 0;
  for (std::uint32_t index = 0; index < standard->size(); ++index) {
    const Binding& row = standard->at(index);
    const ModalVerb verb = modal_verb_from_name(row.op);
    // A verb this build does not have is not pushed and is counted: snapping is four of the eight rows,
    // and a Ctrl press that answered "refused" mid-drag would be noise about a feature.
    if (verb == ModalVerb::kNone || row.key == shell::input::Key::MouseLeft) {
      ++modal_rows_skipped_;
      continue;
    }
    Binding copy = row;
    copy.op = verb == ModalVerb::kCancel ? operator_name(Operator::kGestureCancel)
                                         : operator_name(Operator::kGestureConfirm);
    copy.args = {};
    if (!modal_keymap_->add(copy)) {
      if (reason != nullptr) *reason = "the modal keymap's storage is too small for the reference's rows";
      return false;
    }
  }
  if (static_cast<std::uint32_t>(modal_keymap_->size()) + modal_rows_skipped_ != kStandardModalRows) {
    if (reason != nullptr) {
      *reason = "the reference's `Standard Modal Map` has " +
                std::to_string(standard->size()) + " rows, not " +
                std::to_string(kStandardModalRows);
    }
    return false;
  }
  return true;
}

bool Application::build_screen_keymap(std::string* reason) {
  using shell::input::Binding;
  using shell::input::Keymap;
  const Keymap* source = shell::input::default_keymaps().find("Screen");
  if (source == nullptr) {
    if (reason != nullptr) *reason = "the factory keymaps have no `Screen` keymap to copy";
    return false;
  }
  screen_keymap_.emplace("Sculper Screen", screen_bindings_.data(),
                         static_cast<std::uint32_t>(screen_bindings_.size()));
  screen_keymap_->set_scope("EMPTY", "WINDOW");
  screen_rows_skipped_ = 0;
  for (std::uint32_t index = 0; index < source->size(); ++index) {
    const Binding& row = source->at(index);
    // Kept only if this build has the operator *and* there is no row yet that answers the same chord:
    // the reference binds `Ctrl+Z` twice (asset catalog undo, then `ed.undo`), and a copy that pushed
    // both would answer the first one - "not built" - to a key that is built.
    bool shadowed = false;
    for (std::uint32_t kept = 0; kept < screen_keymap_->size(); ++kept) {
      const Binding& other = screen_keymap_->at(kept);
      if (other.key == row.key && other.value == row.value && other.mods == row.mods &&
          other.any_modifiers == row.any_modifiers) {
        shadowed = true;
        break;
      }
    }
    if (find_operator(row.op) == Operator::kNone || shadowed) {
      ++screen_rows_skipped_;
      continue;
    }
    if (!screen_keymap_->add(row)) {
      if (reason != nullptr) *reason = "the `Screen` keymap storage is too small for its two verbs";
      return false;
    }
  }
  if (static_cast<std::uint32_t>(screen_keymap_->size()) + screen_rows_skipped_ != kScreenRows) {
    if (reason != nullptr) {
      *reason = "the reference's `Screen` keymap has " + std::to_string(source->size()) +
                " rows, not " + std::to_string(kScreenRows);
    }
    return false;
  }
  if (static_cast<std::uint32_t>(screen_keymap_->size()) != kPushedScreenRows) {
    if (reason != nullptr) {
      *reason = "the `Screen` keymap kept " + std::to_string(screen_keymap_->size()) +
                " rows, and this build has two verbs for it";
    }
    return false;
  }
  return true;
}

bool Application::build_transform_modal(std::string* reason) {
  using shell::input::Binding;
  using shell::input::Keymap;
  const Keymap* source = shell::input::default_keymaps().find("Transform Modal Map");
  if (source == nullptr) {
    if (reason != nullptr) *reason = "the factory keymaps have no `Transform Modal Map` to copy";
    return false;
  }
  transform_modal_keymap_.emplace("Sculper Transform", transform_bindings_.data(),
                                  static_cast<std::uint32_t>(transform_bindings_.size()));
  transform_modal_keymap_->set_scope("EMPTY", "WINDOW");
  transform_rows_skipped_ = 0;
  // The argument lists of the six axis rows, as string literals: `Binding::args` is a view, and the
  // keymap outlives every call that builds it, so these have to have static storage - a local string
  // would be a keymap full of dangling views by the time the first `X` is pressed.
  static constexpr const char* kAxisX = "[[\"axis\",\"X\"]]";
  static constexpr const char* kAxisY = "[[\"axis\",\"Y\"]]";
  static constexpr const char* kAxisZ = "[[\"axis\",\"Z\"]]";
  static constexpr const char* kPlaneX = "[[\"axis\",\"X\"],[\"plane\",true]]";
  static constexpr const char* kPlaneY = "[[\"axis\",\"Y\"],[\"plane\",true]]";
  static constexpr const char* kPlaneZ = "[[\"axis\",\"Z\"],[\"plane\",true]]";
  // ... and the two argument lists of the falloff rows, with static storage for the same reason.
  static constexpr const char* kSizeUp = "[[\"step\",\"UP\"]]";
  static constexpr const char* kSizeDown = "[[\"step\",\"DOWN\"]]";
  // ... and the three modes of `sculper.transform_switch`. Static storage again: the keymap outlives
  // the call, and a local string would leave it pointing at freed memory.
  static constexpr const char* kModeTranslate = "[[\"mode\",\"translate\"]]";
  static constexpr const char* kModeRotate = "[[\"mode\",\"rotate\"]]";
  static constexpr const char* kModeResize = "[[\"mode\",\"resize\"]]";
  // ... and the plane of the automatic constraint, static for the same reason.
  static constexpr const char* kAutoPlane = "[[\"plane\",true]]";
  // ... and the one `A` row that is not an addition.
  static constexpr const char* kSnapRemove = "[[\"action\",\"remove\"]]";
  for (std::uint32_t index = 0; index < source->size(); ++index) {
    const Binding& row = source->at(index);
    const ModalVerb verb = modal_verb_from_name(row.op);
    // The axis rows are the reference's own `AXIS_X`/`PLANE_X` enums; they become one operator with an
    // argument, because six operators for six rows would be six names for one verb.
    const TransformAxis axis = transform_axis_from_value(row.op);
    // The falloff rows are enum entries too, and here the reference puts *two* rows on one chord: every
    // `PageUp` also carries an `AUTOIK_CHAIN_LEN_UP`, and the second of two bindings for the same key
    // and modifier is unreachable in a keymap. The one this build answers is the proportional size; the
    // IK row is counted, like the rest of the transform tool it belongs to.
    const FalloffStep step = falloff_step_from_value(row.op);
    const bool precision = transform_row_is_precision(row.op);
    const bool snap_invert = transform_row_is_snap_invert(row.op);
    const bool snap_toggle = transform_row_is_snap_toggle(row.op);
    const bool switch_mode = transform_row_is_switch(row.op);
    const bool constraint_off = transform_row_is_constraint_off(row.op);
    const bool autoconstrain = transform_row_is_autoconstrain(row.op);
    const bool snap_source = transform_row_is_snap_source(row.op);
    const bool snap_source_edit = transform_row_is_snap_source_edit(row.op);
    const bool rotate_normals = transform_row_is_rotate_normals(row.op);
    const bool passthrough_nav = transform_row_is_passthrough_navigate(row.op);
    if (verb == ModalVerb::kNone && axis == TransformAxis::kNone && step == FalloffStep::kNone &&
        !precision && !snap_invert && !snap_toggle && !switch_mode && !constraint_off &&
        !autoconstrain && !snap_source && !snap_source_edit && !rotate_normals && !passthrough_nav) {
      ++transform_rows_skipped_;
      continue;
    }
    // A chord a keymap already holds cannot take a second row: the first match wins, so the second would
    // be dead data in a keymap that still looks complete - and a duplicate is a bug that reads like a
    // feature. It is counted instead, which is the honest answer wherever the operator behind the first
    // row does not read the second press for it (`TRACKBALL` is counted *and* answered, `EDIT_SNAP_SOURCE_ON`
    // is only counted: one operator toggles the state the pair names).
    bool chord_taken = false;
    for (std::uint32_t taken = 0; taken < transform_modal_keymap_->size(); ++taken) {
      const Binding& other = transform_modal_keymap_->at(taken);
      // `ANY` is the whole chord, not a third value: a row that answers a key press *and* its release
      // shadows a `PRESS` row on the same key just as surely as an identical one, and a later `ANY` row
      // would make the earlier `PRESS` unreachable. `PASSTHROUGH_NAVIGATE` is such a row (it is `ANY` on
      // `Alt`, and the two `NODE_ATTACH_*` rows sit on the same key), so the comparison has to know it.
      const bool same_value = other.value == row.value || other.value == shell::input::KeyValue::Any ||
                              row.value == shell::input::KeyValue::Any;
      if (other.key == row.key && other.mods == row.mods && same_value) {
        chord_taken = true;
        break;
      }
    }
    if (chord_taken) {
      ++transform_rows_skipped_;
      continue;
    }
    Binding copy = row;
    if (axis != TransformAxis::kNone) {
      copy.op = operator_name(Operator::kTransformAxis);
      switch (axis) {
        case TransformAxis::kX:
          copy.args = kAxisX;
          break;
        case TransformAxis::kY:
          copy.args = kAxisY;
          break;
        case TransformAxis::kZ:
          copy.args = kAxisZ;
          break;
        case TransformAxis::kPlaneX:
          copy.args = kPlaneX;
          break;
        case TransformAxis::kPlaneY:
          copy.args = kPlaneY;
          break;
        case TransformAxis::kPlaneZ:
          copy.args = kPlaneZ;
          break;
        case TransformAxis::kNone:
          break;
      }
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) *reason = "the move's keymap storage is too small for the axis rows";
        return false;
      }
      continue;
    }
    if (precision) {
      // `LeftShift` and `RightShift`, both `ANY`: the copy keeps the key and the value, and the operator
      // reads the event kind. No arguments - the key that arrived *is* the argument.
      copy.op = operator_name(Operator::kPrecision);
      copy.args = {};
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) {
          *reason = "the move's keymap storage is too small for the precision rows";
        }
        return false;
      }
      continue;
    }
    if (passthrough_nav) {
      // `Alt`: no argument - the key *is* the state, and the row already says the value (`ANY`: on at the
      // press, off at the release). The copy keeps the wildcard flag, which is what makes the row answer
      // while `Shift` or `Ctrl` is held as well.
      copy.op = operator_name(Operator::kPassthroughNavigate);
      copy.args = {};
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) *reason = "the move's keymap storage is too small for the navigation row";
        return false;
      }
      continue;
    }
    if (rotate_normals) {
      // `N`: no argument - the key is a toggle, and the state it flips is the one the row names.
      copy.op = operator_name(Operator::kRotateNormals);
      copy.args = {};
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) *reason = "the move's keymap storage is too small for the normals row";
        return false;
      }
      continue;
    }
    if (snap_source || snap_source_edit) {
      // `A`, `Alt+A`, `Ctrl+A` and `B`. The `A` rows name the action (`ADD_SNAP` twice, `REMOVE_SNAP`
      // once); the two `B` rows name a state that one operator toggles, because a keymap cannot hold both
      // of them on one chord - the first wins, exactly as with `TRACKBALL`.
      copy.op = operator_name(snap_source ? Operator::kSnapSource : Operator::kSnapSourceEdit);
      copy.args = row.op == "REMOVE_SNAP" ? kSnapRemove : "";
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) {
          *reason = "the move's keymap storage is too small for the snap-source rows";
        }
        return false;
      }
      continue;
    }
    if (constraint_off || autoconstrain) {
      // `C` and the two `MouseMiddle` rows. `C` needs no argument; the middle button needs to know
      // whether it was `AUTOCONSTRAIN` or `AUTOCONSTRAINPLANE`, and that is a `plane` flag - the same
      // spelling the six axis rows use for their own plane twins.
      copy.op = operator_name(constraint_off ? Operator::kConstraintOff : Operator::kAutoConstrain);
      copy.args = autoconstrain && row.op == "AUTOCONSTRAINPLANE" ? kAutoPlane : "";
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) {
          *reason = "the move's keymap storage is too small for the constraint rows";
        }
        return false;
      }
      continue;
    }
    if (switch_mode) {
      // `TRANSLATE`, `ROTATE`, `RESIZE`: one operator, three arguments - the same shape as the axis rows.
      copy.op = operator_name(Operator::kTransformSwitch);
      copy.args = row.op == "TRANSLATE" ? kModeTranslate
                  : row.op == "ROTATE"  ? kModeRotate
                                        : kModeResize;
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) *reason = "the move's keymap storage is too small for the switching rows";
        return false;
      }
      continue;
    }
    if (snap_invert || snap_toggle) {
      // `LeftCtrl`/`RightCtrl` press and release, and `Shift+Tab`. Two operators, five rows: the four
      // Ctrl rows are one key's *state* (the operator reads the event kind, like the precision rows),
      // and `SNAP_TOGGLE` is a setting a key turns over.
      copy.op = operator_name(snap_invert ? Operator::kSnap : Operator::kSnapToggle);
      copy.args = {};
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) *reason = "the move's keymap storage is too small for the snapping rows";
        return false;
      }
      continue;
    }
    if (step != FalloffStep::kNone) {
      copy.op = operator_name(Operator::kFalloff);
      copy.args = step == FalloffStep::kUp ? kSizeUp : kSizeDown;
      if (!transform_modal_keymap_->add(copy)) {
        if (reason != nullptr) {
          *reason = "the move's keymap storage is too small for the falloff rows";
        }
        return false;
      }
      continue;
    }
    copy.op = verb == ModalVerb::kCancel ? operator_name(Operator::kGestureCancel)
                                         : operator_name(Operator::kGestureConfirm);
    copy.args = {};
    if (!transform_modal_keymap_->add(copy)) {
      if (reason != nullptr) {
        *reason = "the move's keymap storage is too small for the reference's confirming rows";
      }
      return false;
    }
  }
  if (static_cast<std::uint32_t>(transform_modal_keymap_->size()) + transform_rows_skipped_ !=
      kTransformModalRows) {
    if (reason != nullptr) {
      *reason = "the reference's `Transform Modal Map` has " + std::to_string(source->size()) +
                " rows, not " + std::to_string(kTransformModalRows);
    }
    return false;
  }
  return true;
}

bool Application::begin_move(const shell::input::Event& event, ModalOp op) {
  if (document_ == nullptr || selection_.empty()) return false;
  if (op != ModalOp::kTranslate && op != ModalOp::kRotate && op != ModalOp::kScale) return false;
  if (!transform_modal_keymap_.has_value()) return false;
  // The panel closes on the way in, keeping its numbers - the same rule the rest of the shell follows:
  // starting a new operation ends the old one's adjustment, and it ends it *where it stands* rather than
  // throwing the adjustment away. The record is dropped after that, because a new move is the next
  // candidate for `F9` and a panel over the old one would adjust a step the picture no longer shows.
  if (redo_open_) close_redo_last(true);
  last_op_ = LastOperation{};
  // A held Shift pressed before `G` belongs to the key that was pressed before the move: the modal map
  // sees the *press* of a modifier, not its state, and a move that started in the middle of one starts
  // free - the same rule the reference's transform follows when it reads its state at invoke. A `G` that
  // re-anchors a move already in flight is not a new move, so the held key survives it.
  if (modal_ != ModalOp::kTranslate && modal_ != ModalOp::kRotate && modal_ != ModalOp::kScale) {
    precision_ = false;
    snap_inverted_ = false;
  }
  // The document itself, not a copy: an edit in a private copy is an edit the session that lent the
  // scene never sees, and nothing can be saved or undone from it. What makes this safe is the snapshot
  // below - the vertices are remembered as they were, every step is computed from that memory, and the
  // snapshot is what the undo step will hold if the move is confirmed.
  auto* scene = document_;
  // One snapshot per move, not per press: a move that becomes a slide and a move that becomes a turn are
  // still one move, and the step `Ctrl+Z` takes must be the state from *before* the whole session, not
  // from the middle of it.
  if (!move_.before.has_value()) move_.before = History::snapshot(*document_);
  move_.objects.clear();
  move_.originals.clear();
  move_.offset = geometry::Vec3{};
  move_.constraint = TransformAxis::kNone;  // a new move starts free; `X` constrains *this* one
  // `G` is a key and carries no position; the move then starts where the pointer already stands.
  const bool from_pointer = event.kind == shell::input::EventKind::PointerPress;
  if (from_pointer) {
    move_.start_x = event.x;
    move_.start_y = event.y;
    pointer_at_ = shell::Point{event.x, event.y};
    pointer_seen_ = true;
  } else if (pointer_seen_) {
    move_.start_x = pointer_at_.x;
    move_.start_y = pointer_at_.y;
  } else {
    // Never seen a pointer: the centre of the picture is the one position that is not a guess about the
    // user's hand, and it is where a window with no mouse would be looking anyway.
    move_.start_x = viewport_rect_.x + viewport_rect_.w / 2;
    move_.start_y = viewport_rect_.y + viewport_rect_.h / 2;
  }
  for (std::int32_t object : selection_) {
    if (object < 0 || static_cast<std::size_t>(object) >= scene->objects().size()) continue;
    move_.objects.push_back(object);
    move_.originals.push_back(scene->objects()[static_cast<std::size_t>(object)].mesh.positions);
  }
  if (move_.objects.empty()) return false;
  // Proportional editing, copied from the tool setting: `O` toggles that setting, and a key pressed
  // while this move runs belongs to the next one - the reference's transform reads its state once, at
  // the start, and keeps it.
  move_.proportional = proportional_edit_;
  move_.falloff = proportional_size_;
  move_.pivot = geometry::Vec3{};
  move_.dragged.clear();
  move_.dragged_originals.clear();
  move_.angle = 0.0f;
  move_.last_angle = 0.0f;
  move_.angle_started = false;
  move_.start_radius = 0.0f;
  move_.last_radius = 0.0f;
  move_.factor = 1.0f;
  move_.radius_started = false;
  move_.trackball = false;
  move_.trackball_axis = geometry::Vec3{};
  move_.trackball_angle = 0.0f;
  move_.trackball_x = 0;
  move_.trackball_y = 0;
  move_.slide = false;
  move_.slide_slot = -1;
  move_.slide_vertex = -1;
  move_.slide_copies.clear();
  move_.slide_edges.clear();
  move_.slide_targets.clear();
  move_.slide_from = geometry::Vec3{};
  move_.slide_edge = -1;
  move_.slide_factor = 0.0f;
  move_.source_vertex = -1;
  move_.original_normals.clear();
  for (std::int32_t object : move_.objects) {
    move_.original_normals.push_back(
        scene->objects()[static_cast<std::size_t>(object)].mesh.normals);
  }
  move_.rotate_normals = true;
  move_.passthrough_nav = false;
  snap_sources_.clear();
  move_.baked = false;
  // The pivot is the mean of the selected vertices: a point a hand can predict, and one the operation
  // carries into `F9` so the panel's weights are the same weights. A rotation *always* needs it - it is
  // the point the selection turns about - and a move needs it only when the falloff reaches past the
  // selection, so it is computed for both and read by whichever needs it.
  geometry::Vec3 pivot_sum{};
  float pivot_count = 0.0f;
  for (const std::vector<geometry::Vec3>& originals : move_.originals) {
    for (const geometry::Vec3& position : originals) {
      pivot_sum = pivot_sum + position;
      pivot_count += 1.0f;
    }
  }
  if (pivot_count > 0.0f) move_.pivot = pivot_sum * (1.0f / pivot_count);
  if (move_.proportional) {
    // Every unselected object, not the ones inside the radius as it stands: the radius can grow while
    // the move runs, and an object nobody remembered could never be reached afterwards.
    std::vector<bool> selected(scene->objects().size(), false);
    for (std::int32_t object : move_.objects) {
      if (object >= 0 && static_cast<std::size_t>(object) < selected.size()) {
        selected[static_cast<std::size_t>(object)] = true;
      }
    }
    for (std::size_t index = 0; index < scene->objects().size(); ++index) {
      if (selected[index]) continue;
      move_.dragged.push_back(static_cast<std::int32_t>(index));
      move_.dragged_originals.push_back(scene->objects()[index].mesh.positions);
    }
  }
  if (!push_modal_layer(*transform_modal_keymap_, op)) return false;
  if (op == ModalOp::kRotate && pointer_seen_) {
    // The hand's angle is measured from where the pointer stands when `R` goes down. Without a pointer
    // there is nothing to measure against yet, and the first event that arrives becomes the reference.
    if (pivot_on_picture(nullptr, nullptr)) {
      move_.last_angle = pointer_angle(pointer_at_.x, pointer_at_.y);
      move_.angle_started = true;
    }
  }
  if (op == ModalOp::kScale && pointer_seen_) {
    // ... and `S` measures *how far* the hand is from the pivot, for the same reason.
    if (pivot_on_picture(nullptr, nullptr)) {
      move_.start_radius = pointer_radius(pointer_at_.x, pointer_at_.y);
      move_.radius_started = true;
    }
  }
  viewport_key_ = 0;  // a move has to be able to redraw even before the pointer has travelled
  return true;
}

geometry::Vec3 Application::offset_for(std::int32_t dx, std::int32_t dy) const {
  const render::Camera camera = view_camera();
  const ViewAngles angles = view_angles(camera);
  const float height = static_cast<float>(viewport_image_.valid() ? viewport_image_.height()
                                                                 : viewport_rect_.h);
  if (!(height > 0.0f)) return geometry::Vec3{};
  const float radians = camera.fov_y_degrees * 3.14159265358979323846f / 180.0f;
  // World units per pixel *at the target plane*: the frustum's height there, divided by the picture's.
  const float per_pixel = 2.0f * angles.distance * std::tan(radians * 0.5f) / height;
  const geometry::Vec3 forward = geometry::normalized(camera.target - camera.eye);
  const geometry::Vec3 right = geometry::normalized(geometry::cross(forward, camera.up));
  const geometry::Vec3 up = geometry::normalized(geometry::cross(right, forward));
  // Screen y grows downwards and the camera's up grows upwards, which is the only sign that is easy to
  // get wrong here: dragging down must move the object down. A held Shift is the third factor, and it
  // lives here rather than in the move so the panel's drag is fine as well.
  const float scale = precision_ ? kPrecisionScale : 1.0f;
  return (right * (static_cast<float>(dx) * per_pixel) -
          up * (static_cast<float>(dy) * per_pixel)) *
         scale;
}

namespace {

/// `value` limited to the components a constraint allows. A mask and not a switch: the move and the
/// adjust panel both go through here, so "which components count" is answered once.
geometry::Vec3 masked(const geometry::Vec3& value, TransformAxis constraint) {
  const geometry::Vec3 mask = transform_axis_mask(constraint);
  // A zeroed component is a *zero* and not a negative zero: `-0.016 * 0` is `-0.0f`, which prints as
  // "-0.000" and compares unequal to `0.0f` under `std::signbit` - a report nobody should have to parse.
  return geometry::Vec3{mask.x != 0.0f ? value.x * mask.x : 0.0f,
                        mask.y != 0.0f ? value.y * mask.y : 0.0f,
                        mask.z != 0.0f ? value.z * mask.z : 0.0f};
}

/// A move's numbers, ready to be written into a document: the selected objects by the whole offset,
/// and - when the falloff is on - every remembered neighbour by `offset` scaled by its weight. One
/// description for the move and for the panel, so the two cannot drift apart in what "proportional"
/// means.
struct WeightedMove {
  const std::vector<std::int32_t>* objects = nullptr;
  const std::vector<std::vector<geometry::Vec3>>* originals = nullptr;
  const std::vector<std::int32_t>* dragged = nullptr;
  const std::vector<std::vector<geometry::Vec3>>* dragged_originals = nullptr;
  geometry::Vec3 offset{};
  geometry::Vec3 pivot{};
  float falloff = 0.0f;
  bool proportional = false;
};

void apply_weighted(render::Scene* scene, const WeightedMove& weighted) {
  if (scene == nullptr || weighted.objects == nullptr || weighted.originals == nullptr) return;
  // From the originals, every time: an incremental move would accumulate rounding, and a cancelled one
  // would leave a scene a few thousandths away from where it started.
  for (std::size_t index = 0; index < weighted.objects->size(); ++index) {
    const std::vector<geometry::Vec3>& originals = (*weighted.originals)[index];
    std::vector<geometry::Vec3> moved;
    moved.reserve(originals.size());
    for (const geometry::Vec3& position : originals) moved.push_back(position + weighted.offset);
    scene->set_positions(static_cast<std::size_t>((*weighted.objects)[index]), moved);
  }
  if (!weighted.proportional || weighted.dragged == nullptr ||
      weighted.dragged_originals == nullptr) {
    return;
  }
  for (std::size_t index = 0; index < weighted.dragged->size(); ++index) {
    const std::vector<geometry::Vec3>& originals = (*weighted.dragged_originals)[index];
    std::vector<geometry::Vec3> moved;
    moved.reserve(originals.size());
    for (const geometry::Vec3& position : originals) {
      const float weight = falloff_weight(geometry::length(position - weighted.pivot),
                                          weighted.falloff);
      // A vertex out of reach keeps the number it has, bit for bit - and no `-0.0` from a zero weight.
      moved.push_back(weight > 0.0f ? position + weighted.offset * weight : position);
    }
    scene->set_positions(static_cast<std::size_t>((*weighted.dragged)[index]), moved);
  }
}

/// A rotation's numbers, in the same shape as a move's: the selected objects turn by the whole angle, and
/// the neighbours the falloff reaches turn by their share of it. One description for the picture and for
/// nothing else - a rotation is not `F9`-adjustable yet, so unlike `WeightedMove` this one has no panel
/// to agree with.
struct WeightedRotation {
  const std::vector<std::int32_t>* objects = nullptr;
  const std::vector<std::vector<geometry::Vec3>>* originals = nullptr;
  /// The normals the turn starts from, and whether it writes them. `N` during a turn says no: the
  /// vertices move and the shading stays where it points - a deliberately wrong-looking picture that a
  /// later step (a mirror, a shear) needs, and the only way to see that a turn writes more than geometry.
  const std::vector<std::vector<geometry::Vec3>>* original_normals = nullptr;
  bool normals_follow = true;
  const std::vector<std::int32_t>* dragged = nullptr;
  const std::vector<std::vector<geometry::Vec3>>* dragged_originals = nullptr;
  geometry::Vec3 pivot{};
  /// Unit length: the reference's default is the view axis, `X`/`Y`/`Z` name a world axis instead.
  geometry::Vec3 axis{1.0f, 0.0f, 0.0f};
  float angle = 0.0f;
  float falloff = 0.0f;
  bool proportional = false;
};

/// Rodrigues' formula, written out: a point turned `angle` radians about the unit `axis` through `pivot`.
/// The cross term is the direction of travel, the `dot` term keeps the component along the axis where it
/// was - without it a rotation would also *shrink* whatever is off the axis.
geometry::Vec3 rotated_around(const geometry::Vec3& pivot, const geometry::Vec3& axis, float angle,
                              const geometry::Vec3& point) {
  const geometry::Vec3 arm = point - pivot;
  const float cosine = std::cos(angle);
  const float sine = std::sin(angle);
  const geometry::Vec3 turned = arm * cosine + geometry::cross(axis, arm) * sine;
  return pivot + turned + axis * (geometry::dot(axis, arm) * (1.0f - cosine));
}

void apply_rotation(render::Scene* scene, const WeightedRotation& rotation) {
  if (scene == nullptr || rotation.objects == nullptr || rotation.originals == nullptr) return;
  // From the originals, every time, like a move: an incremental turn would accumulate rounding and a
  // cancelled one would leave the scene a fraction of a degree away from where it started.
  for (std::size_t index = 0; index < rotation.objects->size(); ++index) {
    const std::vector<geometry::Vec3>& originals = (*rotation.originals)[index];
    std::vector<geometry::Vec3> turned;
    turned.reserve(originals.size());
    for (const geometry::Vec3& position : originals) {
      turned.push_back(rotated_around(rotation.pivot, rotation.axis, rotation.angle, position));
    }
    scene->set_positions(static_cast<std::size_t>((*rotation.objects)[index]), turned);
    if (rotation.original_normals == nullptr ||
        index >= rotation.original_normals->size()) {
      continue;
    }
    // A normal is a direction, so it is turned about the axis but not about the pivot: no falloff either
    // - a weight bends the surface, and rotating a normal by a fraction of an angle is a lie about which
    // way the face points. `N` off means the old normals are written back, which is what makes toggling
    // it mid-turn put them back instead of leaving them turned.
    const std::vector<geometry::Vec3>& normals = (*rotation.original_normals)[index];
    std::vector<geometry::Vec3> written;
    written.reserve(normals.size());
    for (const geometry::Vec3& normal : normals) {
      written.push_back(rotation.normals_follow
                            ? rotated_around(geometry::Vec3{}, rotation.axis, rotation.angle, normal)
                            : normal);
    }
    scene->set_normals(static_cast<std::size_t>((*rotation.objects)[index]), written);
  }
  if (!rotation.proportional || rotation.dragged == nullptr ||
      rotation.dragged_originals == nullptr) {
    return;
  }
  for (std::size_t index = 0; index < rotation.dragged->size(); ++index) {
    const std::vector<geometry::Vec3>& originals = (*rotation.dragged_originals)[index];
    std::vector<geometry::Vec3> turned;
    turned.reserve(originals.size());
    for (const geometry::Vec3& position : originals) {
      const float weight =
          falloff_weight(geometry::length(position - rotation.pivot), rotation.falloff);
      // The weight scales the *angle*, not the distance: a neighbour at the edge of the falloff turns by
      // nothing, one at the pivot turns by the whole angle. Scaling a position instead would move the
      // neighbour towards the pivot, which is a scale and not a rotation.
      turned.push_back(weight > 0.0f
                           ? rotated_around(rotation.pivot, rotation.axis,
                                            rotation.angle * weight, position)
                           : position);
    }
    scene->set_positions(static_cast<std::size_t>((*rotation.dragged)[index]), turned);
  }
}

/// A scale's numbers: one factor, a mask that says which components may follow it, and the falloff's
/// weights for the neighbours. A scale is the operation the axis mask was written for - a component the
/// mask zeroes is not scaled at all, which is what `1` in the mask's place means.
struct WeightedScale {
  const std::vector<std::int32_t>* objects = nullptr;
  const std::vector<std::vector<geometry::Vec3>>* originals = nullptr;
  const std::vector<std::int32_t>* dragged = nullptr;
  const std::vector<std::vector<geometry::Vec3>>* dragged_originals = nullptr;
  geometry::Vec3 pivot{};
  geometry::Vec3 mask{1.0f, 1.0f, 1.0f};
  float factor = 1.0f;
  float falloff = 0.0f;
  bool proportional = false;
};

/// One vertex scaled about `pivot` by `factor`, in the components `mask` allows: the arm from the pivot
/// is multiplied per component, and a masked-out component keeps its length exactly.
geometry::Vec3 scaled_around(const geometry::Vec3& pivot, const geometry::Vec3& mask, float factor,
                             const geometry::Vec3& point) {
  const geometry::Vec3 arm = point - pivot;
  const auto scaled = [factor](float component, float allowed) {
    return allowed != 0.0f ? component * factor : component;
  };
  return geometry::Vec3{pivot.x + scaled(arm.x, mask.x), pivot.y + scaled(arm.y, mask.y),
                        pivot.z + scaled(arm.z, mask.z)};
}

void apply_scale(render::Scene* scene, const WeightedScale& scale) {
  if (scene == nullptr || scale.objects == nullptr || scale.originals == nullptr) return;
  for (std::size_t index = 0; index < scale.objects->size(); ++index) {
    const std::vector<geometry::Vec3>& originals = (*scale.originals)[index];
    std::vector<geometry::Vec3> scaled;
    scaled.reserve(originals.size());
    for (const geometry::Vec3& position : originals) {
      scaled.push_back(scaled_around(scale.pivot, scale.mask, scale.factor, position));
    }
    scene->set_positions(static_cast<std::size_t>((*scale.objects)[index]), scaled);
  }
  if (!scale.proportional || scale.dragged == nullptr || scale.dragged_originals == nullptr) return;
  for (std::size_t index = 0; index < scale.dragged->size(); ++index) {
    const std::vector<geometry::Vec3>& originals = (*scale.dragged_originals)[index];
    std::vector<geometry::Vec3> scaled;
    scaled.reserve(originals.size());
    for (const geometry::Vec3& position : originals) {
      const float weight =
          falloff_weight(geometry::length(position - scale.pivot), scale.falloff);
      // The weight scales the *factor*, not the arm: a neighbour at the edge of the falloff keeps the
      // size it had, one at the pivot takes the whole factor. Scaling the arm instead would be a second
      // pivot, and a vertex at the pivot would never move at all.
      scaled.push_back(weight > 0.0f
                           ? scaled_around(scale.pivot, scale.mask, 1.0f + (scale.factor - 1.0f) * weight,
                                           position)
                           : position);
    }
    scene->set_positions(static_cast<std::size_t>((*scale.dragged)[index]), scaled);
  }
}

/// The axis `R` turns about: the view direction while the hand is free, a world axis after `X`/`Y`/`Z`.
/// The plane rows name the same axis, because a rotation *in* a plane is a rotation about its normal -
/// the reference's flag changes what a translation may write, and a rotation has only one thing to write.
geometry::Vec3 rotation_axis_for(TransformAxis constraint, const geometry::Vec3& view) {
  switch (constraint) {
    case TransformAxis::kX:
    case TransformAxis::kPlaneX:
      return geometry::Vec3{1.0f, 0.0f, 0.0f};
    case TransformAxis::kY:
    case TransformAxis::kPlaneY:
      return geometry::Vec3{0.0f, 1.0f, 0.0f};
    case TransformAxis::kZ:
    case TransformAxis::kPlaneZ:
      return geometry::Vec3{0.0f, 0.0f, 1.0f};
    case TransformAxis::kNone:
      break;
  }
  return view;
}

}  // namespace

float Application::rotation_radians() const {
  // The panel's live angle is already the applied one - its drag re-derives it with `Shift` in place -
  // while the turn in flight keeps the unbroken hand angle and applies the factor on the way out. Either
  // way the angle a snapped hand sees is the one on the five-degree grid.
  if (modal_ == ModalOp::kRedoLast && last_op_.kind == TransformKind::kRotate) {
    return snapped_angle(move_.angle);
  }
  if (modal_ != ModalOp::kRotate) return 0.0f;
  // A ball's roll is an angle like the flat turn's, so `Shift` and snapping mean the same thing to it:
  // a tenth of the drag, on the same five-degree grid.
  const float angle = move_.trackball ? move_.trackball_angle : move_.angle;
  return snapped_angle(angle * (precision_ ? kPrecisionScale : 1.0f));
}

geometry::Vec3 Application::rotation_axis() const {
  // The ball rolls about an axis *in* the view plane - that is what makes it a ball and not a flat turn,
  // whose axis is the view direction itself. A constraint outranks it: `X` during a ball still means
  // "about X", because a constraint is the user's decision about the model and the ball is the hand's
  // way of driving.
  if (move_.trackball && move_.constraint == TransformAxis::kNone) {
    const float length = geometry::length(move_.trackball_axis);
    if (length > 1e-6f) return move_.trackball_axis * (1.0f / length);
  }
  const render::Camera camera = view_camera();
  const geometry::Vec3 view = geometry::normalized(camera.target - camera.eye);
  return rotation_axis_for(move_.constraint, view);
}

bool Application::world_under_pointer(std::int32_t x, std::int32_t y, geometry::Vec3* out) const {
  if (out == nullptr || !viewport_image_.valid() || viewport_rect_.empty()) return false;
  const render::Camera camera = view_camera();
  const geometry::Vec3 forward = geometry::normalized(camera.target - camera.eye);
  // The picture's own projection, inverted: the pixel becomes a ray, and the plane through the pivot
  // that faces the camera turns that ray into one point. A source placed "where the hand points" can
  // only ever be that point - a picture has one depth per pixel and this build does not invent a second.
  render::Ray ray;
  std::string error;
  if (!render::camera_ray(camera, viewport_image_.width(), viewport_image_.height(),
                          static_cast<float>(x), static_cast<float>(y), &ray, &error)) {
    return false;
  }
  const float denominator = geometry::dot(ray.direction, forward);
  if (std::abs(denominator) < 1e-6f) return false;  // the ray runs along the plane: no point to give
  const float distance = geometry::dot(move_.pivot - ray.origin, forward) / denominator;
  if (distance <= 0.0f) return false;  // behind the eye
  *out = ray.origin + ray.direction * distance;
  return true;
}

geometry::Vec3 Application::snap_source_point() const {
  if (move_.source_vertex >= 0) {
    std::int32_t index = 0;
    for (const std::vector<geometry::Vec3>& originals : move_.originals) {
      if (move_.source_vertex < index + static_cast<std::int32_t>(originals.size())) {
        return originals[static_cast<std::size_t>(move_.source_vertex - index)];
      }
      index += static_cast<std::int32_t>(originals.size());
    }
  }
  return move_.pivot;
}

geometry::Vec3 Application::snap_source_offset(const geometry::Vec3& travel) const {
  if (snap_sources_.empty()) return travel;
  const geometry::Vec3 point = snap_source_point();
  // Which source the hand means is a question about *where the hand is*: the point under the pointer, on
  // the same plane the sources were placed on. The travelled point is only the fallback for a session
  // without a pointer - and `offset_for` maps pixels to world at the target plane, so it would drift
  // against the sources the moment the camera has any perspective at all.
  geometry::Vec3 probe;
  if (!world_under_pointer(pointer_at_.x, pointer_at_.y, &probe)) probe = point + travel;
  float best = 0.0f;
  std::size_t nearest = 0;
  for (std::size_t index = 0; index < snap_sources_.size(); ++index) {
    const float distance = geometry::length(snap_sources_[index] - probe);
    if (index == 0 || distance < best) {
      best = distance;
      nearest = index;
    }
  }
  // The travel that takes the source point onto the source, masked like every other offset: a source
  // decides *where*, a constraint still decides *which components may move*.
  return masked(snap_sources_[nearest] - point, move_.constraint);
}

TransformAxis Application::autoconstrain_axis(const geometry::Vec3& travel) const {
  const float x = std::abs(travel.x);
  const float y = std::abs(travel.y);
  const float z = std::abs(travel.z);
  // The longest component wins, and ties go to the earlier axis - not because X is better, but because
  // "the hand is exactly between two axes" has to have one answer that a test can predict. A travel of
  // zero means nothing was meant, and masking a zero against an invented axis would put a `constraint`
  // in the report that the user never asked for.
  const float longest = std::max(x, std::max(y, z));
  if (!(longest > 0.0f)) return TransformAxis::kNone;
  const TransformAxis axis = x >= longest  ? TransformAxis::kX
                             : y >= longest ? TransformAxis::kY
                                            : TransformAxis::kZ;
  if (!autoconstrain_plane_) return axis;
  return axis == TransformAxis::kX   ? TransformAxis::kPlaneX
         : axis == TransformAxis::kY ? TransformAxis::kPlaneY
                                     : TransformAxis::kPlaneZ;
}

float Application::trackball_radius() const {
  const std::int32_t width = viewport_rect_.w;
  const std::int32_t height = viewport_rect_.h;
  const std::int32_t shorter = width < height ? width : height;
  return shorter > 0 ? 0.5f * static_cast<float>(shorter) : 0.0f;
}

geometry::Vec3 Application::snapped_offset(const geometry::Vec3& offset) const {
  if (!snapping()) return offset;
  return geometry::Vec3{snap_to(offset.x, kSnapStep), snap_to(offset.y, kSnapStep), snap_to(offset.z, kSnapStep)};
}

float Application::snapped_angle(float radians) const {
  constexpr float kPi = 3.14159265358979323846f;
  if (!snapping()) return radians;
  return snap_to(radians, kSnapAngleDegrees * kPi / 180.0f);
}

float Application::snapped_factor(float factor) const {
  if (!snapping()) return factor;
  // A factor of zero would collapse the selection to a point, and no hand can pull it back out: the grid
  // stops at one step, the same way `Shift` stops at a tenth of the change instead of dividing the factor.
  return std::max(snap_to(factor, kSnapFactorStep), kSnapFactorStep);
}

float Application::rotation_degrees() const {
  return rotation_radians() * 57.29577951308232088f;
}

bool Application::pivot_on_picture(float* px, float* py) const {
  if (!viewport_image_.valid() || viewport_rect_.empty()) return false;
  float x = 0.0f;
  float y = 0.0f;
  if (!render::project_point(view_camera(), viewport_image_.width(), viewport_image_.height(),
                             move_.pivot, &x, &y)) {
    return false;
  }
  if (px != nullptr) *px = x;
  if (py != nullptr) *py = y;
  return true;
}

float Application::pointer_angle(std::int32_t x, std::int32_t y) const {
  float pivot_x = 0.0f;
  float pivot_y = 0.0f;
  if (!pivot_on_picture(&pivot_x, &pivot_y)) return 0.0f;
  // The window pixel as a pixel of the picture: the inverse of the blit `object_at` inverts, so the
  // pivot and the hand are measured in the same space even when the picture was drawn at another size.
  const float px = (static_cast<float>(x - viewport_rect_.x) + 0.5f) *
                       static_cast<float>(viewport_image_.width()) /
                       static_cast<float>(viewport_rect_.w) -
                   0.5f;
  const float py = (static_cast<float>(y - viewport_rect_.y) + 0.5f) *
                       static_cast<float>(viewport_image_.height()) /
                       static_cast<float>(viewport_rect_.h) -
                   0.5f;
  return std::atan2(py - pivot_y, px - pivot_x);
}

float Application::scale_factor() const {
  if (modal_ == ModalOp::kRedoLast && last_op_.kind == TransformKind::kScale) {
    return snapped_factor(move_.factor);
  }
  if (modal_ != ModalOp::kScale) return 1.0f;
  const float raw = move_.factor;
  // `Shift` divides the *deviation from one*: half a turn of the hand is half the change, and the
  // selection cannot cross zero or turn inside out by holding a key.
  return snapped_factor(precision_ ? 1.0f + (raw - 1.0f) * kPrecisionScale : raw);
}

float Application::scale_factor_raw() const {
  if (modal_ != ModalOp::kScale || !move_.radius_started) return 1.0f;
  // A hand that went down on the pivot has no distance to divide by; the reference is then one pixel of
  // the picture, which is the smallest distance the window can express rather than a division by zero.
  const float reference = std::max(move_.start_radius, 1.0f);
  return move_.last_radius / reference;
}

float Application::pointer_radius(std::int32_t x, std::int32_t y) const {
  float pivot_x = 0.0f;
  float pivot_y = 0.0f;
  if (!pivot_on_picture(&pivot_x, &pivot_y)) return 0.0f;
  const float px = (static_cast<float>(x - viewport_rect_.x) + 0.5f) *
                       static_cast<float>(viewport_image_.width()) /
                       static_cast<float>(viewport_rect_.w) -
                   0.5f;
  const float py = (static_cast<float>(y - viewport_rect_.y) + 0.5f) *
                       static_cast<float>(viewport_image_.height()) /
                       static_cast<float>(viewport_rect_.h) -
                   0.5f;
  return std::sqrt((px - pivot_x) * (px - pivot_x) + (py - pivot_y) * (py - pivot_y));
}

void Application::scale_pointer(std::int32_t x, std::int32_t y) {
  if (modal_ != ModalOp::kScale) return;
  const float radius = pointer_radius(x, y);
  if (!move_.radius_started) {
    // The first event that finds the pivot on the picture is the reference length: the scale starts at
    // one, not at whatever ratio the hand happened to be at.
    move_.start_radius = radius;
    move_.radius_started = true;
    move_.last_radius = radius;
    return;
  }
  move_.last_radius = radius;
  move_.factor = scale_factor_raw();
  reapply_move();
}

void Application::reapply_move() {
  if (document_ == nullptr) return;
  // A neutral number is the originals, and it is written out verbatim instead of computed: `pivot +
  // (vertex - pivot)` is not always the same bits as `vertex`, and a switch of the transformation (which
  // starts the new mode at zero) must not move the model by a rounding step while it hands over.
  // A slide's neutral state is a factor of zero (or no edge yet), not an offset of zero: the offset stays
  // zero for the whole slide, and reading it would take the picture back to the originals under the
  // hand's own motion.
  const bool neutral = modal_ == ModalOp::kRotate
                           ? std::abs(rotation_radians()) < 1e-9f
                           : modal_ == ModalOp::kScale ? std::abs(scale_factor() - 1.0f) < 1e-9f
                           : move_.slide ? (move_.slide_edge < 0 || !(move_.slide_factor > 0.0f))
                                         : geometry::length(move_.offset) == 0.0f;
  if (neutral) {
    for (std::size_t index = 0; index < move_.objects.size(); ++index) {
      document_->set_positions(static_cast<std::size_t>(move_.objects[index]), move_.originals[index]);
    }
    for (std::size_t index = 0; index < move_.dragged.size(); ++index) {
      document_->set_positions(static_cast<std::size_t>(move_.dragged[index]),
                               move_.dragged_originals[index]);
    }
    // A neutral number leaves the *normals* alone as well - `N` off and back on must be a picture that
    // comes all the way back, and that includes the half of the mesh the rotation was writing.
    for (std::size_t index = 0; index < move_.objects.size(); ++index) {
      if (index < move_.original_normals.size()) {
        document_->set_normals(static_cast<std::size_t>(move_.objects[index]),
                               move_.original_normals[index]);
      }
    }
    viewport_key_ = 0;
    return;
  }
  if (modal_ == ModalOp::kRotate) {
    const WeightedRotation rotation{&move_.objects,
                                    &move_.originals,
                                    &move_.original_normals,
                                    move_.rotate_normals,
                                    &move_.dragged,
                                    &move_.dragged_originals,
                                    move_.pivot,
                                    rotation_axis(),
                                    rotation_radians(),
                                    move_.falloff,
                                    move_.proportional};
    apply_rotation(document_, rotation);
    viewport_key_ = 0;
    return;
  }
  if (modal_ == ModalOp::kScale) {
    const WeightedScale scale{&move_.objects,
                              &move_.originals,
                              &move_.dragged,
                              &move_.dragged_originals,
                              move_.pivot,
                              transform_axis_mask(move_.constraint),
                              scale_factor(),
                              move_.falloff,
                              move_.proportional};
    apply_scale(document_, scale);
    viewport_key_ = 0;
    return;
  }
  if (modal_ != ModalOp::kTranslate) return;
  if (move_.slide) {
    apply_slide();
    return;
  }
  const WeightedMove weighted{&move_.objects,    &move_.originals,         &move_.dragged,
                              &move_.dragged_originals, move_.offset,     move_.pivot,
                              move_.falloff,     move_.proportional};
  apply_weighted(document_, weighted);
  // A move has to be able to redraw even before the pointer has travelled, and a resized falloff is a
  // new picture with the same camera - the viewport key is what says so.
  viewport_key_ = 0;
}

void Application::move_pointer(std::int32_t x, std::int32_t y) {
  if (modal_ != ModalOp::kTranslate) return;
  // A slide is not a travel: the hand's offset is measured against the corner's edges, not written into
  // the whole selection. Everything below is about the free move - the mask, the grid, the sources - and
  // none of it describes a fraction of an edge.
  if (move_.slide) {
    slide_pointer(x, y);
    return;
  }
  // The mask first, then the grid: a constrained move snaps along its own axis only, and the components
  // the mask zeroed stay exactly zero instead of becoming a snapped zero.
  geometry::Vec3 travel = masked(offset_for(x - move_.start_x, y - move_.start_y), move_.constraint);
  // An explicit constraint outranks the automatic one: `X` is a decision, the button is a habit. Without
  // one, the automatic constraint reads the axis off the travel that is already there - so the axis a
  // hand means can change while the hand moves, which is the whole point of not naming it.
  if (autoconstrain_ && move_.constraint == TransformAxis::kNone) {
    travel = masked(travel, autoconstrain_axis(travel));
  }
  // A source is a point and the grid is a step; a point is more specific, so it wins. Both are "the
  // number the hand meant" and only one of them can be the answer.
  if (snapping() && !snap_sources_.empty()) {
    move_.offset = snap_source_offset(offset_for(x - move_.start_x, y - move_.start_y));
  } else {
    move_.offset = snapped_offset(travel);
  }
  reapply_move();
}

void Application::rotate_pointer(std::int32_t x, std::int32_t y) {
  if (modal_ != ModalOp::kRotate) return;
  if (move_.trackball) {
    // The ball: the drag from where it was grabbed becomes one rotation, absolute and not accumulated.
    // Two reasons for absolute - a hand that comes back to where it grabbed the ball is back at zero
    // (the same promise every other number of the modal makes), and a roll re-applied from the originals
    // cannot drift. The axis lies in the view plane and is square to the drag, so pushing right spins
    // about the screen's up and pushing down tips the top towards the viewer.
    const float radius = trackball_radius();
    if (!(radius > 0.0f)) return;
    const float dx = static_cast<float>(x - move_.trackball_x);
    const float dy = static_cast<float>(y - move_.trackball_y);
    const float distance = std::sqrt(dx * dx + dy * dy);
    constexpr float kPi = 3.14159265358979323846f;
    move_.trackball_angle = (distance / radius) * (kPi * 0.5f);
    if (distance > 1e-3f) {
      const render::Camera camera = view_camera();
      const geometry::Vec3 forward = geometry::normalized(camera.target - camera.eye);
      const geometry::Vec3 right = geometry::normalized(geometry::cross(forward, camera.up));
      const geometry::Vec3 up = geometry::normalized(geometry::cross(right, forward));
      // Screen y grows downwards, so `dy` is written with the sign the picture has and not the one a
      // mathematician would expect - the same trap `offset_for` documents for the move.
      move_.trackball_axis = up * dx + right * dy;
    }
    reapply_move();
    return;
  }
  const float angle = pointer_angle(x, y);
  if (!move_.angle_started) {
    // The first event that finds the pivot on the picture is the reference the rest is measured
    // against: a turn of zero, not the angle the hand happened to be at.
    move_.last_angle = angle;
    move_.angle_started = true;
    return;
  }
  constexpr float kPi = 3.14159265358979323846f;
  float step = angle - move_.last_angle;
  // The angle of a point around another is only known modulo a full turn, so a hand that crosses the
  // seam behind the pivot must not turn the model by a whole turn minus a pixel: the step is the short
  // way round, and the turn itself accumulates - which is also what lets a hand go round twice.
  while (step > kPi) step -= 2.0f * kPi;
  while (step < -kPi) step += 2.0f * kPi;
  move_.last_angle = angle;
  move_.angle += step;
  reapply_move();
}

bool Application::end_move(bool apply) {
  if (modal_ != ModalOp::kTranslate && modal_ != ModalOp::kRotate && modal_ != ModalOp::kScale) {
    return false;
  }
  const bool rotating = modal_ == ModalOp::kRotate;
  const bool scaling = modal_ == ModalOp::kScale;
  // A turn or a factor of one is not an operation, in the same way a move of zero is not one: an undo
  // that undoes nothing has to be pressed twice before anything happens.
  // The current mode's number says what *it* did, and a switch has baked earlier modes into the
  // originals - so a turned-then-scaled session that ends on a factor of one still moved geometry.
  const float turned = move_.trackball ? move_.trackball_angle : move_.angle;
  const bool changed =
      move_.baked || (rotating   ? std::abs(turned) > 1e-6f
                      : scaling  ? std::abs(scale_factor() - 1.0f) > 1e-6f
                      : move_.slide ? move_.slide_factor > 0.0f
                                    : geometry::length(move_.offset) > 0.0f);
  if (!apply) {
    // The *session* snapshot, not the originals: a switch of the transformation (`G`/`R`/`S` mid-drag)
    // re-bakes the picture as it stands into the originals, so restoring those would cancel only the
    // last mode and keep what the earlier ones did. The snapshot is the state from before the session,
    // which is what `Esc` promises - the same bytes the undo step would put back.
    bool restored = false;
    if (move_.before.has_value() && move_.before->objects.size() == document_->objects().size()) {
      // The snapshot describes this document only if the shape still matches - an object added under a
      // running move (a script can do that) would otherwise be dropped by the restore.
      bool shape_matches = true;
      for (std::size_t index = 0; index < move_.before->objects.size(); ++index) {
        if ((*move_.before).objects[index].mesh.positions.size() !=
                document_->objects()[index].mesh.positions.size() ||
            (*move_.before).objects[index].mesh.normals.size() !=
                document_->objects()[index].mesh.normals.size()) {
          shape_matches = false;
          break;
        }
      }
      if (shape_matches) {
        document_->replace_objects((*move_.before).objects);
        restored = true;
      }
    }
    if (!restored) {
      for (std::size_t index = 0; index < move_.objects.size(); ++index) {
        document_->set_positions(static_cast<std::size_t>(move_.objects[index]),
                                 move_.originals[index]);
      }
      // The neighbours the falloff dragged go back with the selection: a cancel that left a dent behind
      // in the object next door is not a cancel.
      for (std::size_t index = 0; index < move_.dragged.size(); ++index) {
        document_->set_positions(static_cast<std::size_t>(move_.dragged[index]),
                                 move_.dragged_originals[index]);
      }
    }
    // `Esc` cancels the *move*, not the duplication: the copies stay where they stand, which is exactly
    // what the reference does - and they stay as one step, because objects that appeared without one
    // would be objects nobody can take back.
    if (move_.duplicated && move_.duplicate_before.has_value()) {
      history_.record("Duplicate", std::move(*move_.duplicate_before), true);
      last_op_ = LastOperation{};
    }
  } else if (move_.duplicated && move_.duplicate_before.has_value()) {
    // A duplicate is an operation even when the hand did not move: the copies exist, and they are in the
    // document as it stands. The step is the document from before them (`whole`: there are objects it
    // never knew), and `F9` has nothing to adjust - the panel rewrites the vertices of the objects a step
    // remembers, and these objects did not exist when the step was taken.
    history_.record("Duplicate", std::move(*move_.duplicate_before), true);
    last_op_ = LastOperation{};
  } else if (move_.before.has_value() && changed && !rotating && !scaling) {
    // One step, taken once, at the end: `Ctrl+Z` after a move goes back to before it, and not to the
    // step in the middle. A move that never moved anything leaves no step - an undo that undoes nothing
    // is an undo the user has to press twice before anything happens.
    history_.record("Move", std::move(*move_.before));
    // ... and the operation stays adjustable: `F9` re-reads these originals and this offset, and an
    // adjustment rewrites the same objects - which is why it cannot produce a second undo step.
    if (move_.slide) {
      // ... unless the step was a *slide*. The panel adjusts one number that it re-applies to whole
      // objects; a slide's number is a fraction of an edge between two corners, and the panel's offset is
      // zero for it - re-applying that would write the picture from before the slide and quietly undo it.
      // So the step is kept for undo and `F9` says there is nothing here to adjust, which is true.
      last_op_ = LastOperation{};
    } else {
      last_op_.valid = true;
      last_op_.kind = TransformKind::kTranslate;
      last_op_.name = "translate";
      last_op_.objects = move_.objects;
      last_op_.originals = move_.originals;
      last_op_.original_normals = move_.original_normals;
      last_op_.rotate_normals = move_.rotate_normals;
      last_op_.offset = move_.offset;
      last_op_.constraint = move_.constraint;
      last_op_.proportional = move_.proportional;
      last_op_.pivot = move_.pivot;
      last_op_.falloff = move_.falloff;
      last_op_.dragged = move_.dragged;
      last_op_.dragged_originals = move_.dragged_originals;
    }
  } else if (move_.before.has_value() && changed) {
    // A rotation and a scale are one step each, and they are adjustable like a move: the panel knows
    // which number it is adjusting because the step says so.
    history_.record(rotating ? "Rotate" : "Scale", std::move(*move_.before));
    last_op_.valid = true;
    last_op_.kind = rotating ? TransformKind::kRotate : TransformKind::kScale;
    last_op_.name = transform_kind_name(last_op_.kind);
    last_op_.objects = move_.objects;
    last_op_.originals = move_.originals;
    last_op_.constraint = move_.constraint;
    last_op_.proportional = move_.proportional;
    last_op_.pivot = move_.pivot;
    last_op_.falloff = move_.falloff;
    last_op_.dragged = move_.dragged;
    last_op_.dragged_originals = move_.dragged_originals;
    // The numbers as they were *applied*: `Shift` is part of the step that was confirmed, and the panel
    // re-applying a tenth of it would be a second, quieter decision.
    last_op_.angle = rotation_radians();
    last_op_.factor = scale_factor();
    // ... and the axis the turn was measured about - `rotation_axis()`, so a ball keeps the axis it
    // rolled about and a flat turn keeps the view. The view *at this instant* is part of the step: a
    // camera that orbits afterwards must not turn the model again the moment the panel opens.
    last_op_.view_axis = rotation_axis();
  } else {
    // A move that ended where it started is not an operation `F9` could adjust: there are no numbers in
    // it, and a panel showing three zeros over a picture that did not change is a panel about nothing.
    last_op_ = LastOperation{};
  }
  move_.before.reset();
  move_.duplicated = false;
  move_.duplicate_before.reset();
  pop_modal_layer();
  // The offset belongs to the move, not to the last picture it made: with the move over, a script that
  // asks where it stands gets zero, and a confirmed move is read off the scene.
  move_.offset = geometry::Vec3{};
  move_.objects.clear();
  move_.originals.clear();
  move_.constraint = TransformAxis::kNone;
  move_.proportional = false;
  move_.pivot = geometry::Vec3{};
  move_.falloff = 0.0f;
  move_.dragged.clear();
  move_.dragged_originals.clear();
  move_.angle = 0.0f;
  move_.last_angle = 0.0f;
  move_.angle_started = false;
  move_.start_radius = 0.0f;
  move_.last_radius = 0.0f;
  move_.factor = 1.0f;
  move_.radius_started = false;
  move_.trackball = false;
  move_.trackball_axis = geometry::Vec3{};
  move_.trackball_angle = 0.0f;
  move_.slide = false;
  move_.slide_slot = -1;
  move_.slide_vertex = -1;
  move_.slide_copies.clear();
  move_.slide_edges.clear();
  move_.slide_targets.clear();
  move_.slide_from = geometry::Vec3{};
  move_.slide_edge = -1;
  move_.slide_factor = 0.0f;
  move_.original_normals.clear();
  move_.rotate_normals = true;
  move_.passthrough_nav = false;
  // The key state does not outlive the transform it belonged to: `Enter` while Shift is still down is a
  // move that ended, not a session that is now permanently fine. `Ctrl` is the same - the snapping
  // *setting* stays, the inverted key does not.
  precision_ = false;
  snap_inverted_ = false;
  autoconstrain_ = false;
  autoconstrain_plane_ = false;
  // The sources belong to the operation: with the transform over there is no hand pointing at one, and
  // a source that outlived its transform would be a point nobody could name.
  snap_sources_.clear();
  move_.source_vertex = -1;
  viewport_key_ = 0;
  return true;
}

const char* const* Application::redo_rows() const {
  return redo_open_ ? redo_rows_text_.data() : nullptr;
}

void Application::refresh_redo_rows() {
  // Three numbers and a title, and the numbers are the *live* offset: the panel is what makes an
  // adjustment legible, so a row that lags the picture by a frame is a row that lies about the model.
  const auto put = [this](std::uint32_t row, const char* text) {
    const std::size_t length = std::min(std::strlen(text), redo_rows_[row].size() - 1);
    std::memcpy(redo_rows_[row].data(), text, length);
    redo_rows_[row][length] = '\0';
  };
  put(0, "Adjust Last Operation");
  // The rows say what the step *is*: three axes for a move, one angle for a turn, one factor for a scale.
  // Three axes over an angle would be three boxes that each adjust nothing.
  if (last_op_.kind == TransformKind::kRotate) {
    char line[40] = {};
    std::snprintf(line, sizeof(line), "Angle  %.3f", static_cast<double>(last_op_.angle * 57.2957795f));
    put(1, line);
    put(2, "");
    put(3, "");
  } else if (last_op_.kind == TransformKind::kScale) {
    char line[40] = {};
    std::snprintf(line, sizeof(line), "Factor %.3f", static_cast<double>(last_op_.factor));
    put(1, line);
    put(2, "");
    put(3, "");
  } else {
    const char axes[3] = {'X', 'Y', 'Z'};
    const float values[3] = {last_op_.offset.x, last_op_.offset.y, last_op_.offset.z};
    for (std::uint32_t index = 0; index < 3; ++index) {
      char line[40] = {};
      std::snprintf(line, sizeof(line), "%c  %.3f", axes[index], static_cast<double>(values[index]));
      put(index + 1, line);
    }
  }
  // The pointers are refreshed with the text, because the storage does not move but the strings in it do:
  // a cached pointer array would go on pointing at rows that were rewritten between two frames.
  for (std::uint32_t index = 0; index < kRedoRows; ++index) {
    redo_rows_text_[index] = redo_rows_[index].data();
  }
}

void Application::apply_last_operation() {
  if (document_ == nullptr || !last_op_.valid) return;
  // The same writers the transforms use, with the operation's own falloff - which is why an adjustment
  // in the panel reproduces the step's shape and not just its number: from the originals, every time, so
  // `Esc` lands on the number it started from, exactly.
  switch (last_op_.kind) {
    case TransformKind::kRotate: {
      const WeightedRotation rotation{&last_op_.objects,
                                      &last_op_.originals,
                                      &last_op_.original_normals,
                                      last_op_.rotate_normals,
                                      &last_op_.dragged,
                                      &last_op_.dragged_originals,
                                      last_op_.pivot,
                                      rotation_axis_for(last_op_.constraint, last_op_.view_axis),
                                      last_op_.angle,
                                      last_op_.falloff,
                                      last_op_.proportional};
      apply_rotation(document_, rotation);
      return;
    }
    case TransformKind::kScale: {
      const WeightedScale scale{&last_op_.objects,
                                &last_op_.originals,
                                &last_op_.dragged,
                                &last_op_.dragged_originals,
                                last_op_.pivot,
                                transform_axis_mask(last_op_.constraint),
                                last_op_.factor,
                                last_op_.falloff,
                                last_op_.proportional};
      apply_scale(document_, scale);
      return;
    }
    case TransformKind::kTranslate:
      break;
  }
  const WeightedMove weighted{&last_op_.objects,
                              &last_op_.originals,
                              &last_op_.dragged,
                              &last_op_.dragged_originals,
                              last_op_.offset,
                              last_op_.pivot,
                              last_op_.falloff,
                              last_op_.proportional};
  apply_weighted(document_, weighted);
}

void Application::adjust_last_operation() {
  if (!last_op_.valid || !redo_open_ || !pointer_seen_) return;
  // One drag, three answers: the move takes the pointer's travel, the turn takes the hand's angle around
  // the pivot, the scale takes the ratio of two distances. `Shift` divides the *change*, in all three -
  // `offset_for` already does it for the move, and the other two do it here.
  constexpr float kPi = 3.14159265358979323846f;
  switch (last_op_.kind) {
    case TransformKind::kRotate: {
      float delta = pointer_angle(pointer_at_.x, pointer_at_.y) - redo_start_angle_;
      while (delta > kPi) delta -= 2.0f * kPi;
      while (delta < -kPi) delta += 2.0f * kPi;
      // The grid applies to the number the panel *shows*, not to the travel: a snapped panel lands on
      // five-degree steps of the angle, so the step it rewrites is a turn a hand could have made.
      move_.angle = snapped_angle(redo_base_angle_ + delta * (precision_ ? kPrecisionScale : 1.0f));
      last_op_.angle = move_.angle;
      break;
    }
    case TransformKind::kScale: {
      const float radius = pointer_radius(pointer_at_.x, pointer_at_.y);
      const float ratio = radius / std::max(redo_start_radius_, 1.0f);
      const float changed = precision_ ? 1.0f + (ratio - 1.0f) * kPrecisionScale : ratio;
      move_.factor = snapped_factor(redo_base_factor_ * changed);
      last_op_.factor = move_.factor;
      break;
    }
    case TransformKind::kTranslate:
      move_.offset = snapped_offset(masked(
          redo_base_ + offset_for(pointer_at_.x - redo_start_x_, pointer_at_.y - redo_start_y_),
          last_op_.constraint));
      last_op_.offset = move_.offset;
      break;
  }
  apply_last_operation();
  refresh_redo_rows();
}

void Application::reapply_derived() {
  // Whatever number the picture is currently made of, from the pointer as it stands: the same rule the
  // precision key follows, extended to snapping, so a key that changes the size of the step changes the
  // step that has already been taken.
  if (modal_ == ModalOp::kTranslate) {
    if (pointer_seen_) move_pointer(pointer_at_.x, pointer_at_.y);
    return;
  }
  if (modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale) {
    reapply_move();
    return;
  }
  if (modal_ == ModalOp::kRedoLast) adjust_last_operation();
}

void Application::bake_picture() {
  // The picture as it stands becomes the new starting point: a switch keeps what the hand has already
  // done and puts the next mode on top of it. The second `G` - the slide - bakes for the same reason, and
  // so does a slide handing the move back to the free kind: it is why neither jump the model.
  const bool had_translation = modal_ == ModalOp::kTranslate && geometry::length(move_.offset) > 0.0f;
  const bool had_rotation =
      modal_ == ModalOp::kRotate &&
      std::abs(move_.trackball ? move_.trackball_angle : move_.angle) > 1e-6f;
  const bool had_scale = modal_ == ModalOp::kScale && std::abs(move_.factor - 1.0f) > 1e-6f;
  // A slide leaves no number in `offset` (its number is a fraction of an edge), but the picture it made is
  // real - so it is part of what a bake hands over, and a session that slid and then turned has moved
  // geometry even if the turn ends at zero.
  const bool had_slide = move_.slide && move_.slide_factor > 0.0f;
  if (had_translation || had_rotation || had_scale || had_slide) move_.baked = true;
  for (std::size_t index = 0; index < move_.objects.size(); ++index) {
    const std::int32_t object = move_.objects[index];
    if (object < 0 || static_cast<std::size_t>(object) >= document_->objects().size()) continue;
    move_.originals[index] = document_->objects()[static_cast<std::size_t>(object)].mesh.positions;
    if (index < move_.original_normals.size()) {
      move_.original_normals[index] = document_->objects()[static_cast<std::size_t>(object)].mesh.normals;
    }
  }
  for (std::size_t index = 0; index < move_.dragged.size(); ++index) {
    const std::int32_t object = move_.dragged[index];
    if (object < 0 || static_cast<std::size_t>(object) >= document_->objects().size()) continue;
    move_.dragged_originals[index] = document_->objects()[static_cast<std::size_t>(object)].mesh.positions;
  }
  // The numbers of the old mode are not the numbers of the new one: a travel is not an angle, and an
  // angle is not a factor. Each mode starts where its own key would start it.
  move_.offset = geometry::Vec3{};
  move_.angle = 0.0f;
  move_.last_angle = 0.0f;
  move_.angle_started = false;
  move_.factor = 1.0f;
  move_.start_radius = 0.0f;
  move_.last_radius = 0.0f;
  move_.radius_started = false;
  move_.trackball_angle = 0.0f;
  // A slide is a way of *being* in the move, not a number of it: the picture it left is baked above, and
  // the mode the session is in is the free one again. Whichever mode comes next starts its own numbers.
  move_.slide = false;
  move_.slide_slot = -1;
  move_.slide_vertex = -1;
  move_.slide_copies.clear();
  move_.slide_edges.clear();
  move_.slide_targets.clear();
  move_.slide_from = geometry::Vec3{};
  move_.slide_edge = -1;
  move_.slide_factor = 0.0f;
  // The pivot moves with the picture: the turn and the falloff both measure from the selection's own
  // centre, and after a translation the centre is not where the session found it. Recomputed from the
  // baked originals, which are the picture as it stands.
  geometry::Vec3 pivot_sum{};
  float pivot_count = 0.0f;
  for (const std::vector<geometry::Vec3>& originals : move_.originals) {
    for (const geometry::Vec3& position : originals) {
      pivot_sum = pivot_sum + position;
      pivot_count += 1.0f;
    }
  }
  if (pivot_count > 0.0f) move_.pivot = pivot_sum * (1.0f / pivot_count);
  // ... and the hand is measured from where it stands now, exactly as `G` reads the pointer at its press.
  if (pointer_seen_) {
    move_.start_x = pointer_at_.x;
    move_.start_y = pointer_at_.y;
  }
}

bool Application::switch_transform(ModalOp op) {
  if (op != ModalOp::kTranslate && op != ModalOp::kRotate && op != ModalOp::kScale) return false;
  if (modal_ != ModalOp::kTranslate && modal_ != ModalOp::kRotate && modal_ != ModalOp::kScale) {
    return false;
  }
  if (document_ == nullptr || !transform_modal_keymap_.has_value()) return false;
  // A second `R` during a turn is not another switch to the mode that is already running: the reference
  // has *two* `R` rows in this map, `ROTATE` and `TRACKBALL`, and a keymap cannot hold both - the first
  // match wins here exactly as it does for the `PageUp` rows. So the row it cannot push is answered one
  // level up, by the operator the first row calls: `R` while `R` runs starts the ball.
  if (op == ModalOp::kRotate && modal_ == ModalOp::kRotate) return toggle_trackball();
  // ... and the same on `G`: the reference's other `G` row is `VERT_EDGE_SLIDE`, and the keymap can only
  // hold `TRANSLATE` - so the second `G` is read here, by the operator the first row calls. A third press
  // hands the move back to the free kind; both directions bake first, so neither jumps the model.
  if (op == ModalOp::kTranslate && modal_ == ModalOp::kTranslate) return toggle_slide();
  bake_picture();
  // A turn nobody switched into is a flat turn: the ball belongs to the rotation that started it.
  move_.trackball = false;
  move_.trackball_axis = geometry::Vec3{};
  if (!push_modal_layer(*transform_modal_keymap_, op)) return false;
  if (op == ModalOp::kRotate && pointer_seen_ && pivot_on_picture(nullptr, nullptr)) {
    move_.last_angle = pointer_angle(pointer_at_.x, pointer_at_.y);
    move_.angle_started = true;
  }
  if (op == ModalOp::kScale && pointer_seen_ && pivot_on_picture(nullptr, nullptr)) {
    move_.start_radius = pointer_radius(pointer_at_.x, pointer_at_.y);
    move_.radius_started = true;
  }
  reapply_move();
  viewport_key_ = 0;
  return true;
}

bool Application::toggle_trackball() {
  if (modal_ != ModalOp::kRotate) return false;
  if (document_ == nullptr || !transform_modal_keymap_.has_value()) return false;
  // Both ways bake first: a ball taken over from a flat turn keeps the angle the flat turn had reached,
  // and a flat turn taken back from a ball keeps the roll. Otherwise one of the two would jump the model
  // back to a picture the hand had already left - the one thing a switch must never do.
  bake_picture();
  move_.trackball = !move_.trackball;
  move_.trackball_axis = geometry::Vec3{};
  move_.trackball_angle = 0.0f;
  if (move_.trackball) {
    // The ball is grabbed where the hand stands: a roll of zero, and every pixel from here is a roll.
    move_.trackball_x = pointer_seen_ ? pointer_at_.x : move_.start_x;
    move_.trackball_y = pointer_seen_ ? pointer_at_.y : move_.start_y;
  } else if (pointer_seen_ && pivot_on_picture(nullptr, nullptr)) {
    // The flat turn measures from the hand again, so the next event is a step of zero and not the whole
    // angle the hand happens to be at.
    move_.last_angle = pointer_angle(pointer_at_.x, pointer_at_.y);
    move_.angle_started = true;
  }
  reapply_move();
  viewport_key_ = 0;
  return true;
}

bool Application::slide_corner(std::int32_t* slot, std::uint32_t* vertex) const {
  if (document_ == nullptr || slot == nullptr || vertex == nullptr) return false;
  if (move_.objects.empty()) return false;
  // The hand names the corner in *pixels of the picture*, not in world space: two corners at different
  // depths can stand on the same pixel, and the one that is drawn there is the one the user means. The
  // window-to-picture arithmetic is the inverse of the blit, the same one a click uses.
  float pointer_x = 0.0f;
  float pointer_y = 0.0f;
  bool on_picture = false;
  if (pointer_seen_ && viewport_image_.valid() && !viewport_rect_.empty()) {
    pointer_x = (static_cast<float>(pointer_at_.x - viewport_rect_.x) + 0.5f) *
                    static_cast<float>(viewport_image_.width()) /
                    static_cast<float>(viewport_rect_.w) -
                0.5f;
    pointer_y = (static_cast<float>(pointer_at_.y - viewport_rect_.y) + 0.5f) *
                    static_cast<float>(viewport_image_.height()) /
                    static_cast<float>(viewport_rect_.h) -
                0.5f;
    on_picture = true;
  }
  const render::Camera camera = view_camera();
  float best = 0.0f;
  std::int32_t best_slot = -1;
  std::uint32_t best_vertex = 0;
  for (std::size_t index = 0; index < move_.objects.size(); ++index) {
    const std::size_t object = static_cast<std::size_t>(move_.objects[index]);
    if (object >= document_->objects().size()) continue;
    const geometry::MeshTopology topology = geometry::analyze_topology(document_->objects()[object].mesh);
    for (std::uint32_t id = 0; id < topology.vertices; ++id) {
      float distance = 0.0f;
      if (on_picture) {
        float px = 0.0f;
        float py = 0.0f;
        if (!render::project_point(camera, viewport_image_.width(), viewport_image_.height(),
                                   topology.points[id], &px, &py)) {
          continue;  // behind the eye: no pixel to point at
        }
        const float dx = px - pointer_x;
        const float dy = py - pointer_y;
        distance = std::sqrt(dx * dx + dy * dy);
      } else {
        // No pointer, no picture: the corner nearest the selection's own centre is the one position that
        // is not a guess about the user's hand - the same rule `begin_move` follows for its anchor.
        distance = geometry::length(topology.points[id] - move_.pivot);
      }
      if (best_slot < 0 || distance < best) {
        best = distance;
        best_slot = static_cast<std::int32_t>(index);
        best_vertex = id;
      }
    }
  }
  if (best_slot < 0) return false;
  *slot = best_slot;
  *vertex = best_vertex;
  return true;
}

bool Application::toggle_slide() {
  if (modal_ != ModalOp::kTranslate || document_ == nullptr) return false;
  if (!transform_modal_keymap_.has_value()) return false;
  if (move_.slide) {
    // The third `G`: the corner stays where the hand left it and the move is free again. Baking is what
    // keeps the model from jumping - the baked picture is the anchor of the next event.
    bake_picture();
    viewport_key_ = 0;
    return true;
  }
  std::int32_t slot = -1;
  std::uint32_t vertex = 0;
  if (!slide_corner(&slot, &vertex)) return false;
  const std::size_t object = static_cast<std::size_t>(move_.objects[static_cast<std::size_t>(slot)]);
  if (object >= document_->objects().size()) return false;
  // The corner and its edges come from the *shape* (the topology of the last step), not from the stored
  // vertices: the cube keeps three copies of every corner - one per face - and sliding a single copy would
  // open the seam the duplication exists for. `slide_copies` is that answer.
  const geometry::MeshTopology topology = geometry::analyze_topology(document_->objects()[object].mesh);
  if (vertex >= topology.points.size()) return false;
  std::vector<std::int32_t> copies;
  for (std::size_t index = 0; index < topology.merged.size(); ++index) {
    if (topology.merged[index] == vertex) copies.push_back(static_cast<std::int32_t>(index));
  }
  if (copies.empty()) return false;
  std::vector<geometry::MeshEdge> edges;
  std::vector<geometry::Vec3> targets;
  for (const geometry::MeshEdge& edge : topology.edges) {
    if (edge.a == vertex) {
      edges.push_back(geometry::MeshEdge{edge.a, edge.b});
      targets.push_back(topology.points[edge.b]);
    } else if (edge.b == vertex) {
      edges.push_back(geometry::MeshEdge{edge.b, edge.a});
      targets.push_back(topology.points[edge.a]);
    }
  }
  // A corner with no edge is a point, and a point cannot slide: the honest answer is a refusal with the
  // operator's name instead of a flag nobody could see move.
  if (edges.empty()) return false;
  bake_picture();
  move_.slide = true;
  move_.slide_slot = slot;
  move_.slide_vertex = static_cast<std::int32_t>(vertex);
  move_.slide_copies = std::move(copies);
  move_.slide_edges = std::move(edges);
  move_.slide_targets = std::move(targets);
  move_.slide_from = topology.points[vertex];
  move_.slide_edge = -1;
  move_.slide_factor = 0.0f;
  viewport_key_ = 0;  // the flag is part of the report, and the picture is the same one
  return true;
}

void Application::slide_pointer(std::int32_t x, std::int32_t y) {
  if (modal_ != ModalOp::kTranslate || !move_.slide) return;
  if (move_.slide_edges.empty()) return;
  // The hand's travel in world units, masked by an *explicit* constraint only: `X`/`Y`/`Z` still says
  // which components the hand may use, while the automatic constraint has nothing to add - the edge is
  // the axis of a slide. The grid is not consulted either: a step of one world unit has no meaning as a
  // fraction of an edge, and snapping the fraction would pin it at zero.
  const geometry::Vec3 travel =
      masked(offset_for(x - move_.start_x, y - move_.start_y), move_.constraint);
  // A hand that has not moved names no direction, and an edge chosen without one would be a guess: the
  // slide says "no edge yet" until the first travel, and a hand that comes *back* to where it grabbed the
  // corner is the corner at home - zero, on the edge it was already on.
  if (geometry::length(travel) == 0.0f) {
    if (move_.slide_edge < 0) return;
    move_.slide_factor = 0.0f;
    reapply_move();
    return;
  }
  // The edge the hand points along best wins, not the nearest one: a corner has several edges, and which
  // of them the hand means is the direction it travels. An edge it points *along* beats one it points
  // against even at the same angle - a cube's corner has edges pointing both ways, and taking the largest
  // projection regardless of its sign would let the opposite one win a tie and leave the corner standing
  // still while the hand moved. Only when the hand points against every edge is there nothing to walk
  // towards, and the factor is the zero the clamp makes of it.
  std::int32_t forward = -1;
  float forward_amount = 0.0f;
  std::int32_t any = -1;
  float any_amount = 0.0f;
  for (std::size_t index = 0; index < move_.slide_edges.size(); ++index) {
    const geometry::Vec3 along = move_.slide_targets[index] - move_.slide_from;
    const float length = geometry::length(along);
    if (!(length > 1e-6f)) continue;  // a neighbour on the same point is no edge to slide along
    const float amount = geometry::dot(travel, along * (1.0f / length));
    const std::int32_t edge = static_cast<std::int32_t>(index);
    if (any < 0 || std::abs(amount) > std::abs(any_amount)) {
      any = edge;
      any_amount = amount;
    }
    if (amount > 0.0f && (forward < 0 || amount > forward_amount)) {
      forward = edge;
      forward_amount = amount;
    }
  }
  const std::int32_t best = forward >= 0 ? forward : any;
  if (best < 0) return;
  const float amount = forward >= 0 ? forward_amount : any_amount;
  const float length =
      geometry::length(move_.slide_targets[static_cast<std::size_t>(best)] - move_.slide_from);
  // The factor is absolute and clamped: the corner walks from itself (0) to its neighbour (1) and stops
  // there - past the neighbour it would be a `G`, and a fraction of an edge is the whole of a slide.
  float factor = amount / length;
  if (factor < 0.0f) factor = 0.0f;
  if (factor > 1.0f) factor = 1.0f;
  move_.slide_edge = best;
  move_.slide_factor = factor;
  reapply_move();
}

void Application::apply_slide() {
  if (document_ == nullptr || !move_.slide) return;
  if (move_.slide_slot < 0 || move_.slide_edge < 0) return;
  const std::size_t slot = static_cast<std::size_t>(move_.slide_slot);
  const std::size_t edge = static_cast<std::size_t>(move_.slide_edge);
  if (slot >= move_.objects.size() || slot >= move_.originals.size()) return;
  if (edge >= move_.slide_targets.size()) return;
  const std::vector<geometry::Vec3>& originals = move_.originals[slot];
  // One corner, one travel: every stored copy moves by the same delta, which is what keeps the shading
  // seams closed while the shape changes.
  const geometry::Vec3 delta = (move_.slide_targets[edge] - move_.slide_from) * move_.slide_factor;
  std::vector<geometry::Vec3> moved = originals;
  for (std::int32_t copy : move_.slide_copies) {
    if (copy < 0 || static_cast<std::size_t>(copy) >= moved.size()) continue;
    moved[static_cast<std::size_t>(copy)] = originals[static_cast<std::size_t>(copy)] + delta;
  }
  document_->set_positions(static_cast<std::size_t>(move_.objects[slot]), moved);
  viewport_key_ = 0;
}

bool Application::hide(bool unselected) {
  if (document_ == nullptr) return false;
  std::optional<History::MeshState> before;
  std::uint32_t hidden = 0;
  for (std::size_t index = 0; index < document_->objects().size(); ++index) {
    if (document_->objects()[index].hidden) continue;  // already gone; `H` has nothing to add
    const bool selected = is_selected(static_cast<std::int32_t>(index));
    // `unselected` is the reference's own property: the plain row hides what is selected, the `Shift`
    // row hides what is not. One verb, two questions, and the keymap row says which one it asks.
    if (selected == unselected) continue;
    if (!before.has_value()) before = History::snapshot(*document_);
    document_->set_hidden(index, true);
    ++hidden;
  }
  if (hidden == 0) return false;
  // What is hidden is not selected: a selection the picture does not show is a set of objects a `G`
  // would move with nothing to look at, and the band could never take them back.
  selection_.erase(std::remove_if(selection_.begin(), selection_.end(),
                                  [this](std::int32_t object) {
                                    return document_->objects()[static_cast<std::size_t>(object)].hidden;
                                  }),
                   selection_.end());
  history_.record("Hide", std::move(*before));
  last_op_ = LastOperation{};  // `F9` belongs to the top of the stack, and this step is not a transform
  viewport_key_ = 0;
  return true;
}

bool Application::show_hidden() {
  if (document_ == nullptr) return false;
  std::optional<History::MeshState> before;
  std::uint32_t shown = 0;
  for (std::size_t index = 0; index < document_->objects().size(); ++index) {
    if (!document_->objects()[index].hidden) continue;
    if (!before.has_value()) before = History::snapshot(*document_);
    document_->set_hidden(index, false);
    ++shown;
  }
  if (shown == 0) return false;
  history_.record("Show Hidden", std::move(*before));
  last_op_ = LastOperation{};
  viewport_key_ = 0;
  return true;
}

bool Application::duplicate_selection(const shell::input::Event& event) {
  if (document_ == nullptr || selection_.empty()) return false;
  if (modal_ != ModalOp::kNone) return false;
  // The snapshot is the document *before* the copies, and it is the step: `Ctrl+Z` after `Shift+D` has to
  // remove what the key created, and a step over the move alone would leave the copies behind with no way
  // back. The move's own snapshot (`move_.before`, taken by `begin_move`) is the state *with* the copies,
  // which is what `Esc` needs - the reference cancels the move, not the duplication.
  History::MeshState before = History::snapshot(*document_);
  std::vector<std::int32_t> created;
  std::string reason;
  if (!document_->duplicate_objects(selection_, &created, &reason)) return false;
  // The copies become the selection, in the order they were asked for: the hand that just pressed
  // `Shift+D` is holding the copies, not the originals - `G` then moves what this key made.
  selection_ = created;
  // The move starts where the pointer already stands, exactly like `G`: a key carries no position, and
  // the modal anchors on the hand. `begin_move` also takes the snapshot that `Esc` restores.
  if (!begin_move(event, ModalOp::kTranslate)) {
    // No modal to run - a build without the transform map, or a selection the move could not read. The
    // copies are in the document either way, so the step is taken now rather than dropped on the floor.
    history_.record("Duplicate", std::move(before), true);
    last_op_ = LastOperation{};
    viewport_key_ = 0;
    return true;
  }
  move_.duplicated = true;
  move_.duplicate_before = std::move(before);
  return true;
}

bool Application::delete_selection() {
  if (document_ == nullptr || selection_.empty()) return false;
  // The snapshot is taken before the first object leaves: a `Delete` step is the whole document, names
  // and colours included, because the undo has to make the objects exist again and the live document no
  // longer says what they looked like.
  History::MeshState before = History::snapshot(*document_);
  const std::size_t objects_before = document_->objects().size();
  // From the highest index down: removing an object moves every index above it, so a list walked
  // upwards would delete the neighbour of the one it meant after the first step.
  std::vector<std::int32_t> doomed = selection_;
  std::sort(doomed.begin(), doomed.end(), std::greater<std::int32_t>());
  for (const std::int32_t object : doomed) {
    document_->remove_object(static_cast<std::size_t>(object));
  }
  // The selection is renumbered, not emptied: what stayed is still what the user picked, and an `X`
  // followed by a `G` should move the survivors rather than the whole scene. `renumbered` is the old
  // index to the new one (-1 for an object that is gone), built by walking the old list once - and the
  // selection keeps its click order, because that order is what the report calls the active object.
  std::vector<bool> gone(objects_before, false);
  for (const std::int32_t object : doomed) gone[static_cast<std::size_t>(object)] = true;
  std::vector<std::int32_t> renumbered(objects_before, -1);
  std::int32_t next = 0;
  for (std::size_t index = 0; index < objects_before; ++index) {
    if (!gone[index]) renumbered[index] = next++;
  }
  std::vector<std::int32_t> kept;
  for (const std::int32_t object : selection_) {
    const std::int32_t moved = renumbered[static_cast<std::size_t>(object)];
    if (moved >= 0) kept.push_back(moved);
  }
  selection_ = std::move(kept);
  history_.record("Delete", std::move(before), true);
  last_op_ = LastOperation{};  // `F9` adjusts a transform, and a deletion has no numbers to adjust
  viewport_key_ = 0;
  return true;
}

bool Application::join_selection() {
  // Two objects are the smallest join there is. One object joined with nothing is that object, and a
  // history step for it would be a step that changed nothing - so it is a refusal with a name, not a
  // silent success.
  if (document_ == nullptr || selection_.size() < 2) return false;
  // A transform owns the vertices of the objects it moves (it writes them from its own copy); joining one
  // of those into another would leave the move writing into an object that is gone.
  if (modal_ != ModalOp::kNone) return false;
  // The active object - the last one clicked - is the one that survives, and it is the reference's own
  // rule. It is also why the selection has kept its click order since the beginning: without it there is
  // no answer to "which of these two cubes keeps the name".
  const std::int32_t active = selection_.back();
  std::vector<std::int32_t> others(selection_.begin(), selection_.end() - 1);
  History::MeshState before = History::snapshot(*document_);
  std::string reason;
  if (!document_->join_objects(active, others, &reason)) return false;
  // The survivor moves down by one for every object below it that left; the rest of the list closes up.
  std::int32_t survivor = active;
  for (const std::int32_t object : others) {
    if (object < active) --survivor;
  }
  // What is left is the survivor alone, and it is the active object: the next `G` moves the merged mesh
  // and not the objects that are no longer there.
  selection_.assign(1, survivor);
  // A step over a *shape* of the document, like `X`: the live document no longer says how many objects it
  // had, and an undo that only rewrote the survivor's vertices would leave the others deleted.
  history_.record("Join", std::move(before), true);
  last_op_ = LastOperation{};  // `F9` adjusts a transform's numbers, and a join has none to adjust
  viewport_key_ = 0;
  return true;
}

bool Application::clear_location() {
  if (document_ == nullptr || selection_.empty()) return false;
  // A transform owns the vertices of the objects it moves; a second writer in the middle of a drag would
  // compute the centre of a shape that is halfway to somewhere else.
  if (modal_ != ModalOp::kNone) return false;
  std::optional<History::MeshState> before;
  std::uint32_t moved = 0;
  for (const std::int32_t object : selection_) {
    if (object < 0 || static_cast<std::size_t>(object) >= document_->objects().size()) continue;
    const geometry::ObjMesh& mesh = document_->objects()[static_cast<std::size_t>(object)].mesh;
    // What "the location" of an object is in a build without transforms: the centre of its box - the point
    // `Home` frames it by and the point the report calls its place. An object already there has nothing to
    // clear; writing the same bytes again would move the document's revision for a picture that is still
    // right.
    const geometry::Box box = mesh.bounds();
    const geometry::Vec3 centre{(box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f,
                                (box.min.z + box.max.z) * 0.5f};
    if (centre.x == 0.0f && centre.y == 0.0f && centre.z == 0.0f) continue;
    if (!before.has_value()) before = History::snapshot(*document_);
    std::vector<geometry::Vec3> positions = mesh.positions;
    for (geometry::Vec3& position : positions) {
      position.x -= centre.x;
      position.y -= centre.y;
      position.z -= centre.z;
    }
    if (!document_->set_positions(static_cast<std::size_t>(object), positions)) continue;
    ++moved;
  }
  // Nothing to clear is an answer, not a failure - the same rule a normals recalculation follows. A step
  // for it would sit on the undo stack and undo a change that never happened.
  if (moved == 0) return true;
  history_.record("Clear Location", std::move(*before));
  last_op_ = LastOperation{};  // a step with no numbers to adjust: `F9` belongs to the transform below it
  viewport_key_ = 0;
  return true;
}

bool Application::subdivide_selection(std::uint32_t level) {
  if (document_ == nullptr || selection_.empty()) return false;
  // A transform owns the vertices of the objects it moves, and a subdivision replaces them outright.
  if (modal_ != ModalOp::kNone) return false;
  History::MeshState before = History::snapshot(*document_);
  std::string reason;
  if (!document_->subdivide_objects(selection_, level, &reason)) return false;
  // One step, and a `whole` one: the document has the same objects but not the same number of vertices in
  // them, and a step that only rewrote the vertices of the objects a later step still remembers would be a
  // step about a shape that no longer exists.
  history_.record("Subdivision", std::move(before), true);
  last_op_ = LastOperation{};  // a level cannot be adjusted afterwards: it is in the vertices now
  viewport_key_ = 0;
  return true;
}

bool Application::recalculate_normals() {
  if (document_ == nullptr || selection_.empty()) return false;
  // A transform owns the mesh while it runs: it writes positions from its own copy of them, and a second
  // writer in the middle of a slide would be a normals array about a shape that does not exist yet.
  if (modal_ != ModalOp::kNone) return false;
  std::optional<History::MeshState> before;
  std::uint32_t written = 0;
  for (std::int32_t object : selection_) {
    if (object < 0 || static_cast<std::size_t>(object) >= document_->objects().size()) continue;
    const geometry::ObjMesh& mesh = document_->objects()[static_cast<std::size_t>(object)].mesh;
    // A mesh that never had normals takes none - the scene's door refuses to grow the array, and a
    // recalculation does not go around that door. Such an object cannot produce a step.
    if (mesh.normals.size() != mesh.positions.size()) continue;
    const geometry::RecalculatedNormals result = geometry::recalculate_normals(mesh);
    // The comparison is the step's admission ticket: writing the same bytes again would move the version
    // counter of the document and invalidate a picture that is still right.
    if (result.normals == mesh.normals) continue;
    if (!before.has_value()) before = History::snapshot(*document_);
    document_->set_normals(static_cast<std::size_t>(object), result.normals);
    ++written;
  }
  if (written == 0) return true;  // nothing to write is an answer, not a failure: the mesh is consistent
  history_.record("Recalculate Normals", std::move(*before));
  // The last operation is the one on top of the stack, and this step is not a transform: `F9` must not go
  // on offering the move below it - re-applying that would rewrite geometry underneath a step it never
  // saw. A press that wrote nothing does *not* come here, and the panel keeps the move it belongs to.
  last_op_ = LastOperation{};
  viewport_key_ = 0;
  return true;
}

bool Application::open_redo_last() {
  if (document_ == nullptr || !last_op_.valid) return false;
  if (redo_open_) return true;  // a second `F9` while the panel is open is the same panel
  // Not over a move in flight: the panel adjusts the operation that is already in the stack, and a move
  // that is still being written is not. Opening it would push the transform's keymap over that move's -
  // the same layer twice, and the move left half-open underneath.
  if (modal_ != ModalOp::kNone) return false;
  if (!transform_modal_keymap_.has_value()) return false;
  redo_open_ = true;
  redo_base_ = last_op_.offset;
  redo_base_falloff_ = last_op_.falloff;
  redo_base_angle_ = last_op_.angle;
  redo_base_factor_ = last_op_.factor;
  // The anchor is the pointer as it stands: the panel does not jump the model, and the first movement
  // is a movement from zero. `G` has the same rule, for the same reason.
  if (pointer_seen_) {
    redo_start_x_ = pointer_at_.x;
    redo_start_y_ = pointer_at_.y;
  } else {
    redo_start_x_ = viewport_rect_.x + viewport_rect_.w / 2;
    redo_start_y_ = viewport_rect_.y + viewport_rect_.h / 2;
  }
  if (!push_modal_layer(*transform_modal_keymap_, ModalOp::kRedoLast)) {
    redo_open_ = false;
    return false;
  }
  // The live numbers the report prints while the panel is open, and the references the drag is measured
  // against: where the hand's angle and distance stand right now, so opening the panel moves nothing.
  move_.offset = last_op_.offset;
  move_.angle = last_op_.angle;
  move_.factor = last_op_.factor;
  redo_start_angle_ = pointer_angle(redo_start_x_, redo_start_y_);
  redo_start_radius_ = pointer_radius(redo_start_x_, redo_start_y_);
  refresh_redo_rows();
  viewport_key_ = 0;  // the panel is drawn in the overlay, so the frame has to be rebuilt
  return true;
}

bool Application::close_redo_last(bool apply) {
  if (!redo_open_) return false;
  redo_open_ = false;
  if (!apply) {
    // Back to the number the panel opened with - not to zero, and not to the state before the move: an
    // adjust panel that throws the move away when you close it would be a second undo button.
    // The number *and* the falloff the panel opened with: a radius grown while the panel was open is an
    // adjustment of the step, so `Esc` takes it back with the offset - otherwise the shape would stay
    // and only the translation would return.
    last_op_.falloff = redo_base_falloff_;
    last_op_.offset = redo_base_;
    last_op_.angle = redo_base_angle_;
    last_op_.factor = redo_base_factor_;
  } else {
    // Keeping the numbers means keeping the one the step is about: an offset for a move, an angle for a
    // turn, a factor for a scale. Copying all three would rewrite a move's angle with a zero it never had.
    switch (last_op_.kind) {
      case TransformKind::kRotate:
        last_op_.angle = move_.angle;
        break;
      case TransformKind::kScale:
        last_op_.factor = move_.factor;
        break;
      case TransformKind::kTranslate:
        last_op_.offset = move_.offset;
        break;
    }
  }
  apply_last_operation();
  // The undo step is *not* rewritten: it holds the vertices from before the move, and after an
  // adjustment that is still the state `Ctrl+Z` has to return to. One move is one step, adjusted or not.
  move_.offset = geometry::Vec3{};
  move_.objects.clear();
  move_.originals.clear();
  precision_ = false;
  pop_modal_layer();
  refresh_redo_rows();
  viewport_key_ = 0;
  return true;
}

bool Application::undo() {
  if (document_ == nullptr) return false;
  cancel_modal_for_history();
  // The last operation is the one on top of the stack. Once the stack moves, it is not: `F9` would
  // adjust geometry that the undo just put back, and the step it would rewrite is in the redo stack.
  last_op_ = LastOperation{};
  // No `viewport_key_ = 0` here: `Scene::set_positions` bumps the scene's revision, and the picture key
  // carries it - the same door the move walks through, for the same reason.
  const std::size_t objects_before = document_->objects().size();
  const bool did = history_.undo(*document_);
  if (did) repair_selection(objects_before);
  return did;
}

bool Application::redo() {
  if (document_ == nullptr) return false;
  cancel_modal_for_history();
  last_op_ = LastOperation{};
  const std::size_t objects_before = document_->objects().size();
  const bool did = history_.redo(*document_);
  if (did) repair_selection(objects_before);
  return did;
}

void Application::repair_selection(std::size_t objects_before) {
  // A step can move the document out from under the selection in two ways, and both end with a
  // selection the picture does not show - which is a `G` over something nobody can look at.
  // A `Delete` that is undone or redone changes the *number* of objects, so every index above the ones
  // that came back or went away means something else now. Renumbering by guess would silently select
  // the neighbour of what the user had; a step nobody saw is no reason to move a selection, so it goes.
  if (document_->objects().size() != objects_before) {
    clear_selection();
    return;
  }
  // A step that hides again (the undo of a `Show Hidden`) leaves objects in the selection that the
  // picture no longer shows: the same rule `H` follows when it hides them the first time.
  selection_.erase(std::remove_if(selection_.begin(), selection_.end(),
                                  [this](std::int32_t object) {
                                    return document_->objects()[static_cast<std::size_t>(object)].hidden;
                                  }),
                   selection_.end());
}

void Application::drop_last_operation() {
  if (redo_open_) {
    redo_open_ = false;
    move_.offset = geometry::Vec3{};
    pop_modal_layer();
    refresh_redo_rows();
  }
  last_op_ = LastOperation{};
}

void Application::cancel_modal_for_history() {
  // A modal in flight is not in the document: an unconfirmed move is a picture, and a band is a
  // selection. Undo has to drop it first, because a move that is still open holds the vertices as they
  // were when it began - replacing the document under it would leave it re-applying an offset to a
  // geometry that no longer exists. Cancelling is free: cancelling a move puts back exactly the bytes
  // the undo is about to look at anyway.
  if (modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale) {
    end_move(false);
  } else if (modal_ == ModalOp::kRedoLast) {
    close_redo_last(false);
  } else if (marquee_.active()) {
    pointer_cancel();
  }
}

bool Application::push_modal_layer(const shell::input::Keymap& keymap, ModalOp op) {
  if (modal_ == op) return true;
  if (modal_ != ModalOp::kNone) pop_modal_layer();
  if (!keymaps_.push(const_cast<shell::input::Keymap&>(keymap))) return false;
  if (!keymaps_.raise(keymap.name())) return false;
  modal_ = op;
  return true;
}

bool Application::pop_modal_layer() {
  if (modal_ == ModalOp::kNone) return false;
  // Both modal keymaps are ours and both carry their own name; removing the one that is up is enough,
  // and removing by name cannot take out a layer that belongs to somebody else.
  const bool transform_modal =
      modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale ||
      modal_ == ModalOp::kRedoLast;
  keymaps_.remove(transform_modal ? "Sculper Transform" : "Sculper Modal");
  modal_ = ModalOp::kNone;
  // The shell's own rows go back to the front, because they were in front before the drag.
  if (user_keymap_.has_value()) keymaps_.raise(user_keymap_->name());
  return true;
}

bool Application::set_tool(Tool tool) {
  std::string reason;
  if (!push_tool_layer(tool, &reason)) return false;
  tool_ = tool;
  refresh_toolbar_rows();
  return true;
}

bool Application::begin_select_gesture(const shell::input::Event& event, const BoxSelection& how) {
  // A gesture needs a picture to happen in, and a press on the panel belongs to the panel: this build
  // must not invent a band that starts outside the thing it selects in. The exception is the armed box,
  // because `B` already said what the next press means.
  if (document_ == nullptr || !viewport_image_.valid() || viewport_rect_.empty()) return false;
  if (!box_armed_) {
    if (event.x < viewport_rect_.x || event.y < viewport_rect_.y || event.x >= viewport_rect_.right() ||
        event.y >= viewport_rect_.bottom()) {
      return false;
    }
  }
  if (!marquee_.begin(event.x, event.y, how)) return false;
  // The drag's own keymap on top of everything: `Esc` is `CANCEL`, `Enter` is `APPLY`, and both are rows
  // in a keymap instead of a branch in the event handler.
  push_modal_layer(*modal_keymap_, ModalOp::kGesture);
  return true;
}

bool Application::open(const ApplicationSettings& settings, std::string* reason) {
  close();
  settings_ = settings;

  if (settings_.scale < sculper::shell::kMinUserScale ||
      settings_.scale > sculper::shell::kMaxUserScale) {
    if (reason != nullptr) {
      *reason = "scale " + std::to_string(settings_.scale) + " is outside the range the shell draws (" +
                std::to_string(sculper::shell::kMinUserScale) + " to " +
                std::to_string(sculper::shell::kMaxUserScale) + ")";
    }
    return false;
  }
  if (settings_.width < kMinWidth || settings_.height < kMinHeight) {
    if (reason != nullptr) {
      *reason = "a window of " + std::to_string(settings_.width) + "x" +
                std::to_string(settings_.height) + " is smaller than the " + std::to_string(kMinWidth) +
                "x" + std::to_string(kMinHeight) + " three editors need";
    }
    return false;
  }

  // The theme is optional in the sense that the shell has colours without one, and mandatory in the
  // sense that a theme *that was asked for and does not read* is an error, not a fallback.
  if (!settings_.theme_path.empty()) {
    std::string error;
    if (!sculper::theme::read_theme_file(settings_.theme_path, &theme_bytes_, &error)) {
      if (reason != nullptr) *reason = "theme: " + error;
      theme_bytes_.clear();
      return false;
    }
    const sculper::theme::ThemeView view =
        sculper::theme::ThemeView::read(theme_bytes_, sculper::theme::kThemeName);
    if (!view.ok()) {
      if (reason != nullptr) {
        *reason = "theme " + settings_.theme_path + ": " +
                  std::string(sculper::theme::verdict_name(view.verdict()));
      }
      theme_bytes_.clear();
      return false;
    }
    theme_name_ = std::string(view.identity().name);
    load_palette();
  } else {
    theme_name_.clear();
    palette_ = Palette{};
    for (sculper::shell::editors::Palette& palette : area_palettes_) palette = Palette{};
    background_ = rgba(12, 13, 15);
    chrome_ = rgba(31, 43, 39);
    header_ = rgba(11, 15, 14);
  }

  surface_ = sculper::shell::Surface(settings_.width, settings_.height);
  frame_index_ = 0;

  // Storage sized once. A frame that allocates is a frame that can fail at 60 Hz, and the display
  // list's `dropped()` is the number that says whether the size was enough.
  items_.assign(4096, Item{});
  ids_.assign(4096, sculper::shell::kNoItem);
  list_ = sculper::shell::DisplayList(items_.data(), ids_.data(),
                                      static_cast<std::uint32_t>(items_.size()));
  // The second pass is a header, four labels, a gizmo and a cursor: 256 items is a wide margin, and a
  // separate array keeps the two lists from fighting over one capacity.
  overlay_items_.assign(256, Item{});
  overlay_ids_.assign(256, sculper::shell::kNoItem);
  overlay_ = sculper::shell::DisplayList(overlay_items_.data(), overlay_ids_.data(),
                                         static_cast<std::uint32_t>(overlay_items_.size()));
  // The font, at the size this scale needs: a 13 px UI font at 100 %, a 26 px one at 200 %. Read
  // before the plan is bound so that a frame always has its page; a missing font is not an error -
  // the labels are absent and everything else draws, which is what this build did until now.
  const auto pixel_size = static_cast<std::uint32_t>(13.0f * settings_.scale + 0.5f);
  load_font(pixel_size);

  quads_.assign(sculper::shell::Plan::kMaxQuads, sculper::shell::Quad{});
  batch_storage_.assign(sculper::shell::Plan::kMaxBatches, sculper::shell::Batch{});
  if (!plan_.bind(quads_.data(), static_cast<std::uint32_t>(quads_.size()),
                  batch_storage_.data(), static_cast<std::uint32_t>(batch_storage_.size()))) {
    if (reason != nullptr) *reason = "the frame storage could not be bound";
    close();
    return false;
  }

  if (!setup_keymaps(reason)) {
    close();
    return false;
  }

  return resize(settings_.width, settings_.height, reason);
}

void Application::close() {
  surface_ = sculper::shell::Surface();
  layout_.clear();
  theme_bytes_.clear();
  theme_name_.clear();
  viewport_image_ = shell::Surface();
  viewport_stats_ = render::RasterStats{};
  viewport_rect_ = shell::Rect{};
  font_.reset();
  font_bytes_.clear();
  glyph_page_.clear();
  glyph_slots_.clear();
  glyph_cache_.clear();
  glyph_row_scratch_.clear();
  font_path_.clear();
  items_.clear();
  ids_.clear();
  quads_.clear();
  batch_storage_.clear();
  list_ = sculper::shell::DisplayList(nullptr, nullptr, 0);
  overlay_items_.clear();
  overlay_ids_.clear();
  overlay_ = sculper::shell::DisplayList(nullptr, nullptr, 0);
  keymaps_ = shell::input::KeymapStack();
  user_keymap_.reset();
  user_bindings_ = {};
  tool_ = Tool::kSelectBox;
  box_armed_ = false;
  toolbar_open_ = false;
  toolbar_row_count_ = 0;
  modal_ = ModalOp::kNone;
  history_.clear();
  move_ = MoveModal{};
  modal_rows_skipped_ = 0;
  screen_rows_skipped_ = 0;
  has_confirmed_ = false;
  camera_.reset();
  view_moved_ = false;
  view_nav_ = ViewNav{};
  last_operator_.clear();
  frame_index_ = 0;
  last_ = FrameReport{};
}

void Application::load_palette() {
  const sculper::theme::ThemeView view =
      sculper::theme::ThemeView::read(theme_bytes_, sculper::theme::kThemeName);
  palette_.panel = theme_colour(view, "tui.panel_back", Rgba{26, 28, 31, 255});
  palette_.header = theme_colour(view, "tui.panel_header", Rgba{33, 36, 41, 255});
  palette_.chrome = theme_colour(view, "tui.editor_border", Rgba{44, 48, 54, 255});
  palette_.separator = theme_colour(view, "tui.wcol_list_item.outline", Rgba{12, 13, 15, 255});
  background_ = theme_colour(view, "space_view3d.back", Rgba{12, 13, 15, 255});
  chrome_ = palette_.chrome;
  header_ = theme_colour(view, "space_topbar.back", palette_.header);

  // Three editors, three theme backgrounds. The theme has one per editor kind and they are not the
  // same colour; using `tui.panel_back` for all three is what turned the first frame into a single
  // dark rectangle.
  struct KindColours {
    EditorKind kind;
    const char* back;
    const char* header;
  };
  const KindColours kinds[3] = {
      {EditorKind::kOutliner, "space_outliner.back", "space_outliner.header"},
      {EditorKind::kViewport, "space_view3d.back", "space_view3d.header"},
      {EditorKind::kProperties, "space_properties.back", "space_properties.header"},
  };
  using sculper::shell::editors::OutlinerPalette;
  using sculper::shell::editors::PropertiesPalette;
  outliner_palette_.panel = theme_colour(view, "space_outliner.back", outliner_palette_.panel);
  outliner_palette_.row_selected =
      theme_colour(view, "tui.wcol_list_item.inner_sel", outliner_palette_.row_selected);
  outliner_palette_.row_active =
      theme_colour(view, "space_outliner.active_object", outliner_palette_.row_active);
  outliner_palette_.match = theme_colour(view, "space_outliner.match", outliner_palette_.match);
  outliner_palette_.text = theme_colour(view, "space_outliner.text", outliner_palette_.text);
  outliner_palette_.text_dim = theme_colour(view, "tui.panel_text", outliner_palette_.text_dim);
  outliner_palette_.twistie =
      theme_colour(view, "space_outliner.header_text", outliner_palette_.twistie);
  outliner_palette_.icon = theme_colour(view, "tui.panel_title", outliner_palette_.icon);
  outliner_palette_.search_background =
      theme_colour(view, "tui.wcol_list_item.inner", outliner_palette_.search_background);
  outliner_palette_.search_border =
      theme_colour(view, "tui.wcol_list_item.outline", outliner_palette_.search_border);

  properties_palette_.panel = theme_colour(view, "space_properties.back", properties_palette_.panel);
  properties_palette_.header =
      theme_colour(view, "space_properties.header", properties_palette_.header);
  properties_palette_.header_text =
      theme_colour(view, "space_properties.title", properties_palette_.header_text);
  properties_palette_.text = theme_colour(view, "space_properties.text", properties_palette_.text);
  properties_palette_.text_dim = theme_colour(view, "tui.panel_text", properties_palette_.text_dim);
  properties_palette_.field = theme_colour(view, "tui.wcol_box.inner", properties_palette_.field);
  properties_palette_.field_border =
      theme_colour(view, "tui.wcol_box.outline", properties_palette_.field_border);
  properties_palette_.bar = theme_colour(view, "tui.panel_active", properties_palette_.bar);
  properties_palette_.checkbox = theme_colour(view, "tui.panel_active", properties_palette_.checkbox);
  properties_palette_.hairline =
      theme_colour(view, "tui.wcol_list_item.outline", properties_palette_.hairline);

  for (std::size_t index = 0; index < 3; ++index) {
    sculper::shell::editors::Palette& palette = area_palettes_[index];
    palette.panel = theme_colour(view, kinds[index].back, palette_.panel);
    palette.header = theme_colour(view, kinds[index].header, palette_.header);
    palette.chrome = palette_.chrome;
    palette.separator = palette_.separator;
  }
}

bool Application::resize(std::int32_t width, std::int32_t height, std::string* reason) {
  if (!is_open()) {
    if (reason != nullptr) *reason = "the application is not open";
    return false;
  }
  if (width < kMinWidth || height < kMinHeight) {
    if (reason != nullptr) {
      *reason = "a window of " + std::to_string(width) + "x" + std::to_string(height) +
                " is smaller than the " + std::to_string(kMinWidth) + "x" + std::to_string(kMinHeight) +
                " three editors need";
    }
    return false;
  }

  const Scaler scaler(settings_.scale);
  const float content_top = kTopBar;
  const float content_height =
      static_cast<float>(height) / settings_.scale - kTopBar - kStatusBar;
  const float content_width = static_cast<float>(width) / settings_.scale;
  const float middle_width = content_width - kOutlinerWidth - kPropertiesWidth;

  std::array<Area, 3> areas{};
  areas[0].kind = EditorKind::kOutliner;
  areas[0].logical = sculper::shell::RectF{0.0f, content_top, kOutlinerWidth, content_height};
  areas[1].kind = EditorKind::kViewport;
  areas[1].logical = sculper::shell::RectF{kOutlinerWidth, content_top, middle_width, content_height};
  areas[2].kind = EditorKind::kProperties;
  areas[2].logical = sculper::shell::RectF{kOutlinerWidth + middle_width, content_top,
                                           kPropertiesWidth, content_height};

  Layout fresh;
  const std::uint32_t placed = layout_areas(areas.data(), static_cast<std::uint32_t>(areas.size()),
                                            scaler, &fresh);
  if (placed != areas.size()) {
    if (reason != nullptr) *reason = "the layout placed " + std::to_string(placed) + " of 3 editors";
    return false;
  }
  for (std::uint32_t index = 0; index < fresh.size(); ++index) {
    if (fresh.at(index).degenerate) {
      if (reason != nullptr) {
        *reason = std::string("the editor ") + sculper::shell::editors::name(fresh.at(index).kind) +
                  " has no room at this size";
      }
      return false;
    }
  }

  layout_ = fresh;
  settings_.width = width;
  settings_.height = height;
  surface_ = sculper::shell::Surface(width, height);
  frame_index_ = 0;  // a new size is a new picture; the frame counter starts again with it
  return true;
}

void Application::draw_editor_content() {
  const Scaler scaler(settings_.scale);
  const PlacedArea* outliner = layout_.find(EditorKind::kOutliner);
  const PlacedArea* properties = layout_.find(EditorKind::kProperties);

  if (outliner != nullptr && !outliner->main.empty_region()) {
    std::array<sculper::shell::editors::OutlinerItem, std::size(kSampleScene)> items{};
    for (std::size_t index = 0; index < std::size(kSampleScene); ++index) {
      const SampleRow& row = kSampleScene[index];
      sculper::shell::editors::OutlinerItem& item = items[index];
      item.name = row.name;
      item.depth = row.depth;
      item.type = row.type;
      item.has_children = row.has_children;
      item.expanded = row.expanded;
      item.selected = row.selected;
      item.active = row.active;
    }
    sculper::shell::editors::draw_outliner(
        outliner->main.rect, items.data(), static_cast<std::uint32_t>(items.size()), 0,
        sculper::shell::editors::default_style(), scaler, outliner_palette_, font(), list_);
  }

  if (properties != nullptr && !properties->main.empty_region()) {
    const sculper::shell::editors::PropertyPanel panels[2] = {
        {"Transform", kTransformRows, static_cast<std::uint32_t>(std::size(kTransformRows)), true},
        {"Material", kMaterialRows, static_cast<std::uint32_t>(std::size(kMaterialRows)), true},
    };
    property_items_.assign(128, sculper::shell::editors::PropertyItem{});
    sculper::shell::editors::draw_properties(
        properties->main.rect, panels, 2, 0, sculper::shell::editors::default_properties_style(),
        scaler, properties_palette_, font(), list_, property_items_.data(),
        static_cast<std::uint32_t>(property_items_.size()));
  }

  // The viewport goes into its own list, not this one: the picture is composited between the two
  // passes, so the panel is below it and this overlay above it. When there is no picture the overlay
  // paints the flat ground itself, and the frame is the one every earlier step produced.
  const PlacedArea* viewport = layout_.find(EditorKind::kViewport);
  if (viewport != nullptr && !viewport->main.empty_region()) {
    sculper::shell::editors::ViewportLabels labels;
    labels.mode = "Object Mode";
    labels.engine = "Solid";
    labels.view = "User Perspective";
    const sculper::shell::editors::ViewportStyle& style =
        sculper::shell::editors::default_viewport_style();
    const sculper::shell::Rect image_rect = sculper::shell::editors::viewport_image_rect(
        viewport->main.rect, style, scaler);
    const bool has_image = viewport_image_.valid() && image_rect == viewport_rect_;
    sculper::shell::editors::GizmoAxis axes[3] = {};
    const sculper::shell::Point cursor{image_rect.x + image_rect.w / 2,
                                       image_rect.y + image_rect.h / 2};

    // The objects as handles: their origins, projected through the same camera the picture was taken
    // with, and mapped from the picture's pixels back into the window's. A handle that lands behind
    // the camera or outside the image is not drawn - `draw_viewport` culls it and says how many, which
    // is why the count is reported rather than assumed.
    std::vector<sculper::shell::editors::ViewportHandle> handles;
    viewport_handles_ = 0;
    viewport_handles_selected_ = 0;
    if (has_image && document_ != nullptr) {
      // The view the handles are projected with: the same one the picture was taken with, or a handle
      // would sit next to the object it names after a single orbit.
      const render::Camera view = view_camera();
      const auto& objects = document_->objects();
      handles.reserve(objects.size());
      for (std::size_t index = 0; index < objects.size(); ++index) {
        geometry::Box box;
        for (const geometry::Vec3& position : objects[index].mesh.positions) box.grow(position);
        if (box.empty) continue;
        const geometry::Vec3 centre = (box.min + box.max) * 0.5f;
        float px = 0.0f;
        float py = 0.0f;
        if (!render::project_point(view, viewport_image_.width(),
                                   viewport_image_.height(), centre, &px, &py)) {
          continue;
        }
        sculper::shell::editors::ViewportHandle handle;
        handle.at = window_point_of_image_pixel(image_rect, viewport_image_, px, py);
        handle.selected = is_selected(static_cast<std::int32_t>(index));
        if (handle.selected) ++viewport_handles_selected_;
        handles.push_back(handle);
      }
      viewport_handles_ = static_cast<std::uint32_t>(handles.size());
    }
    sculper::shell::editors::draw_viewport(
        viewport->main.rect, labels, axes, handles.empty() ? nullptr : handles.data(),
        static_cast<std::uint32_t>(handles.size()), cursor, style, scaler, viewport_palette_, font(),
        overlay_, !has_image);
    // The rubber band goes on top of the picture, and only once it is a band: a press that has not
    // travelled is still a click, and a click that draws a frame is a click the user cannot see the
    // result of. The rectangle is in window pixels, which is what the overlay paints in.
    if (has_image && marquee_.active() && marquee_.dragging()) {
      marquee_edges_ = sculper::shell::editors::draw_marquee(marquee_.band(), image_rect, scaler,
                                                            viewport_palette_.band, overlay_);
    }
    // The tool popup last: it is the one thing in this pass that is *about* the input, so it goes on top
    // of the band and of the picture, and only while it is open.
    if (toolbar_open_) {
      const sculper::shell::editors::ToolPopupDraw popup = sculper::shell::editors::draw_tool_popup(
          viewport->main.rect, toolbar_rows_.data(), toolbar_row_count_, style, scaler,
          viewport_palette_, font(), overlay_);
      toolbar_drawn_ = popup.drawn;
      toolbar_listed_ = popup.rows;
    }
    // ... and the adjust panel after it, in the other corner: two boxes that talk about different
    // questions never cover each other, and the panel outlives the move it belongs to.
    if (redo_open_) {
      const sculper::shell::editors::RedoPanelDraw panel = sculper::shell::editors::draw_redo_panel(
          viewport->main.rect, redo_rows(), kRedoRows, style, scaler, viewport_palette_, font(),
          overlay_);
      redo_drawn_ = panel.drawn;
      redo_listed_ = panel.rows;
    }
  }
}

std::uint64_t Application::picture_key(const shell::Rect& rect) const {
  std::uint64_t key = 1469598103934665603ull;  // FNV-1a, the same one the surface hash uses
  const auto feed = [&key](std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
      key ^= (value >> shift) & 0xFFull;
      key *= 1099511628211ull;
    }
  };
  // Floats by their bits, not by their value: two cameras that differ in the last mantissa bit are two
  // cameras, and a key that rounded them together would keep a stale picture.
  const auto feed_real = [&feed](float value) {
    feed(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(value)));
  };
  const auto feed_colour = [&feed](const shell::Rgba& colour) {
    feed((static_cast<std::uint64_t>(colour.r) << 24) | (static_cast<std::uint64_t>(colour.g) << 16) |
         (static_cast<std::uint64_t>(colour.b) << 8) | static_cast<std::uint64_t>(colour.a));
  };
  // Through `uint32_t` and not through a mask: `x & 0xFFFFFFFFull` is an `unsigned long long` on this
  // platform and back into a `uint64_t` is a conversion gcc flags and clang does not - the kind of
  // difference that only shows up on one compiler. The cast is exact for both signs (two's complement)
  // and needs no mask at all.
  feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.x)));
  feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.y)));
  feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.w)));
  feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.h)));
  if (document_ == nullptr) return key + 1;  // a key no scene can produce: "there is nothing to draw"

  const render::Camera camera = view_camera();
  for (const render::Vec3 v : {camera.eye, camera.target, camera.up}) {
    feed_real(v.x);
    feed_real(v.y);
    feed_real(v.z);
  }
  feed_real(camera.fov_y_degrees);
  feed_real(camera.near_plane);
  const render::Light& light = document_->light();
  feed_real(light.direction.x);
  feed_real(light.direction.y);
  feed_real(light.direction.z);
  feed_real(light.ambient);
  feed_colour(document_->background());
  // The revision and not only the sizes: a moved cube has the same vertex count before and after, and a
  // picture keyed on that would keep the picture from before the drag.
  feed(document_->revision());
  feed(static_cast<std::uint64_t>(document_->objects().size()));
  feed(static_cast<std::uint64_t>(document_->triangles()));
  feed(static_cast<std::uint64_t>(document_->vertices()));
  // The objects' own colours and their geometry sizes: a scene can only gain and lose objects through
  // `add_*`, which changes these numbers, so a picture is never kept for geometry that went away.
  for (const render::SceneObject& object : document_->objects()) {
    feed_colour(object.base);
    feed(static_cast<std::uint64_t>(object.mesh.positions.size()));
    feed(static_cast<std::uint64_t>(object.mesh.indices.size()));
  }
  // The selection is part of the picture - a silhouette is pixels - so a click that changes it has to
  // change the key, or the mark would only appear once the camera moved.
  feed(static_cast<std::uint64_t>(selection_.size()));
  for (std::int32_t object : selection_) {
    feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(object)));
  }
  const shell::Rgba& mark = kSelectionColour;
  feed_colour(mark);
  return key;
}

bool Application::render_viewport_image() {
  const auto drop = [this]() {
    viewport_image_ = shell::Surface();
    viewport_stats_ = render::RasterStats{};
    viewport_rect_ = shell::Rect{};
    viewport_key_ = 0;
    viewport_rendered_ = false;
  };
  viewport_rendered_ = false;
  if (document_ == nullptr || document_->objects().empty()) {
    drop();
    return false;
  }
  const PlacedArea* viewport = layout_.find(EditorKind::kViewport);
  if (viewport == nullptr || viewport->main.empty_region()) {
    drop();
    return false;
  }

  const Scaler scaler(settings_.scale);
  const shell::Rect image = sculper::shell::editors::viewport_image_rect(
      viewport->main.rect, sculper::shell::editors::default_viewport_style(), scaler);
  if (image.empty()) {
    drop();
    return false;
  }

  // At most `kViewportImageMaxWidth` wide, and never taller than the rect: the aspect of the *rect* is
  // what the camera sees, so the height follows from the width and the rect's shape, not the reverse.
  const std::int32_t width = std::min(image.w, kViewportImageMaxWidth);
  const std::int32_t height = std::max<std::int32_t>(
      1, static_cast<std::int32_t>(static_cast<std::int64_t>(width) * image.h / image.w));

  // The picture from the last frame is kept while the key says it is still the right one. A static
  // scene therefore costs a hash of a few dozen numbers per frame instead of a raster pass - and the
  // moment the camera moves or an object is added, the key changes and the picture is drawn again.
  const std::uint64_t key = picture_key(image);
  if (viewport_image_.valid() && key == viewport_key_ && width == viewport_image_.width() &&
      height == viewport_image_.height()) {
    viewport_rect_ = image;
    return true;
  }

  // The selection is drawn into the picture, not over it: an outline that the blit carries with it, so
  // the mark is on the model and not on the frame's glass.
  render::Highlight highlight;
  highlight.colour = kSelectionColour;
  for (std::int32_t object : selection_) {
    if (object >= 0 && static_cast<std::size_t>(object) < document_->objects().size()) {
      highlight.objects.push_back(object);
    }
  }

  std::string reason;
  // The view, not the scene's camera: an orbit the user made must reach the picture, and the scene's
  // camera must not learn about it.
  const render::Camera view = view_camera();
  if (!document_->render(width, height, 1, &viewport_image_, &viewport_stats_, &reason, highlight,
                      view)) {
    // A highlight that names an object the scene does not have is a stale selection, not a broken
    // picture: drop the mark, keep the picture.
    highlight.objects.clear();
    if (!document_->render(width, height, 1, &viewport_image_, &viewport_stats_, &reason, highlight,
                        view)) {
      drop();
      return false;
    }
  }
  viewport_rect_ = image;
  viewport_key_ = key;
  viewport_rendered_ = true;
  return true;
}

namespace {

/// Where the font lives, relative to the working directory first and then upwards - the same three
/// guesses the theme path makes, because a binary in a build tree and a binary in a ZIP folder have
/// different ideas about where the repository root is.
std::string find_font_file() {
  namespace fs = std::filesystem;
  const std::vector<std::string> candidates = {
      "branding/wordmark/fonts/inter-latin-600-normal.ttf",
      "../branding/wordmark/fonts/inter-latin-600-normal.ttf",
      "../../branding/wordmark/fonts/inter-latin-600-normal.ttf",
  };
  std::error_code ignored;
  for (const std::string& candidate : candidates) {
    if (fs::exists(candidate, ignored)) return candidate;
  }
  return std::string();
}

}  // namespace

bool Application::load_font(std::uint32_t pixel_size) {
  font_.reset();
  font_bytes_.clear();
  font_path_ = find_font_file();
  if (font_path_.empty()) return false;

  std::ifstream file(font_path_, std::ios::binary);
  if (!file) {
    font_path_.clear();
    return false;
  }
  font_bytes_.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

  // The glyph count comes out of the font's own `maxp` table, and `open` refuses a storage that
  // cannot hold every glyph - so the header is read once here, before anything is sized. Two passes
  // over `open` would not work: the first one is the pass that needs the numbers.
  const sculper::shell::text::SfntTables header =
      sculper::shell::text::parse_sfnt(font_bytes_.data(), font_bytes_.size());
  if (!header.ok) {
    font_bytes_.clear();
    font_path_.clear();
    return false;
  }

  glyph_page_.assign(static_cast<std::size_t>(kGlyphPageSize) * kGlyphPageSize, 0);
  glyph_row_scratch_.assign(static_cast<std::size_t>(kGlyphPageSize), 0);
  glyph_slots_.assign(header.glyphs, sculper::shell::text::TrueTypeFont::kNoSlot);
  glyph_cache_.assign(header.glyphs, sculper::shell::text::TrueTypeFont::Cached{});

  auto storage = sculper::shell::text::TrueTypeFont::Storage{};
  storage.atlas = glyph_page_.data();
  storage.atlas_bytes = glyph_page_.size();
  storage.glyph_to_slot = glyph_slots_.data();
  storage.glyph_slots = glyph_slots_.size();
  storage.cache = glyph_cache_.data();
  storage.cache_entries = glyph_cache_.size();
  storage.row_scratch = glyph_row_scratch_.data();
  storage.row_scratch_entries = glyph_row_scratch_.size();

  sculper::shell::text::TrueTypeFont::Limits limits;
  limits.page_size = static_cast<std::uint16_t>(kGlyphPageSize);
  font_ = std::make_unique<sculper::shell::text::TrueTypeFont>();
  if (!font_->open(font_bytes_.data(), font_bytes_.size(), pixel_size, storage, limits)) {
    font_.reset();
    font_bytes_.clear();
    glyph_page_.clear();
    glyph_slots_.clear();
    glyph_cache_.clear();
    glyph_row_scratch_.clear();
    font_path_.clear();
    return false;
  }
  return true;
}

void Application::compose_display_list() {
  // The list is rebuilt rather than retained across frames, and that is a deliberate exception to the
  // renderer's retained-list design: the editors have no state of their own yet (no scroll, no
  // selection), so there is nothing to keep an id for - and a retained list of items that never
  // change would only hide that. The moment the first widget keeps state, this becomes an update pass
  // and the ids start to matter.
  list_.reset();
  overlay_.reset();

  const Scaler scaler(settings_.scale);
  const Rect window = surface_.bounds();

  // The chrome: a top bar and a status bar, then the editors between them.
  Item top_bar;
  top_bar.rect = scaler.rect(0.0f, 0.0f, static_cast<float>(settings_.width) / settings_.scale, kTopBar);
  top_bar.color = header_;
  top_bar.layer = 1;
  list_.add(top_bar);

  Item status_bar;
  status_bar.rect = scaler.rect(0.0f, static_cast<float>(settings_.height) / settings_.scale - kStatusBar,
                                static_cast<float>(settings_.width) / settings_.scale, kStatusBar);
  status_bar.color = header_;
  status_bar.layer = 1;
  list_.add(status_bar);

  // The editors: the panel, its header, its hairline, and the content ground. This is the layout's
  // own draw pass - the same one the hit test is written against - called once per area with that
  // editor's own palette, because a theme names a different background for each of the three.
  for (std::uint32_t index = 0; index < layout_.size(); ++index) {
    const PlacedArea& area = layout_.at(index);
    // By kind, not by cast: the enum's order is the protocol's business, and an index that happens to
    // line up today is a palette that silently swaps two editors the day a kind is inserted.
    const sculper::shell::editors::Palette& palette = area_palettes_[palette_slot(area.kind)];
    sculper::shell::editors::draw_editor(area, palette, list_);
  }

  draw_editor_content();

  // The seams, in the app's own hand: a window whose panels happen to share a colour would otherwise
  // have no edge at all, and an edge is what makes three editors one window.
  const float window_width = static_cast<float>(settings_.width) / settings_.scale;
  const float window_height = static_cast<float>(settings_.height) / settings_.scale;
  const auto add_line = [&](const sculper::shell::RectF& logical, std::uint16_t layer) {
    Item line;
    line.rect = scaler.rect(logical.x, logical.y, logical.w, logical.h);
    line.color = chrome_;
    line.layer = layer;
    list_.add(line);
  };
  add_line(sculper::shell::RectF{0.0f, kTopBar - 1.0f / settings_.scale, window_width,
                                 1.0f / settings_.scale},
           2);
  add_line(sculper::shell::RectF{0.0f, window_height - kStatusBar - 1.0f / settings_.scale,
                                 window_width, 1.0f / settings_.scale},
           2);
  for (std::uint32_t index = 1; index < layout_.size(); ++index) {
    const float x = static_cast<float>(layout_.at(index).outer.x) / settings_.scale;
    add_line(sculper::shell::RectF{x, kTopBar, 1.0f / settings_.scale, window_height - kTopBar - kStatusBar},
             2);
  }

  // The frame-time overlay, when it is on: a small block in the corner with the numbers a developer
  // reads. It is drawn as a shape here and gets text when the atlas lands.
  if (settings_.overlay) {
    Item overlay;
    overlay.rect = scaler.rect(static_cast<float>(settings_.width) / settings_.scale - 120.0f, kTopBar + 8.0f,
                               112.0f, 40.0f);
    overlay.color = palette_.separator;
    overlay.radius = static_cast<std::uint16_t>(scaler.px(3.0f));
    overlay.layer = 3;
    list_.add(overlay);
  }

  (void)window;
}

std::int32_t Application::object_at(std::int32_t x, std::int32_t y) const {
  if (document_ == nullptr || !viewport_image_.valid() || viewport_rect_.empty()) return -1;
  if (x < viewport_rect_.x || y < viewport_rect_.y || x >= viewport_rect_.right() ||
      y >= viewport_rect_.bottom()) {
    return -1;
  }
  // The click in the window, as a pixel of the picture the rasteriser made - the inverse of the blit.
  const float px = (static_cast<float>(x - viewport_rect_.x) + 0.5f) *
                       static_cast<float>(viewport_image_.width()) /
                       static_cast<float>(viewport_rect_.w) - 0.5f;
  const float py = (static_cast<float>(y - viewport_rect_.y) + 0.5f) *
                       static_cast<float>(viewport_image_.height()) /
                       static_cast<float>(viewport_rect_.h) - 0.5f;
  const render::PickHit hit =
      document_->pick(view_camera(), viewport_image_.width(), viewport_image_.height(), px, py);
  return hit.valid() ? hit.object : -1;
}

bool Application::pick(std::int32_t x, std::int32_t y) {
  // A click replaces the selection, whether it hit or not: a click on empty space deselects, and a
  // click on the panel does too (it is the same sentence - "you clicked somewhere that is not an
  // object"). That is the difference from Shift-click, which stays silent on a miss.
  clear_selection();
  const std::int32_t object = object_at(x, y);
  if (object < 0) return false;
  selection_.push_back(object);
  return true;
}

bool Application::subtract_pick(std::int32_t x, std::int32_t y) {
  const std::int32_t object = object_at(x, y);
  if (object < 0) return false;
  for (std::size_t index = 0; index < selection_.size(); ++index) {
    if (selection_[index] != object) continue;
    selection_.erase(selection_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
  }
  return false;
}

bool Application::toggle_pick(std::int32_t x, std::int32_t y) {
  // Shift-click: the same ray, but the answer is combined with what is already selected. A click on
  // nothing leaves the selection alone - with Shift held, empty space is not a deselect, it is a miss.
  const std::int32_t object = object_at(x, y);
  if (object < 0) return false;
  for (std::size_t index = 0; index < selection_.size(); ++index) {
    if (selection_[index] != object) continue;
    selection_.erase(selection_.begin() + static_cast<std::ptrdiff_t>(index));
    // The removed object was the active one: the active object is now the previous click, not -1,
    // because the selection still holds objects a panel should show.
    return true;
  }
  selection_.push_back(object);
  return true;
}

std::uint32_t Application::box_pick(std::int32_t x0, std::int32_t y0, std::int32_t x1,
                                    std::int32_t y1, BoxSelection how) {
  if (document_ == nullptr || !viewport_image_.valid() || viewport_rect_.empty()) {
    if (how.op == BoxOp::kReplace) clear_selection();
    return 0;
  }
  // Window pixels into picture pixels: the same inverse of the blit that a click uses, for both
  // corners, so a band and a click agree about where the picture is.
  const auto to_image = [this](std::int32_t window_x, std::int32_t window_y, float* px,
                               float* py) {
    *px = (static_cast<float>(window_x - viewport_rect_.x) + 0.5f) *
              static_cast<float>(viewport_image_.width()) /
              static_cast<float>(viewport_rect_.w) -
          0.5f;
    *py = (static_cast<float>(window_y - viewport_rect_.y) + 0.5f) *
              static_cast<float>(viewport_image_.height()) /
              static_cast<float>(viewport_rect_.h) -
          0.5f;
  };
  float ax = 0.0f;
  float ay = 0.0f;
  float bx = 0.0f;
  float by = 0.0f;
  to_image(x0, y0, &ax, &ay);
  to_image(x1, y1, &bx, &by);
  render::PixelRect band = render::PixelRect::between(ax, ay, bx, by);
  // Clipped to the picture: the part of the band outside is not part of the question.
  const float left = 0.0f;
  const float top = 0.0f;
  const float right = static_cast<float>(viewport_image_.width()) - 1.0f;
  const float bottom = static_cast<float>(viewport_image_.height()) - 1.0f;
  if (band.x0 < left) band.x0 = left;
  if (band.y0 < top) band.y0 = top;
  if (band.x1 > right) band.x1 = right;
  if (band.y1 > bottom) band.y1 = bottom;
  if (band.empty() || band.x1 < left || band.y1 < top) {
    // The band never reached the picture: a click on the panel, not a selection. Replacing clears,
    // adding and subtracting leave the selection alone - there was nothing to add or take away.
    if (how.op == BoxOp::kReplace) clear_selection();
    return 0;
  }
  const std::vector<std::int32_t> found = document_->objects_in_rect(
      view_camera(), viewport_image_.width(), viewport_image_.height(), band, how.band);
  if (how.op == BoxOp::kReplace) clear_selection();
  if (how.op == BoxOp::kSubtract) {
    // The band takes away what it covers, in click order preserved: the active object stays the last
    // one that is still selected, or becomes nothing when the band took everything.
    std::vector<std::int32_t> kept;
    kept.reserve(selection_.size());
    for (std::int32_t selected : selection_) {
      bool taken = false;
      for (std::int32_t object : found) {
        if (object == selected) {
          taken = true;
          break;
        }
      }
      if (!taken) kept.push_back(selected);
    }
    selection_.swap(kept);
    return static_cast<std::uint32_t>(found.size());
  }
  for (std::int32_t object : found) {
    if (!is_selected(object)) selection_.push_back(object);
  }
  return static_cast<std::uint32_t>(found.size());
}

bool Application::pointer_press(std::int32_t x, std::int32_t y, PointerModifiers modifiers) {
  // A gesture needs a picture to happen in. A press on the panel, the header or the outliner belongs to
  // those editors - the application must not invent a band that starts outside the thing it selects in.
  if (document_ == nullptr || !viewport_image_.valid() || viewport_rect_.empty()) return false;
  // ... unless the box is armed. `B` is a modal: *anywhere* starts the rectangle, and the rectangle is
  // clipped to the picture when it is applied. That is the difference between "a drag began in the
  // viewport" and "the user asked for a rectangular selection".
  if (box_armed_) {
    if (!marquee_.begin(x, y, modifiers)) return false;
    push_modal_layer(*modal_keymap_, ModalOp::kGesture);
    return true;
  }
  if (x < viewport_rect_.x || y < viewport_rect_.y || x >= viewport_rect_.right() ||
      y >= viewport_rect_.bottom()) {
    return false;
  }
  if (!marquee_.begin(x, y, modifiers)) return false;
  push_modal_layer(*modal_keymap_, ModalOp::kGesture);
  return true;
}

void Application::pointer_move(std::int32_t x, std::int32_t y) { marquee_.move(x, y); }

GestureAnswer Application::pointer_release(std::int32_t x, std::int32_t y) {
  GestureAnswer answer = marquee_.release(x, y);
  // The armed box is one shot: the drag it armed has been applied, so the pointer is back to the tool.
  box_armed_ = false;
  // ... and the modal layer leaves with the gesture it belonged to, whoever ended it. A release with
  // nothing to end must not take somebody else's modal down - a move is cancelled and confirmed by its
  // own keys, not by a button that was already up.
  if (answer.kind != GestureKind::kNone) pop_modal_layer();
  if (answer.kind == GestureKind::kNone) return answer;
  if (answer.kind == GestureKind::kClick) {
    const std::int32_t px = answer.band.x;
    const std::int32_t py = answer.band.y;
    // What the click hit is asked once, and `found` counts it - not what the selection gained. A
    // Shift-click on a selected object removes it, and that click still found an object; a click on
    // nothing found nothing, whatever its verb.
    answer.object = object_at(px, py);
    answer.found = answer.object >= 0 ? 1u : 0u;
    switch (answer.how.op) {
      case BoxOp::kSubtract:
        subtract_pick(px, py);
        break;
      case BoxOp::kAdd:
        toggle_pick(px, py);
        break;
      case BoxOp::kReplace:
        pick(px, py);
        break;
    }
    return answer;
  }
  answer.found = box_pick(answer.band.x, answer.band.y, answer.band.right() - 1,
                          answer.band.bottom() - 1, answer.how);
  answer.object = selection();
  return answer;
}

bool Application::pointer_cancel() {
  const bool dropped = marquee_.cancel();
  if (dropped) pop_modal_layer();
  // A modal that survives the gesture it armed is a mode you cannot see and cannot leave: cancelling
  // the band ends the armed tool as well.
  box_armed_ = false;
  return dropped;
}

bool Application::focus_lost() {
  // The popup goes with the focus: a list of tools in a window that is not in front is a list nobody
  // can press, and leaving it open would `W`-shadow the other window's keys on the way back.
  const bool had_toolbar = close_toolbar();
  const bool had_band = pointer_cancel();
  const bool had_drag = camera_.has_value() && view_nav_.cancel(*camera_);
  if (had_drag) {
    view_moved_ = false;
    camera_.reset();
    viewport_key_ = 0;
  }
  return had_toolbar || had_band || had_drag;
}

bool Application::escape() { return pointer_cancel(); }

render::Camera Application::view_camera() const {
  if (camera_.has_value()) return *camera_;
  if (document_ != nullptr) return document_->camera();
  return render::Camera{};
}

void Application::view_reset() {
  camera_.reset();
  view_moved_ = false;
  // The picture is keyed on the camera, so the next frame re-renders even when the angles happen to be
  // the same numbers again - and the same numbers is exactly what a reset produces.
  viewport_key_ = 0;
}

bool Application::begin_navigation(ViewMode mode, const shell::input::Event& event) {
  if (document_ == nullptr || viewport_rect_.empty()) return false;
  const std::int32_t height = viewport_image_.valid() ? viewport_image_.height() : viewport_rect_.h;
  render::Camera start = view_camera();
  if (!view_nav_.begin(mode, start, event.x, event.y, height)) return false;
  camera_ = start;
  return true;
}

void Application::apply_select_all(SelectAction action) {
  const std::size_t count = document_ == nullptr ? 0 : document_->objects().size();
  // Selecting all is selecting all *the picture shows*: a hidden object that jumps into the selection by
  // `A` would be an object the user cannot see, cannot click away again and would move with the next `G`.
  std::size_t visible = 0;
  for (std::size_t index = 0; index < count; ++index) {
    if (!document_->objects()[index].hidden) ++visible;
  }
  const bool everything = visible != 0 && selection_.size() == visible;
  switch (action) {
    case SelectAction::kDeselect:
      clear_selection();
      return;
    case SelectAction::kSelect:
      selection_.clear();
      for (std::size_t index = 0; index < count; ++index) {
        if (document_->objects()[index].hidden) continue;
        selection_.push_back(static_cast<std::int32_t>(index));
      }
      return;
    case SelectAction::kToggle:
      // Blender's TOGGLE: the whole set flips as one, so a selection that is not complete becomes a
      // complete one. Removing object by object would need a rule for "half selected" that Blender
      // does not have.
      if (everything) {
        clear_selection();
        return;
      }
      apply_select_all(SelectAction::kSelect);
      return;
    case SelectAction::kInvert:
      for (std::size_t index = 0; index < count; ++index) {
        if (document_->objects()[index].hidden) continue;
        const auto object = static_cast<std::int32_t>(index);
        if (is_selected(object)) {
          selection_.erase(std::remove(selection_.begin(), selection_.end(), object),
                           selection_.end());
        } else {
          selection_.push_back(object);
        }
      }
      return;
  }
}

OperatorResult Application::run_operator(std::string_view name, std::string_view args,
                                          const shell::input::Event* event) {
  // The name is remembered whether the build has it or not: "a key resolved to `view3d.view_camera`
  // and there is no such thing here" is a sentence a user can act on, and it is the difference between
  // an unimplemented operator and an unbound key.
  last_operator_.assign(name);
  switch (find_operator(name)) {
    case Operator::kSelectAll: {
      SelectAction action = SelectAction::kSelect;
      if (!read_select_action(args, &action)) return OperatorResult::kUnknown;
      apply_select_all(action);
      return OperatorResult::kDone;
    }
    case Operator::kSelect:
    case Operator::kSelectBox: {
      BoxSelection how;
      if (!read_select_verb(args, &how)) return OperatorResult::kUnknown;
      // From a key (`B` -> `view3d.select_box`) the row arms the box for **one gesture**: the press
      // that follows is the band's, wherever on the window it lands. From a press the row *is* the
      // gesture, and it begins here with the verb its arguments named.
      if (event == nullptr || event->kind != shell::input::EventKind::PointerPress) {
        if (find_operator(name) != Operator::kSelectBox) return OperatorResult::kUnknown;
        box_armed_ = true;
        return OperatorResult::kDone;
      }
      begin_select_gesture(*event, how);
      return OperatorResult::kDone;
    }
    case Operator::kViewRotate:
    case Operator::kViewMove:
    case Operator::kViewZoom: {
      // A drag without an event is a script calling a modal operator: there is nothing to drag from, so
      // it refuses instead of guessing a pixel.
      if (event == nullptr) return OperatorResult::kUnknown;
      const ViewMode mode = find_operator(name) == Operator::kViewRotate ? ViewMode::kOrbit
                             : find_operator(name) == Operator::kViewMove ? ViewMode::kPan
                                                                          : ViewMode::kZoom;
      return begin_navigation(mode, *event) ? OperatorResult::kDone : OperatorResult::kUnknown;
    }
    case Operator::kViewPan: {
      // `WheelLeft`/`WheelRight` -> `view_pan(type="PANLEFT"/"PANRIGHT")`. The row already says which
      // way; the event's key says the same thing without a parser for it.
      if (event == nullptr || document_ == nullptr) return OperatorResult::kUnknown;
      const std::int32_t notches = event->key == shell::input::Key::WheelLeft   ? -1
                                   : event->key == shell::input::Key::WheelRight ? 1
                                                                                : 0;
      if (notches == 0) return OperatorResult::kUnknown;
      const std::int32_t height =
          viewport_image_.valid() ? viewport_image_.height() : viewport_rect_.h;
      render::Camera panned = view_camera();
      ViewNav::pan_notches(panned, notches, height, panned);
      camera_ = panned;
      view_moved_ = true;
      return OperatorResult::kDone;
    }
    case Operator::kViewAxis: {
      ViewAxis axis = ViewAxis::kFront;
      if (!read_view_axis(args, &axis)) return OperatorResult::kUnknown;
      if (document_ == nullptr) return OperatorResult::kUnknown;
      const ViewAngles angles = view_angles(view_camera());
      render::Camera camera = view_camera();
      view_axis(camera, axis, camera.target, angles.distance > 0.0f ? angles.distance : 1.0f);
      if (!camera.usable()) return OperatorResult::kUnknown;
      camera_ = camera;
      view_moved_ = true;
      return OperatorResult::kDone;
    }
    case Operator::kViewAll:
    case Operator::kViewSelected: {
      if (document_ == nullptr) return OperatorResult::kUnknown;
      const bool only_selected = find_operator(name) == Operator::kViewSelected && !selection_.empty();
      // An empty selection falls back to everything, which is what Blender does: `NumpadDecimal` with
      // nothing selected must not put the camera at the origin of nothing.
      geometry::Box box;
      if (only_selected) {
        for (const std::int32_t object : selection_) {
          if (object < 0 || static_cast<std::size_t>(object) >= document_->objects().size()) continue;
          for (const geometry::Vec3& position : document_->objects()[static_cast<std::size_t>(object)]
                                                  .mesh.positions) {
            box.grow(position);
          }
        }
      } else {
        box = document_->bounds();
      }
      if (box.empty) return OperatorResult::kUnknown;
      const render::Vec3 centre = (box.min + box.max) * 0.5f;
      const float radius = std::max(length(box.max - box.min) * 0.5f, 1e-4f);
      render::Camera camera = view_camera();
      const ViewAngles angles = view_angles(camera);
      const float distance = frame_distance(radius, camera.fov_y_degrees);
      if (!(distance > 0.0f)) return OperatorResult::kUnknown;
      // The direction the user is looking from is kept: framing is a zoom and a move of the target, not
      // a jump to an axis the user did not ask for.
      const render::Vec3 direction =
          angles.distance > 0.0f ? normalized(camera.eye - camera.target)
                                 : normalized(render::Vec3{1.0f, -1.0f, 0.7f});
      camera.target = centre;
      camera.eye = centre + direction * distance;
      if (!camera.usable()) return OperatorResult::kUnknown;
      camera_ = camera;
      view_moved_ = true;
      return OperatorResult::kDone;
    }
    case Operator::kHide: {
      // `H` and `Shift+H`. The row's argument is the reference's own property (`unselected`), which is
      // why one operator answers both rows - and why a missing argument is the plain row and not an
      // error. During a transform the key refuses: the move owns those vertices, and hiding an object
      // out from under it would leave a step that describes half a document.
      bool unselected = false;
      if (has_arg(args, "unselected") && !read_bool_arg(args, "unselected", &unselected)) {
        return OperatorResult::kUnknown;
      }
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!hide(unselected)) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kDuplicate: {
      // `Shift+D`, `object.duplicate_move` in the reference's `Object Mode` map. The `Alt` row beside it
      // (`object.duplicate_move_linked`) is *not* answered here on purpose: a linked duplicate shares its
      // mesh, so editing one edits the other - a promise this build cannot keep while every object owns
      // its triangles. Answering the row with an ordinary copy would be the quiet kind of lie: a key that
      // says "linked" and produces an independent object. So it stays counted until meshes can be shared.
      if (event == nullptr) return OperatorResult::kUnknown;  // no pointer to start the move from
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!duplicate_selection(*event)) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kClearLocation: {
      // `Alt+G`, `object.location_clear` in the reference's `Object Mode` map: the way back to the origin.
      // The row names no property, so the default applies - clear the *real* location. `clear_delta` is
      // the reference's other half, and this build has no delta transform: the delta is always identity,
      // so clearing it is an answer ("already clear") and not a step. The two rows beside it, `Alt+R` and
      // `Alt+S`, are not operators at all: no rotation and no scale are stored here, and a row that said
      // it cleared them would be a promise about state that does not exist.
      bool clear_delta = false;
      if (has_arg(args, "clear_delta") && !read_bool_arg(args, "clear_delta", &clear_delta)) {
        return OperatorResult::kUnknown;
      }
      if (document_ == nullptr) return OperatorResult::kUnknown;
      if (clear_delta) return OperatorResult::kDone;  // nothing to clear: the delta was never there
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!clear_location()) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kSubdivisionSet: {
      // `Ctrl+1`..`Ctrl+5`, `object.subdivision_set` in the reference's `Object Mode` map - the first
      // operation here that *adds* geometry instead of moving it, and the first operator that reads an
      // integer property out of a keymap row. Three of the reference's four properties can be answered and
      // one cannot:
      //   * `level` is the round count, 1..5. `Ctrl+0` asks for "no subdivision", which this build cannot
      //     be *told*: the level lives in the vertices, so there is no setting to set back to zero. It is
      //     refused with the key's name instead of quietly doing nothing, and `Ctrl+Z` is the way back.
      //   * `ensure_modifier` asks that the level survive as a modifier. There is no modifier stack here,
      //     so the level is applied once and is in force - which is what the row is for. The flag is read
      //     (a typo in it is a refusal) and answered by the bake itself.
      //   * `relative` asks for a level *on top of* the one the object has. There is no stored level to be
      //     relative to, so `relative:true` is refused rather than turned into an absolute one.
      int level = 0;
      bool ensure_modifier = false;
      bool relative = false;
      if (has_arg(args, "level") && !read_int_arg(args, "level", &level)) return OperatorResult::kUnknown;
      if (has_arg(args, "ensure_modifier") &&
          !read_bool_arg(args, "ensure_modifier", &ensure_modifier)) {
        return OperatorResult::kUnknown;
      }
      if (has_arg(args, "relative") && !read_bool_arg(args, "relative", &relative)) {
        return OperatorResult::kUnknown;
      }
      (void)ensure_modifier;
      if (relative) return OperatorResult::kUnknown;
      if (level < 1 || level > 5) return OperatorResult::kUnknown;
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!subdivide_selection(static_cast<std::uint32_t>(level))) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kJoin: {
      // `Ctrl+J`, `object.join` in the reference's `Object Mode` map: the second operation that makes the
      // document shorter, and the only one that keeps what the objects were made of. The active object
      // survives, the others' triangles move into it - as separate corners, because welding the touching
      // faces of two cubes is a different operation under a different name.
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!join_selection()) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kDelete: {
      // `X` and `Del`, `object.delete` in the reference's `Object Mode` map - four rows: two keys, each
      // with a `Shift` twin that asks to delete *the data* as well. In this build an object owns its
      // mesh, so there is no second user of the data to leave alone: both rows are the same operation,
      // and the flag is read (so that a typo in it is a refusal) and then honestly does nothing.
      // `confirm` is the reference's popup; there is no popup here, so `confirm:true` is refused by name
      // instead of quietly deleting without asking - the one thing a confirmation must not do.
      bool use_global = false;
      bool confirm = false;
      if (has_arg(args, "use_global") && !read_bool_arg(args, "use_global", &use_global)) {
        return OperatorResult::kUnknown;
      }
      if (has_arg(args, "confirm") && !read_bool_arg(args, "confirm", &confirm)) {
        return OperatorResult::kUnknown;
      }
      if (confirm) return OperatorResult::kUnknown;
      (void)use_global;
      // A transform owns the vertices of the objects it moves: deleting one of them mid-drag would
      // leave a step that writes into an object that is not there any more.
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!delete_selection()) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kShowHidden: {
      // `Alt+H`, `object.hide_view_clear`. With nothing hidden there is no picture to change and no
      // step to take, so the answer is a refusal that carries the operator's name - the same honesty as
      // an `H` with nothing selected: a key that does nothing has to say so.
      if (modal_ != ModalOp::kNone) return OperatorResult::kUnknown;
      if (!show_hidden()) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kRecalculateNormals: {
      // `Shift+N`. The operator is ours by name (the reference's is `mesh.normals_make_consistent` in the
      // `Mesh` keymap, which this build does not push) and narrow by promise: it derives the normals from
      // the winding instead of flipping faces. Without a selection there is nothing to recalculate, and the
      // refusal names the operator - silence would be a key that does nothing without saying so.
      if (!recalculate_normals()) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kViewCamera:
      // Through the scene's camera: the picture a file says, and the way out of a view that got lost.
      view_reset();
      return OperatorResult::kDone;
    case Operator::kToolbar:
      // `Space` opens it; pressing it again while it is open is the popup's own `Space` row (the cursor
      // tool), which this build does not have - a refusal, not a second toolbar.
      return open_toolbar() ? OperatorResult::kDone : OperatorResult::kUnknown;
    case Operator::kToolSet: {
      std::string_view id;
      if (!read_string_arg(args, "name", &id)) return OperatorResult::kUnknown;
      Tool tool = Tool::kSelectBox;
      const bool known = tool_from_name(id, &tool);
      // The popup closes either way: a row was chosen, and a list that stays open after a choice is a
      // mode. A tool this build does not have leaves the pointer where it was and says so by name.
      close_toolbar();
      if (!known || !set_tool(tool)) return OperatorResult::kUnknown;
      return OperatorResult::kDone;
    }
    case Operator::kUndo:
    case Operator::kRedo: {
      // Both exist and both ran; whether there was a step to take is the *stack's* answer, and the stack
      // is in the report (`undo`/`redo` depths, and the label of the step `Ctrl+Z` would take). An empty
      // stack is therefore not a refusal: "nothing happened" and "the thing bound to this key is not
      // built" stay two different sentences, which is the rule this whole table is built on.
      if (find_operator(name) == Operator::kUndo) {
        undo();
      } else {
        redo();
      }
      return OperatorResult::kDone;
    }
    case Operator::kRedoLast:
      // `F9` with nothing to adjust is not a refusal - the key exists and the answer is "nothing to
      // adjust", which the report carries as an empty `last_operation`. A key that answered "not
      // built" for a feature this build has would be a lie in the other direction.
      if (redo_open_) {
        close_redo_last(true);
        return OperatorResult::kDone;
      }
      open_redo_last();
      return OperatorResult::kDone;
    case Operator::kRotateNormals: {
      // `N`: whether a turn writes the normals with the vertices. Only a turn writes them - a move
      // carries the vertices and leaves every direction alone, and a scale changes lengths, not the way
      // a face points - so the row answers only where there is a turn, and refuses elsewhere instead of
      // toggling a flag nothing reads.
      if (modal_ != ModalOp::kRotate) return OperatorResult::kUnknown;
      move_.rotate_normals = !move_.rotate_normals;
      reapply_move();
      return OperatorResult::kDone;
    }
    case Operator::kPassthroughNavigate: {
      // `Alt` during a transform: navigation passes through. The row is `ANY`, so the same operator runs on
      // the press (on) and on the release (off) - the event is the argument, exactly as it is for `Shift`.
      if (modal_ != ModalOp::kTranslate && modal_ != ModalOp::kRotate && modal_ != ModalOp::kScale) {
        return OperatorResult::kUnknown;
      }
      if (event == nullptr) return OperatorResult::kUnknown;
      const bool held = event->kind == shell::input::EventKind::KeyPress;
      if (held == move_.passthrough_nav) return OperatorResult::kDone;
      move_.passthrough_nav = held;
      if (!held && view_nav_.active()) {
        // Letting go of `Alt` while a navigation drag is still running takes the drag with it, and the
        // picture it left behind becomes the new starting point: the camera moved, so the same screen
        // offset means a different world offset, and a transform that kept measuring from the old view
        // would jump the model the next time the hand twitched.
        view_nav_.end();
        bake_picture();
        viewport_key_ = 0;
      }
      return OperatorResult::kDone;
    }
    case Operator::kSnapSource: {
      // `A` and `Ctrl+A` are `ADD_SNAP`, `Alt+A` is `REMOVE_SNAP`: the point under the hand becomes a
      // source, or the nearest one goes again. A script calling this has no pointer, and guessing one
      // would place a source in a spot nobody chose. A slide does not snap - its number is a fraction of
      // an edge, and a point to snap onto would be a promise the slide cannot keep - so the row refuses
      // there instead of counting a source nothing reads.
      if (modal_ != ModalOp::kTranslate || move_.slide) return OperatorResult::kUnknown;
      if (event == nullptr) return OperatorResult::kUnknown;
      bool remove = false;
      if (has_arg(args, "action")) {
        std::string_view action;
        if (!read_string_arg(args, "action", &action)) return OperatorResult::kUnknown;
        if (action == "remove") {
          remove = true;
        } else if (action != "add") {
          return OperatorResult::kUnknown;
        }
      }
      geometry::Vec3 point;
      if (!world_under_pointer(pointer_at_.x, pointer_at_.y, &point)) return OperatorResult::kUnknown;
      if (!remove) {
        if (snap_sources_.size() >= kSnapSources) return OperatorResult::kUnknown;
        snap_sources_.push_back(point);
      } else {
        // The *nearest* source goes, not the last one: "take that one away" points at something.
        if (snap_sources_.empty()) return OperatorResult::kUnknown;
        std::size_t nearest = 0;
        float best = geometry::length(snap_sources_[0] - point);
        for (std::size_t index = 1; index < snap_sources_.size(); ++index) {
          const float distance = geometry::length(snap_sources_[index] - point);
          if (distance < best) {
            best = distance;
            nearest = index;
          }
        }
        snap_sources_.erase(snap_sources_.begin() + static_cast<std::ptrdiff_t>(nearest));
      }
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kSnapSourceEdit: {
      // `B`: the point a snap lands on a source is the pivot by default and the selection's nearest
      // vertex while this is on. Fixed at the press, so the point does not wander with the hand. Not
      // during a slide, for the same reason as `A`: a slide's corner is the one the hand names, and a
      // second one to snap with would be two answers to one question.
      if (modal_ != ModalOp::kTranslate || move_.slide) return OperatorResult::kUnknown;
      if (move_.source_vertex >= 0) {
        move_.source_vertex = -1;
        reapply_derived();
        return OperatorResult::kDone;
      }
      geometry::Vec3 point;
      if (!world_under_pointer(pointer_at_.x, pointer_at_.y, &point)) return OperatorResult::kUnknown;
      std::int32_t index = 0;
      std::int32_t nearest = -1;
      float best = 0.0f;
      for (const std::vector<geometry::Vec3>& originals : move_.originals) {
        for (const geometry::Vec3& vertex : originals) {
          const float distance = geometry::length(vertex - point);
          if (nearest < 0 || distance < best) {
            best = distance;
            nearest = index;
          }
          ++index;
        }
      }
      if (nearest < 0) return OperatorResult::kUnknown;
      move_.source_vertex = nearest;
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kAutoConstrain: {
      // `MouseMiddle` and `Shift+MouseMiddle`: `ANY` rows, so the event kind is the state of the key -
      // the same shape as the precision rows. The key that arrived *is* the argument; the `plane` flag
      // is the only thing a press has to carry.
      if (event == nullptr) return OperatorResult::kUnknown;
      bool plane = false;
      if (has_arg(args, "plane") && !read_bool_arg(args, "plane", &plane)) return OperatorResult::kUnknown;
      // A turn has its axis already (the view direction, or the ball's own) and a scale has its mask;
      // the automatic constraint is a statement about a *travel*, so it answers where there is one. A
      // slide's axis is the edge the corner walks along - a button that names an axis has nothing to add
      // to a direction that is already given, so the row refuses instead of reporting a state nobody reads.
      if (modal_ != ModalOp::kTranslate || move_.slide) return OperatorResult::kUnknown;
      bool held = false;
      // A mouse button presses and releases as a *pointer* event and a key as a key event; the state is
      // the same question either way, which is what `ANY` in the reference means.
      if (event->kind == shell::input::EventKind::KeyPress ||
          event->kind == shell::input::EventKind::KeyRepeat ||
          event->kind == shell::input::EventKind::PointerPress) {
        held = true;
      } else if (event->kind == shell::input::EventKind::KeyRelease ||
                 event->kind == shell::input::EventKind::PointerRelease) {
        held = false;
      } else {
        return OperatorResult::kUnknown;
      }
      // A repeat of a held button is the same state and must not re-derive: a hand that does not move
      // does not keep sending the selection to where it stands.
      if (held == autoconstrain_ && plane == autoconstrain_plane_) return OperatorResult::kDone;
      autoconstrain_ = held;
      autoconstrain_plane_ = plane;
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kConstraintOff: {
      // `C`: a constraint is a mask, and this row takes the mask away - the explicit one and the
      // automatic one together, because the user asking for "free" does not care which bound them.
      if (modal_ != ModalOp::kTranslate && modal_ != ModalOp::kRotate &&
          modal_ != ModalOp::kScale) {
        return OperatorResult::kUnknown;
      }
      if (move_.constraint == TransformAxis::kNone && !autoconstrain_) {
        return OperatorResult::kDone;
      }
      move_.constraint = TransformAxis::kNone;
      autoconstrain_ = false;
      autoconstrain_plane_ = false;
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kTransformAxis: {
      TransformAxis axis = TransformAxis::kNone;
      if (!read_transform_axis(args, &axis)) return OperatorResult::kUnknown;
      // The key ran; whether there is a transform to constrain is the *state's* answer, and the report
      // carries it (`constraint`). Outside a move, `X` belongs to whichever keymap claims it - in Blender
      // that is `object.delete` in `Object Mode`, and here it is whatever `Object Mode` says, not this.
      if (modal_ == ModalOp::kTranslate) {
        // Blender's toggle: the same axis again releases the constraint, a different one replaces it.
        move_.constraint = move_.constraint == axis ? TransformAxis::kNone : axis;
        // Recomputed from the pointer rather than from the offset: the constraint changes which components
        // the *pointer* may write, so the answer has to be a fresh `offset_for`, not the old vector cut
        // down to size - otherwise a move along X that was dragged diagonally would remember the
        // diagonal and lose it on `X` again.
        if (pointer_seen_) {
          move_pointer(pointer_at_.x, pointer_at_.y);
        } else {
          move_.offset = geometry::Vec3{};
        }
        return OperatorResult::kDone;
      }
      if (modal_ == ModalOp::kRotate) {
        // For a turn the axis is the whole constraint: the angle stays, the axis it is measured about
        // changes, so the picture is rebuilt from the originals with the new axis. `X` twice is free
        // again, exactly as in the move.
        move_.constraint = move_.constraint == axis ? TransformAxis::kNone : axis;
        reapply_move();
        return OperatorResult::kDone;
      }
      if (modal_ == ModalOp::kScale) {
        // For a scale the mask *is* the answer: `X` scales one component, `Shift+X` the plane's two, and
        // the factor stays - it is a ratio of distances and does not depend on which components are
        // allowed to follow it.
        move_.constraint = move_.constraint == axis ? TransformAxis::kNone : axis;
        reapply_move();
        return OperatorResult::kDone;
      }
      if (modal_ == ModalOp::kRedoLast) {
        last_op_.constraint = last_op_.constraint == axis ? TransformAxis::kNone : axis;
        // The same rule as in the move: the number is re-derived from the pointer rather than cut down
        // from the old one, so a diagonal adjustment narrowed to one axis and released again finds its
        // diagonal back. For a turn the axis and for a scale the mask only decide *how* the same numbers
        // are applied, so re-applying them is the whole answer.
        if (pointer_seen_) {
          adjust_last_operation();
        } else {
          if (last_op_.kind == TransformKind::kTranslate) {
            last_op_.offset = masked(last_op_.offset, last_op_.constraint);
            move_.offset = last_op_.offset;
          }
          apply_last_operation();
          refresh_redo_rows();
        }
        return OperatorResult::kDone;
      }
      return OperatorResult::kDone;
    }
    case Operator::kPrecision: {
      // The rows are `ANY` on `LeftShift`/`RightShift`: the reference names the state of the key, so the
      // event kind is the answer. Press (and an auto-repeat, which is still a held key) turns fine
      // control on, release turns it off. A script calling this has no finger on a key, and guessing
      // "on" would leave the next drag ten times slower for a reason nobody can see - a refusal.
      if (event == nullptr) return OperatorResult::kUnknown;
      bool held = false;
      if (event->kind == shell::input::EventKind::KeyPress ||
          event->kind == shell::input::EventKind::KeyRepeat) {
        held = true;
      } else if (event->kind == shell::input::EventKind::KeyRelease) {
        held = false;
      } else {
        return OperatorResult::kUnknown;
      }
      // An auto-repeat of a key that is already down is the same state and must not re-derive anything:
      // the offset it would produce is the offset that is already there, and a finger held still does
      // not keep re-sending the object to where it stands.
      if (held == precision_) return OperatorResult::kDone;
      precision_ = held;
      // The offset is derived from the pointer, not accumulated from it, so the new factor also applies
      // to the travel that already happened: the object jumps to a tenth the instant `Shift` goes down,
      // and back to the full travel the instant it comes up. That is the reference's behaviour, and it
      // is what makes "wrong, straighten it out" possible without letting go of the mouse.
      // Both a move and a turn are derived numbers, so the new factor is simply re-applied: the model
      // jumps to a tenth of the travel - or of the turn - and back. `Shift` divides the change in the
      // panel exactly as in the transform, because it is the same derivation.
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kTransformSwitch: {
      std::string_view mode;
      if (!read_string_arg(args, "mode", &mode)) return OperatorResult::kUnknown;
      const ModalOp target = mode == "translate" ? ModalOp::kTranslate
                             : mode == "rotate"  ? ModalOp::kRotate
                             : mode == "resize"  ? ModalOp::kScale
                                                 : ModalOp::kNone;
      // A mode this build does not have is a refusal with the operator's name, not a silent no-op -
      // and so is a switch with nothing in flight, because there is no transform to hand over.
      if (target == ModalOp::kNone) return OperatorResult::kUnknown;
      if (switch_transform(target)) return OperatorResult::kDone;
      // A panel is not a transform, so there is nothing to hand over - but `G` while the panel is open
      // has always started a move, and it still does: the panel closes keeping its numbers and the
      // transform begins where the pointer stands. The row is now in the modal map, so this operator
      // has to answer what `Object Mode` used to.
      if (modal_ == ModalOp::kRedoLast && event != nullptr) {
        const shell::input::Event anchor = *event;
        return begin_move(anchor, target) ? OperatorResult::kDone : OperatorResult::kUnknown;
      }
      return OperatorResult::kUnknown;
    }
    case Operator::kSnap: {
      // `SNAP_INV_ON`/`SNAP_INV_OFF`: the state of a key, and the state *inverts* the setting. A script
      // that calls this with no event has no finger on a key, and guessing "held" would leave snapping
      // on for a reason nobody can see - the same refusal the precision key makes.
      if (event == nullptr) return OperatorResult::kUnknown;
      bool held = false;
      if (event->kind == shell::input::EventKind::KeyPress ||
          event->kind == shell::input::EventKind::KeyRepeat) {
        held = true;
      } else if (event->kind == shell::input::EventKind::KeyRelease) {
        held = false;
      } else {
        return OperatorResult::kUnknown;
      }
      if (held == snap_inverted_) return OperatorResult::kDone;
      snap_inverted_ = held;
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kSnapToggle: {
      // `Shift+Tab`: the setting, not the key. It outlives the operation in flight, which is why the
      // state lives beside the tool settings and not on the move.
      snap_enabled_ = !snap_enabled_;
      reapply_derived();
      return OperatorResult::kDone;
    }
    case Operator::kFalloff: {
      FalloffStep step = FalloffStep::kNone;
      if (!read_falloff_step(args, &step)) return OperatorResult::kUnknown;
      // The eight rows only exist in the transform's own keymap, so the honest order is: the move in
      // flight, then the step the panel adjusts, then the tool setting the next move will read. All
      // three are "the size of the falloff", seen from three sides.
      const float factor = step == FalloffStep::kUp ? 1.1f : 1.0f / 1.1f;
      if (modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale) {
        // A falloff is a falloff whichever transformation it shapes: turning the neighbours by a weight
        // and scaling them by one both read the same radius.
        move_.falloff = clamp_falloff(move_.falloff * factor);
        reapply_move();
        return OperatorResult::kDone;
      }
      if (modal_ == ModalOp::kRedoLast && last_op_.proportional) {
        last_op_.falloff = clamp_falloff(last_op_.falloff * factor);
        apply_last_operation();
        refresh_redo_rows();
        viewport_key_ = 0;
        return OperatorResult::kDone;
      }
      proportional_size_ = clamp_falloff(proportional_size_ * factor);
      return OperatorResult::kDone;
    }
    case Operator::kContextToggle: {
      // `wm.context_toggle` is the reference's own operator for flipping a boolean somewhere in the
      // context, and the row this build answers is `O` in `Object Mode`:
      // `tool_settings.use_proportional_edit_objects`. Any other path reaches the operator and stops
      // there, with the operator's name in the report - the key was answered, the property was not.
      std::string_view path;
      if (!read_string_arg(args, "data_path", &path)) return OperatorResult::kUnknown;
      if (path == "tool_settings.use_proportional_edit_objects") {
        proportional_edit_ = !proportional_edit_;
        return OperatorResult::kDone;
      }
      return OperatorResult::kUnknown;
    }
    case Operator::kTranslate:
      // A script that calls this has no pointer to start from, and guessing one would move the selection
      // by a number nobody asked for. A *key* has one: the mouse is wherever it already is.
      if (event == nullptr) return OperatorResult::kUnknown;
      return begin_move(*event, ModalOp::kTranslate) ? OperatorResult::kDone : OperatorResult::kUnknown;
    case Operator::kRotate:
      // The same rule and the same keymap, `R` instead of `G`. What the pointer *writes* differs, not
      // what the hand does: the map's verbs, axes and precision apply to a turn as they do to a move.
      if (event == nullptr) return OperatorResult::kUnknown;
      return begin_move(*event, ModalOp::kRotate) ? OperatorResult::kDone : OperatorResult::kUnknown;
    case Operator::kScale:
      // `S` is `transform.resize`, the third of the three transformations the transform tool owns.
      if (event == nullptr) return OperatorResult::kUnknown;
      return begin_move(*event, ModalOp::kScale) ? OperatorResult::kDone : OperatorResult::kUnknown;
    case Operator::kGestureConfirm: {
      // `APPLY` belongs to whichever modal is open: the move keeps the picture it has dragged into
      // place, a band applies where it stands.
      if (modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate ||
          modal_ == ModalOp::kScale) {
        end_move(true);
        return OperatorResult::kDone;
      }
      // `APPLY` while the panel is open keeps the numbers the pointer made.
      if (modal_ == ModalOp::kRedoLast) {
        close_redo_last(true);
        return OperatorResult::kDone;
      }
      // `APPLY` while a band is open: the same verb as letting go of the button, applied where the
      // pointer stands. With nothing in flight it is a modal entry with no modal - it ran, and there was
      // nothing to confirm, which is an answer and not a refusal.
      if (!marquee_.active()) return OperatorResult::kDone;
      confirmed_ = pointer_release(marquee_.pointer_x(), marquee_.pointer_y());
      has_confirmed_ = true;
      return OperatorResult::kDone;
    }
    case Operator::kGestureCancel: {
      const bool had_toolbar = close_toolbar();
      // `CANCEL` first for a move: it puts the vertices back where they were before anything else has a
      // chance to end a gesture that is not the one being cancelled.
      const bool had_move = end_move(false);
      const bool had_panel = close_redo_last(false);
      const bool had_band = pointer_cancel();
      const bool had_drag = camera_.has_value() && view_nav_.cancel(*camera_);
      if (had_drag) {
        view_moved_ = false;
        camera_.reset();
        viewport_key_ = 0;
      }
      return (had_toolbar || had_move || had_panel || had_band || had_drag)
                 ? OperatorResult::kCancelled
                 : OperatorResult::kDone;
    }
    case Operator::kNone:
    case Operator::kCount:
      break;
  }
  return OperatorResult::kUnknown;
}

void Application::key_event(const shell::input::Event& event, InputOutcome* outcome,
                            bool past_transform) {
  using shell::input::EventKind;
  using shell::input::MatchKind;
  // `keys` counts *keyboard* events, not everything a keymap resolved: a press that a tool's row turned
  // into a gesture is a press, and the gesture counts are what a report says about it.
  if (event.kind == EventKind::KeyPress || event.kind == EventKind::KeyRelease ||
      event.kind == EventKind::KeyRepeat) {
    ++outcome->keys;
  }
  if (keymaps_.size() == 0) return;  // no stack (`open` never ran or it failed): nothing can match
  // `past_transform`: for this one event the transform's own map steps aside. It is the map in front, and
  // the middle button in it is `AUTOCONSTRAIN` - which is the right answer for a plain `MMB` and the wrong
  // one for `Alt+MMB`, where the row `PASSTHROUGH_NAVIGATE` says the button belongs to the view. Disabling
  // the layer (instead of removing it) keeps the "a disabled binding blocks" rule intact for everybody else.
  std::int32_t transform_layer = -1;
  if (past_transform) {
    for (std::uint32_t index = 0; index < keymaps_.size(); ++index) {
      if (keymaps_.at(index).name() == "Sculper Transform") {
        transform_layer = static_cast<std::int32_t>(index);
        break;
      }
    }
    if (transform_layer >= 0) keymaps_.set_enabled(static_cast<std::uint32_t>(transform_layer), false);
  }
  const shell::input::Match match = keymaps_.resolve(event);
  if (transform_layer >= 0) keymaps_.set_enabled(static_cast<std::uint32_t>(transform_layer), true);
  switch (match.kind) {
    case MatchKind::Invoked: {
      last_keymap_.assign(match.keymap);
      const OperatorResult result = run_operator(match.op, match.args, &event);
      if (result == OperatorResult::kUnknown) {
        ++outcome->refused;
        return;
      }
      ++outcome->operators;
      if (result == OperatorResult::kCancelled) ++outcome->cancelled;
      // A modal `APPLY` ended a gesture, so it is counted the way the release that ends one is: one
      // band or one click, and the objects it found.
      if (has_confirmed_) {
        if (confirmed_.kind == GestureKind::kClick) ++outcome->clicks;
        if (confirmed_.kind == GestureKind::kBand) ++outcome->bands;
        outcome->found += confirmed_.found;
        has_confirmed_ = false;
      }
      return;
    }
    case MatchKind::Swallowed:
      ++outcome->swallowed;
      return;
    case MatchKind::None:
    case MatchKind::Text:
      return;
  }
}

InputOutcome Application::handle(const shell::input::Event& event) {
  using shell::input::EventKind;
  using shell::input::Key;
  using shell::input::kAlt;
  using shell::input::kShift;

  InputOutcome outcome;
  ++outcome.received;
  // The modifiers travel with the event, not with the gesture: `PointerPress` carries the state of the
  // keyboard at the instant the button went down, which is exactly the value `pointer_press` wants.
  PointerModifiers modifiers;
  modifiers.shift = (event.mods & kShift) != 0;
  modifiers.alt = (event.mods & kAlt) != 0;

  if (event.kind == EventKind::PointerPress || event.kind == EventKind::PointerMove ||
      event.kind == EventKind::PointerRelease) {
    pointer_at_ = shell::Point{event.x, event.y};
    pointer_seen_ = true;
  }

  const bool transform_open = modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate ||
                              modal_ == ModalOp::kScale;
  // `PASSTHROUGH_NAVIGATE` (`Alt` held during a transform): the middle button and the wheel stop being the
  // transform's and become the view's. The `Alt` bit is taken off the event before it is asked, because
  // `Alt+MMB` in the 3D view is the axis-picking *jump* (`view3d.view_axis`) and not a drag; "let
  // navigation through" has to mean the rows a hand without modifiers would hit - orbit, pan and zoom.
  // The left and right buttons never pass through: they are the tool's and the verb's, and a transform in
  // flight must not turn into a selection because a finger rested on `Alt`.
  const bool pointer_passthrough =
      event.kind == EventKind::PointerPress || event.kind == EventKind::PointerRelease;
  const bool passthrough = transform_open && move_.passthrough_nav &&
                           ((pointer_passthrough && event.key == Key::MouseMiddle) ||
                            event.kind == EventKind::Wheel);
  const auto route = [&](const shell::input::Event& what) {
    shell::input::Event passed = what;
    if (passthrough) passed.mods = passed.mods & ~kAlt;
    key_event(passed, &outcome, passthrough);
  };

  switch (event.kind) {
    case EventKind::PointerPress: {
      // **The button is a key**, all of them. The left button is the *tool's*: whichever tool is active
      // has its keymap at the front of the stack, and that keymap's `MouseLeft` row (`view3d.select` for
      // Tweak, `view3d.select_box` for the box) is what turns a press into a gesture. The middle button
      // is the editor's (`MMB -> view3d.rotate`). There is no `if (key != MouseLeft)` left, and that is
      // the point of the tool stack.
      route(event);
      if (outcome.operators != 0 || outcome.refused != 0 || outcome.swallowed != 0) return outcome;
      // A press the view was given (`Alt` + middle) has had its answer: asking again as a drag would let
      // the axis-picking row (`Alt+MMB` is `CLICK_DRAG`) turn a navigation into a jump.
      if (passthrough) return outcome;
      // A press that no `PRESS`/`ANY` row claims is still the instant a *drag* starts: both tool
      // keymaps bind the left button as `CLICK_DRAG`, because only the release knows whether the press
      // was a click. Asking again with `Gesture::Drag` is the second question a press can answer - and
      // it is only asked when the first answer was silence, so a row that wanted the plain press still
      // wins.
      shell::input::Event dragged = event;
      dragged.gesture = shell::input::Gesture::Drag;
      key_event(dragged, &outcome);
      if (outcome.operators != 0 || outcome.refused != 0 || outcome.swallowed != 0) return outcome;
      break;
    }
    case EventKind::PointerMove:
      if (view_nav_.active()) {
        // A navigation the hand is dragging owns the pointer - also while a transform is open, which is
        // the whole point of `PASSTHROUGH_NAVIGATE`: the camera follows the button, the transform's numbers
        // wait where they were.
        view_nav_.move(event.x, event.y, *camera_);
        view_moved_ = view_moved_ || view_nav_.moved();
        return outcome;
      }
      if (modal_ == ModalOp::kRedoLast) {
        // The panel's numbers follow the pointer, exactly as the number buttons in Blender's panel do:
        // the step's number is the one it had plus what the hand has done since the panel opened.
        // Absolute, so `Esc` can return to the value it started from to the last bit.
        adjust_last_operation();
        return outcome;
      }
      if (modal_ == ModalOp::kTranslate) {
        // The move's pointer stream is the move's: a band cannot start under it, and the picture follows
        // because `move_pointer` bumps the scene's revision.
        move_pointer(event.x, event.y);
        return outcome;
      }
      if (modal_ == ModalOp::kRotate) {
        rotate_pointer(event.x, event.y);
        return outcome;
      }
      if (modal_ == ModalOp::kScale) {
        scale_pointer(event.x, event.y);
        return outcome;
      }
      pointer_move(event.x, event.y);
      return outcome;
    case EventKind::PointerRelease: {
      if (modal_ == ModalOp::kRedoLast) return outcome;
      if (transform_open) {
        if (view_nav_.active()) {
          // The release of a navigation `Alt` let through: the drag ends, the camera keeps what it did, and
          // the picture becomes the transform's new starting point (the transform itself is not over - the
          // hand never let go of it).
          const bool nav_moved = view_nav_.moved();
          view_nav_.end();
          view_moved_ = view_moved_ || nav_moved;
          bake_picture();
          viewport_key_ = 0;
          return outcome;
        }
        // The button that started the move is not what ends it: `Enter`/`LMB` confirm and `Esc` cancels,
        // and this release has nothing to do with either. It is understood, not unhandled.
        //
        // ... but a *key state* may be a button: `MouseMiddle` is `AUTOCONSTRAIN` while it is held, and a
        // held button whose release nobody hears is a constraint that never goes away. So the modal map
        // is asked first, and only a release it does not claim is the understood non-event it was.
        route(event);
        if (outcome.operators != 0 || outcome.refused != 0 || outcome.swallowed != 0) {
          return outcome;
        }
        return outcome;
      }
      if (view_nav_.active()) {
        // The release ends the drag whoever it belongs to: a grab that waits for its own button while
        // the user has already let go is a view that keeps turning.
        view_nav_.end();
        return outcome;
      }
      // Either button: the left one is the tool's and the right one is `view3d.select` in `3D View`,
      // and each of them can have started the gesture this release ends.
      if (event.key != Key::MouseLeft && event.key != Key::MouseRight) break;
      const GestureAnswer answer = pointer_release(event.x, event.y);
      if (answer.kind == GestureKind::kClick) ++outcome.clicks;
      if (answer.kind == GestureKind::kBand) ++outcome.bands;
      outcome.found += answer.found;
      return outcome;
    }
    case EventKind::KeyPress:
    case EventKind::KeyRelease:
    case EventKind::KeyRepeat:
      // A key is **data**. This switch used to special-case Escape and count everything else; now the
      // keymap stack answers which operator a key means - our own layer first, then the reference's -
      // and `run_operator` answers whether this build has it. What no keymap names stays `unhandled`,
      // which is now a much smaller number and a much more interesting one.
      key_event(event, &outcome);
      if (outcome.keys != 0 && (outcome.operators != 0 || outcome.refused != 0 ||
                                outcome.swallowed != 0)) {
        return outcome;
      }
      break;
    case EventKind::Wheel:
      // The wheel is data too. Blender's factory keymaps bind only the *horizontal* wheel in the 3D view
      // (`WheelLeft/Right -> view3d.view_pan`); WheelUp/Down are unbound there, which is why this build
      // does not zoom with the wheel - it would be a row we invented, next to three we did not.
      route(event);
      if (outcome.operators != 0 || outcome.refused != 0 || outcome.swallowed != 0) return outcome;
      break;
    case EventKind::Text:
      break;
  }
  ++outcome.unhandled;
  return outcome;
}

InputOutcome Application::drain(shell::input::EventQueue& queue) {
  InputOutcome total;
  shell::input::Event event;
  // A queue that keeps growing while it is drained is a producer that outruns the frame; `pop`
  // returning false is the only exit, because "drain up to N events" is a number a caller can get
  // wrong and an empty queue is not.
  while (queue.pop(&event)) total += handle(event);
  return total;
}

bool Application::select(std::int32_t object, bool add, std::string* error) {
  if (document_ == nullptr) {
    if (error != nullptr) *error = "there is no scene to select from";
    return false;
  }
  if (object < 0 || static_cast<std::size_t>(object) >= document_->objects().size()) {
    if (error != nullptr) {
      *error = "object " + std::to_string(object) + " is not in the scene, which has " +
               std::to_string(document_->objects().size());
    }
    return false;
  }
  if (document_->objects()[static_cast<std::size_t>(object)].hidden) {
    // A hidden object is not selectable - by index as little as by click: the picture does not show it,
    // and a selection the user cannot see is a `G` that moves something invisible.
    if (error != nullptr) {
      *error = "object " + std::to_string(object) + " is hidden - `Alt+H` shows it again";
    }
    return false;
  }
  if (!add) clear_selection();
  if (!is_selected(object)) selection_.push_back(object);
  return true;
}

void Application::clear_selection() { selection_.clear(); }

bool Application::is_selected(std::int32_t object) const {
  if (object < 0) return false;
  for (std::int32_t selected : selection_) {
    if (selected == object) return true;
  }
  return false;
}

FrameReport Application::render() {
  FrameReport report;
  if (!is_open()) return report;

  // The picture first, and before the list: the viewport pass decides from it whether to paint the
  // region's ground. It is then blitted between the frame's two passes - over the viewport's panel,
  // under its overlay - so the header, the gizmo and the cursor end up on top of the model.
  const bool has_picture = render_viewport_image();

  // A band is a frame's business: it is counted where it is drawn, and a frame that drew none must not
  // report one from the frame before.
  marquee_edges_ = 0;
  toolbar_drawn_ = false;
  toolbar_listed_ = 0;
  redo_drawn_ = false;
  redo_listed_ = 0;
  compose_display_list();

  damage_.clear();
  damage_.add_full(surface_.bounds());

  plan_.reset();
  sculper::shell::build(list_, damage_, surface_.bounds(), plan_);

  // Pass one: the window. Panel, chrome, the other two editors - everything that is not the model.
  sculper::shell::PaintSink sink(surface_, background_, glyph_page(), glyph_page_stride());
  sculper::shell::submit(plan_, surface_.bounds(), true, sink);
  const sculper::shell::PaintStats paint = sink.stats();

  // Between the passes: the picture. A blit and not a quad, because the one thing the display list
  // cannot carry is a texture that was rendered this frame. It lands over the viewport's panel and
  // under its overlay, which is the whole reason the frame is submitted twice.
  const std::size_t image_pixels =
      has_picture ? surface_.blit(viewport_image_, viewport_rect_, surface_.bounds()) : 0;

  // Pass two: the viewport's overlay. No clear - it would wipe pass one - so the sink only paints.
  sculper::shell::PaintStats over{};
  if (overlay_.size() > 0) {
    plan_.reset();
    sculper::shell::build(overlay_, damage_, surface_.bounds(), plan_);
    sculper::shell::PaintSink overlay_sink(surface_, background_, glyph_page(), glyph_page_stride());
    sculper::shell::submit(plan_, surface_.bounds(), false, overlay_sink);
    over = overlay_sink.stats();
  }

  report.frame = frame_index_;
  report.items = list_.size() + overlay_.size();
  report.items_dropped = list_.dropped() + overlay_.dropped();
  report.batches = paint.batches + over.batches;
  report.quads = paint.quads + over.quads;
  report.quads_refused = paint.refused + over.refused;
  report.pixels = paint.pixels + over.pixels;
  report.damage_permille = damage_.coverage_permille(surface_.bounds());
  report.hash = surface_.hash();
  report.areas = layout_.size();
  report.glyphs = paint.atlas_quads + over.atlas_quads;
  report.viewport_triangles = has_picture ? viewport_stats_.triangles : 0;
  report.viewport_pixels = has_picture ? viewport_stats_.pixels : 0;
  report.viewport_blit_pixels = image_pixels;
  report.viewport_rendered = has_picture && viewport_rendered_;
  report.viewport_hash = has_picture ? viewport_image_.hash() : 0;
  report.viewport_handles = has_picture ? viewport_handles_ : 0;
  report.viewport_handles_selected = has_picture ? viewport_handles_selected_ : 0;
  report.viewport_outline =
      has_picture ? static_cast<std::uint32_t>(viewport_stats_.outline) : 0u;
  // A selection that no longer exists is not a selection: a scene that was reset while objects were
  // selected must not leave indices pointing past the end of the list.
  const std::size_t objects = document_ == nullptr ? 0u : document_->objects().size();
  std::vector<std::int32_t> alive;
  alive.reserve(selection_.size());
  for (std::int32_t selected : selection_) {
    if (selected >= 0 && static_cast<std::size_t>(selected) < objects) alive.push_back(selected);
  }
  selection_.swap(alive);
  report.selection = selection();
  report.selection_count = selection_count();
  report.marquee = marquee_.active();
  report.marquee_edges = marquee_edges_;
  report.toolbar = toolbar_drawn_;
  report.toolbar_rows = toolbar_listed_;
  report.redo_panel = redo_drawn_;
  report.redo_rows = redo_listed_;

  last_ = report;
  ++frame_index_;
  return report;
}

bool Application::write_ppm(const std::string& path, std::string* error) const {
  return surface_.write_ppm(path, error);
}

bool Application::write_png(const std::string& path, std::string* error) const {
  return surface_.write_png(path, error);
}

}  // namespace sculper::app
