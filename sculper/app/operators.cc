// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The operator table, and the scanner for the one argument shape the keymap generator emits. The header
// says why this exists; this file is a table and thirty lines of string handling.

#include "operators.h"

namespace sculper::app {

namespace {

// Order is alphabetical, which is the order a dump prints and the order a test can rely on. Any new
// operator goes here *and* into the `switch` in `Application::run_operator`, which does not compile
// when it misses one - the enum has no default in that switch on purpose.
constexpr OperatorEntry kOperators[] = {
    {"ed.redo", Operator::kRedo},
    {"ed.undo", Operator::kUndo},
    {"object.join", Operator::kJoin},
    {"object.location_clear", Operator::kClearLocation},
    {"object.subdivision_set", Operator::kSubdivisionSet},
    {"object.select_all", Operator::kSelectAll},
    {"screen.redo_last", Operator::kRedoLast},
    {"sculper.autoconstrain", Operator::kAutoConstrain},
    {"sculper.constraint_off", Operator::kConstraintOff},
    {"sculper.falloff", Operator::kFalloff},
    {"sculper.gesture_cancel", Operator::kGestureCancel},
    {"sculper.gesture_confirm", Operator::kGestureConfirm},
    {"sculper.precision", Operator::kPrecision},
    {"sculper.snap", Operator::kSnap},
    {"object.duplicate_move", Operator::kDuplicate},
    {"object.delete", Operator::kDelete},
    {"object.hide_view_clear", Operator::kShowHidden},
    {"object.hide_view_set", Operator::kHide},
    {"sculper.recalculate_normals", Operator::kRecalculateNormals},
    {"sculper.rotate_normals", Operator::kRotateNormals},
    {"sculper.passthrough_navigate", Operator::kPassthroughNavigate},
    {"sculper.snap_source", Operator::kSnapSource},
    {"sculper.snap_source_edit", Operator::kSnapSourceEdit},
    {"sculper.snap_toggle", Operator::kSnapToggle},
    {"sculper.transform_axis", Operator::kTransformAxis},
    {"sculper.transform_switch", Operator::kTransformSwitch},
    {"transform.resize", Operator::kScale},
    {"transform.rotate", Operator::kRotate},
    {"transform.translate", Operator::kTranslate},
    {"view3d.move", Operator::kViewMove},
    {"view3d.rotate", Operator::kViewRotate},
    {"view3d.select", Operator::kSelect},
    {"view3d.select_box", Operator::kSelectBox},
    {"view3d.view_all", Operator::kViewAll},
    {"view3d.view_axis", Operator::kViewAxis},
    {"view3d.view_camera", Operator::kViewCamera},
    {"view3d.view_pan", Operator::kViewPan},
    {"view3d.view_selected", Operator::kViewSelected},
    {"view3d.zoom", Operator::kViewZoom},
    {"wm.context_toggle", Operator::kContextToggle},
    {"wm.tool_set_by_id", Operator::kToolSet},
    {"wm.toolbar", Operator::kToolbar},
};

constexpr std::uint32_t kOperatorCount = sizeof(kOperators) / sizeof(kOperators[0]);

/// The quoted string starting at `from`, which must be `"`. Writes the contents into `out` when it fits
/// and returns the index just past the closing quote, or `npos`.
std::size_t read_quoted(std::string_view text, std::size_t from, std::string_view* out) {
  if (from >= text.size() || text[from] != '"') return std::string_view::npos;
  const std::size_t close = text.find('"', from + 1);
  if (close == std::string_view::npos) return std::string_view::npos;
  if (out != nullptr) *out = text.substr(from + 1, close - from - 1);
  return close + 1;
}

}  // namespace

const OperatorEntry* operator_table() { return kOperators; }

std::uint32_t operator_count() { return kOperatorCount; }

Operator find_operator(std::string_view name) {
  for (const OperatorEntry& entry : kOperators) {
    if (entry.name == name) return entry.op;
  }
  return Operator::kNone;
}

const char* operator_name(Operator op) {
  for (const OperatorEntry& entry : kOperators) {
    if (entry.op == op) return entry.name.data();
  }
  return "";
}

bool read_select_action(std::string_view args, SelectAction* out) {
  if (out == nullptr) return false;
  // The shape is `[["action","VALUE"]]` - or the same pair among others, which the reference uses for
  // `view3d.select`. Find the key, then the value; anything else is not this shape.
  const std::size_t key = args.find("\"action\"");
  if (key == std::string_view::npos) return false;
  std::string_view value;
  // Skip `"action"`, the comma, and any spaces the generator might one day emit.
  std::size_t cursor = key + std::string_view("\"action\"").size();
  while (cursor < args.size() && (args[cursor] == ',' || args[cursor] == ' ')) ++cursor;
  cursor = read_quoted(args, cursor, &value);
  if (cursor == std::string_view::npos) return false;
  if (value == "SELECT") {
    *out = SelectAction::kSelect;
    return true;
  }
  if (value == "DESELECT") {
    *out = SelectAction::kDeselect;
    return true;
  }
  if (value == "TOGGLE") {
    *out = SelectAction::kToggle;
    return true;
  }
  if (value == "INVERT") {
    *out = SelectAction::kInvert;
    return true;
  }
  return false;
}

bool read_transform_axis(std::string_view args, TransformAxis* out) {
  if (out == nullptr) return false;
  std::string_view axis;
  if (!read_string_arg(args, "axis", &axis)) return false;
  bool plane = false;
  if (has_arg(args, "plane") && !read_bool_arg(args, "plane", &plane)) return false;
  if (axis == "X") {
    *out = plane ? TransformAxis::kPlaneX : TransformAxis::kX;
    return true;
  }
  if (axis == "Y") {
    *out = plane ? TransformAxis::kPlaneY : TransformAxis::kY;
    return true;
  }
  if (axis == "Z") {
    *out = plane ? TransformAxis::kPlaneZ : TransformAxis::kZ;
    return true;
  }
  return false;
}

bool read_falloff_step(std::string_view args, FalloffStep* out) {
  if (out == nullptr) return false;
  std::string_view step;
  if (!read_string_arg(args, "step", &step)) return false;
  if (step == "UP") {
    *out = FalloffStep::kUp;
    return true;
  }
  if (step == "DOWN") {
    *out = FalloffStep::kDown;
    return true;
  }
  return false;
}

bool read_view_axis(std::string_view args, ViewAxis* out) {
  if (out == nullptr) return false;
  const std::size_t key = args.find("\"type\"");
  if (key == std::string_view::npos) return false;
  std::string_view value;
  std::size_t cursor = key + std::string_view("\"type\"").size();
  while (cursor < args.size() && (args[cursor] == ',' || args[cursor] == ' ')) ++cursor;
  cursor = read_quoted(args, cursor, &value);
  if (cursor == std::string_view::npos) return false;
  return view_axis_from_name(value, out);
}

bool has_arg(std::string_view args, std::string_view key) {
  if (key.empty()) return false;
  std::string pattern;
  pattern.reserve(key.size() + 2);
  pattern.push_back('"');
  pattern.append(key);
  pattern.push_back('"');
  return args.find(pattern) != std::string_view::npos;
}

bool read_string_arg(std::string_view args, std::string_view key, std::string_view* out) {
  if (out == nullptr || key.empty()) return false;
  std::string pattern;
  pattern.reserve(key.size() + 2);
  pattern.push_back('"');
  pattern.append(key);
  pattern.push_back('"');
  const std::size_t at = args.find(pattern);
  if (at == std::string_view::npos) return false;
  std::size_t cursor = at + pattern.size();
  while (cursor < args.size() && (args[cursor] == ',' || args[cursor] == ' ')) ++cursor;
  return read_quoted(args, cursor, out) != std::string_view::npos;
}

bool read_int_arg(std::string_view args, std::string_view key, int* out) {
  if (out == nullptr || key.empty()) return false;
  std::string pattern;
  pattern.reserve(key.size() + 2);
  pattern.push_back('"');
  pattern.append(key);
  pattern.push_back('"');
  const std::size_t at = args.find(pattern);
  if (at == std::string_view::npos) return false;
  std::size_t cursor = at + pattern.size();
  while (cursor < args.size() && (args[cursor] == ',' || args[cursor] == ' ')) ++cursor;
  // A bare integer, or nothing: no sign of a quote, a decimal point or a word has a meaning here. The
  // value is checked against the operator's own range by the caller, because only the caller knows it.
  if (cursor >= args.size()) return false;
  bool negative = false;
  if (args[cursor] == '-') {
    negative = true;
    ++cursor;
  }
  if (cursor >= args.size() || args[cursor] < '0' || args[cursor] > '9') return false;
  int value = 0;
  while (cursor < args.size() && args[cursor] >= '0' && args[cursor] <= '9') {
    const int digit = args[cursor] - '0';
    if (value > (2147483647 - digit) / 10) return false;  // an overflow is not a level
    value = value * 10 + digit;
    ++cursor;
  }
  // The digits have to end at a separator or at the end of the list - `12x` is not `12`.
  if (cursor < args.size() && args[cursor] != ']' && args[cursor] != ',' && args[cursor] != ' ') {
    return false;
  }
  *out = negative ? -value : value;
  return true;
}

bool read_bool_arg(std::string_view args, std::string_view key, bool* out) {
  if (out == nullptr || key.empty()) return false;
  std::string pattern;
  pattern.reserve(key.size() + 2);
  pattern.push_back('"');
  pattern.append(key);
  pattern.push_back('"');
  const std::size_t at = args.find(pattern);
  if (at == std::string_view::npos) return false;
  std::size_t cursor = at + pattern.size();
  while (cursor < args.size() && (args[cursor] == ',' || args[cursor] == ' ')) ++cursor;
  // The value is an unquoted `true` or `false` - the generator writes booleans bare, and any other
  // spelling is not this shape.
  const std::string_view rest = args.substr(cursor);
  if (rest.substr(0, 4) == "true") {
    *out = true;
    return true;
  }
  if (rest.substr(0, 5) == "false") {
    *out = false;
    return true;
  }
  return false;
}

bool read_select_verb(std::string_view args, BoxSelection* out) {
  if (out == nullptr) return false;
  // `select_box` says it with `mode`, in Blender's spelling: NEW / ADD / SUB / AND. Anything else is
  // not this build's vocabulary, and AND (intersection) is a verb the marquee does not have - refused
  // rather than quietly rounded to ADD.
  std::string_view mode;
  const std::size_t key_at = args.find("\"mode\"");
  if (key_at != std::string_view::npos) {
    std::size_t cursor = key_at + std::string_view("\"mode\"").size();
    while (cursor < args.size() && (args[cursor] == ',' || args[cursor] == ' ')) ++cursor;
    if (read_quoted(args, cursor, &mode) == std::string_view::npos) return false;
    if (mode == "NEW") {
      out->op = BoxOp::kReplace;
      return true;
    }
    if (mode == "ADD") {
      out->op = BoxOp::kAdd;
      return true;
    }
    if (mode == "SUB") {
      out->op = BoxOp::kSubtract;
      return true;
    }
    return false;  // AND, and every name that is not one of Blender's four
  }
  // `select` says it with the two booleans its rows carry. `toggle` wins when both are set, because a
  // row that says `deselect_all=false, toggle=true` is a row that adds.
  bool toggle = false;
  if (read_bool_arg(args, "toggle", &toggle) && toggle) {
    out->op = BoxOp::kAdd;
    return true;
  }
  bool deselect_all = false;
  if (has_arg(args, "deselect_all")) {
    if (!read_bool_arg(args, "deselect_all", &deselect_all)) return false;
    // `deselect_all=false` without `toggle` is a row that says "do not clear" and does not say what to
    // do instead. The reference has no such row; guessing `add` for it would be this build inventing a
    // verb from a half-sentence.
    if (!deselect_all) return false;
    out->op = BoxOp::kReplace;
    return true;
  }
  // Neither spelling: a script call with no arguments is "select what is under the point, replacing" -
  // the one default that is also the operator's name.
  out->op = BoxOp::kReplace;
  return true;
}

const char* select_action_name(SelectAction action) {
  switch (action) {
    case SelectAction::kSelect:
      return "SELECT";
    case SelectAction::kDeselect:
      return "DESELECT";
    case SelectAction::kToggle:
      return "TOGGLE";
    case SelectAction::kInvert:
      return "INVERT";
  }
  return "";
}

}  // namespace sculper::app
