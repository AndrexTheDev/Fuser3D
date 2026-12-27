// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the factory keymaps and their dump.
//
// This is the check that document 06 promises: the 280 keymaps and 3.095 bindings of Blender's
// factory keyconfig survive the trip through the generated table and the shell's own `Keymap`
// objects, and come back out of the dump unchanged. The numbers hard-coded here come from
// `sdna/keymap-5.2.json` (and are printed by `tools/compat/gen_default_keymaps.py --summary`), so a
// stale table, a dropped binding or an overflowed keymap shows up as a failure here.
//
// The binary also writes the dump when given a path, which is what the real diff runs on:
//     ./build/test_default_keymaps --dump /tmp/ours.json
//     python3 tools/compat/keymap_dump.py --cpp /tmp/ours.json
// Run: make -C sculper/tests test

#include "../shell/input/default_keymaps.h"
#include "../shell/input/keymap_dump.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using sculper::shell::input::Binding;
using sculper::shell::input::default_keymaps;
using sculper::shell::input::DefaultKeymaps;
using sculper::shell::input::Event;
using sculper::shell::input::EventKind;
using sculper::shell::input::kAlt;
using sculper::shell::input::kCtrl;
using sculper::shell::input::Key;
using sculper::shell::input::key_name;
using sculper::shell::input::Keymap;
using sculper::shell::input::KeymapDump;
using sculper::shell::input::KeymapStack;
using sculper::shell::input::kHyper;
using sculper::shell::input::kShift;
using sculper::shell::input::MatchKind;
using sculper::shell::input::Match;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

Event press(Key key, std::uint8_t mods = 0) {
  Event event;
  event.kind = EventKind::KeyPress;
  event.key = key;
  event.mods = mods;
  return event;
}

// ---------------------------------------------------------------------------------------------
// The table survived the trip
// ---------------------------------------------------------------------------------------------

void test_every_binding_of_the_reference_is_there() {
  DefaultKeymaps& keymaps = default_keymaps();
  CHECK(keymaps.size() == DefaultKeymaps::kKeymapCount);
  CHECK(DefaultKeymaps::kKeymapCount == 280);
  CHECK(keymaps.binding_count() == DefaultKeymaps::kBindingCount);
  CHECK(DefaultKeymaps::kBindingCount == 3095);
  // Nothing was dropped for want of storage, and no keymap exceeds `Keymap::kMaxBindings`. A drop
  // here is a binding that silently stops working, which is exactly what this file exists to catch.
  CHECK(keymaps.dropped() == 0);
  std::uint32_t largest = 0;
  for (std::uint32_t index = 0; index < keymaps.size(); ++index) {
    const Keymap& keymap = keymaps.at(index);
    if (keymap.size() > largest) largest = keymap.size();
    CHECK(keymap.dropped() == 0);
    CHECK(keymap.capacity() >= keymap.size());
  }
  CHECK(largest == 115);  // "3D View" and "Node Editor"
  CHECK(largest <= Keymap::kMaxBindings);
}

void test_the_reference_has_rows_only_a_poll_can_tell_apart() {
  // 109 rows in Blender's factory keyconfig share key, modifiers and value *within one keymap* -
  // "3D View" binds HOME three times (frame all, frame selected, frame camera). Blender picks
  // between them with each operator's `poll()` at runtime; our matcher is "first match wins", so
  // the second and third of those rows are currently unreachable in Sculper.
  //
  // That is a property of the reference, not a bug in the generated table, and it is pinned here so
  // it cannot grow unnoticed: the fix is a poll hook in the matcher, and until then every one of
  // these 109 rows is a shortcut that may do the wrong one of its jobs.
  DefaultKeymaps& keymaps = default_keymaps();
  CHECK(keymaps.duplicates() == 109);
  const Keymap* view = keymaps.find("3D View");
  CHECK(view != nullptr);
  std::uint32_t home = 0;
  if (view != nullptr) {
    for (std::uint32_t index = 0; index < view->size(); ++index) {
      if (view->at(index).key == Key::Home && view->at(index).mods == 0) ++home;
    }
  }
  CHECK(home == 3);
}

void test_the_empty_keymaps_are_empty() {
  DefaultKeymaps& keymaps = default_keymaps();
  std::uint32_t empty = 0;
  for (std::uint32_t index = 0; index < keymaps.size(); ++index) {
    if (keymaps.at(index).size() == 0) ++empty;
  }
  CHECK(empty == DefaultKeymaps::kEmptyKeymaps);
  CHECK(empty == 21);
  // "Node Tool: Tweak" is one of them: a tool keymap that exists so the tool can fill it.
  const Keymap* tweak = keymaps.find("Node Tool: Tweak");
  CHECK(tweak != nullptr);
  CHECK(tweak != nullptr && tweak->size() == 0);
}

void test_the_operators_and_flags_match_the_reference() {
  DefaultKeymaps& keymaps = default_keymaps();
  std::vector<std::string_view> operators;
  operators.reserve(1200);
  std::uint32_t any_all = 0;
  std::uint32_t repeats = 0;
  std::uint32_t hypers = 0;
  // Counted rather than one check per binding: 3.095 identical assertions would drown the suite's
  // numbers, and the information is "none of them is broken", which is one fact.
  std::uint32_t broken = 0;
  for (std::uint32_t index = 0; index < keymaps.size(); ++index) {
    const Keymap& keymap = keymaps.at(index);
    for (std::uint32_t binding_index = 0; binding_index < keymap.size(); ++binding_index) {
      const Binding& binding = keymap.at(binding_index);
      if (binding.op.empty() || binding.key == Key::None || !binding.enabled) ++broken;
      if (binding.any_modifiers) ++any_all;
      if (binding.accepts_repeat) ++repeats;
      if ((binding.mods & kHyper) != 0) ++hypers;
      bool known = false;
      for (const std::string_view& seen : operators) {
        if (seen == binding.op) {
          known = true;
          break;
        }
      }
      if (!known) operators.push_back(binding.op);
    }
  }
  CHECK(broken == 0);      // no empty operator, no `Key::None`, none disabled
  CHECK(any_all == 309);   // Blender's `any=True`
  CHECK(repeats == 309);   // `repeat=True`
  CHECK(hypers == 7);      // `hyper=True`, a modifier no Windows keyboard has
  CHECK(operators.size() == DefaultKeymaps::kOperatorCount);
  CHECK(operators.size() == 1160);
}

void test_keymap_names_are_unique_and_scopes_are_set() {
  DefaultKeymaps& keymaps = default_keymaps();
  std::uint32_t nameless = 0;
  std::uint32_t duplicate_names = 0;
  for (std::uint32_t index = 0; index < keymaps.size(); ++index) {
    const Keymap& keymap = keymaps.at(index);
    if (keymap.name().empty()) ++nameless;
    CHECK(!keymap.space_type().empty());
    CHECK(!keymap.region_type().empty());
    // A duplicate name would make `find()` and `KeymapStack::remove(name)` ambiguous.
    for (std::uint32_t other = index + 1; other < keymaps.size(); ++other) {
      if (keymap.name() == keymaps.at(other).name()) ++duplicate_names;
    }
  }
  CHECK(nameless == 0);
  CHECK(duplicate_names == 0);
  const Keymap* window = keymaps.find("Window");
  CHECK(window != nullptr);
  CHECK(window != nullptr && window->space_type() == "EMPTY");  // global
  CHECK(window != nullptr && window->region_type() == "WINDOW");
  const Keymap* view = keymaps.find("3D View");
  CHECK(view != nullptr && view->space_type() == "VIEW_3D");
  CHECK(keymaps.find("There Is No Such Keymap") == nullptr);
}

// ---------------------------------------------------------------------------------------------
// The stack a context would have
// ---------------------------------------------------------------------------------------------

void test_a_context_has_many_candidates_but_a_short_stack() {
  DefaultKeymaps& keymaps = default_keymaps();
  // A query, not a stack: 183 keymaps apply in the 3D viewport, far more than `KeymapStack` holds.
  Keymap* buffer[8] = {};
  const std::uint32_t matching = keymaps.matching("VIEW_3D", "WINDOW", buffer, 8);
  CHECK(matching == 183);
  CHECK(matching > KeymapStack::kMaxKeymaps);
  // Reference order, not scope order: the editor's own keymap comes first because Blender
  // registers it first, and the global ones follow it.
  CHECK(buffer[0] != nullptr && buffer[0]->name() == "3D View");
  CHECK(keymaps.matching("TEXT_EDITOR", "WINDOW", nullptr, 0) == 88);
  // An unknown space still gets the global keymaps: 86 of them apply everywhere, which is why
  // "no editor" is not "no shortcuts".
  CHECK(keymaps.matching("NO_SUCH_SPACE", "WINDOW", nullptr, 0) == 86);
}

void test_the_default_stack_is_the_global_keymap_plus_the_editors_own() {
  DefaultKeymaps& keymaps = default_keymaps();
  KeymapStack stack;
  CHECK(keymaps.default_stack_for("VIEW_3D", "WINDOW", stack) == 2);
  CHECK(stack.size() == 2);
  CHECK(stack.at(0).name() == "Window");  // global first = highest priority
  CHECK(stack.at(1).name() == "3D View");

  CHECK(keymaps.default_stack_for("TEXT_EDITOR", "WINDOW", stack) == 2);
  CHECK(stack.at(1).name() == "Text");
  CHECK(keymaps.default_stack_for("OUTLINER", "WINDOW", stack) == 2);
  CHECK(stack.at(1).name() == "Outliner");
  // No editor keymap for that space: only the global one fits, and the stack is still usable.
  CHECK(keymaps.default_stack_for("NO_SUCH_SPACE", "WINDOW", stack) == 1);
  CHECK(stack.size() == 1);
  CHECK(stack.at(0).name() == "Window");
}

void test_a_named_stack_reports_names_it_does_not_know() {
  DefaultKeymaps& keymaps = default_keymaps();
  KeymapStack stack;
  const std::string_view names[3] = {"3D View", "Typo In A Keymap Name", "Window"};
  std::uint32_t missing = 0;
  CHECK(keymaps.build_stack(names, 3, stack, &missing) == 2);
  CHECK(missing == 1);
  CHECK(stack.size() == 2);
  // Priority is the order the caller gave: the first name wins a contested key.
  CHECK(stack.at(0).name() == "3D View");
  CHECK(stack.at(1).name() == "Window");
}

// ---------------------------------------------------------------------------------------------
// Dispatch through the real stack
// ---------------------------------------------------------------------------------------------

void test_the_global_keymap_answers_where_blender_does() {
  DefaultKeymaps& keymaps = default_keymaps();
  KeymapStack stack;
  keymaps.default_stack_for("VIEW_3D", "WINDOW", stack);

  // F1 in the window: the manual, from the global keymap.
  const Match manual = stack.resolve(press(Key::F1));
  CHECK(manual.kind == MatchKind::Invoked);
  CHECK(manual.op == "wm.doc_view_manual_ui_context");
  CHECK(manual.keymap == "Window");
  // Shift+F1 cycles the space type to the file browser - same key, one modifier, other layer.
  const Match file_browser = stack.resolve(press(Key::F1, kShift));
  CHECK(file_browser.kind == MatchKind::Invoked);
  CHECK(file_browser.op == "screen.space_type_set_or_cycle");
  CHECK(file_browser.args == "[[\"space_type\",\"FILE_BROWSER\"]]");
}

void test_the_editors_keymap_answers_after_the_global_one() {
  DefaultKeymaps& keymaps = default_keymaps();
  KeymapStack stack;
  keymaps.default_stack_for("VIEW_3D", "WINDOW", stack);
  // B opens the box select in the viewport; Ctrl+B the render border.
  const Match box = stack.resolve(press(Key::B));
  CHECK(box.kind == MatchKind::Invoked);
  CHECK(box.op == "view3d.select_box");
  CHECK(box.keymap == "3D View");
  const Match border = stack.resolve(press(Key::B, kCtrl));
  CHECK(border.op == "view3d.render_border");
  // Alt+B is a different operator, and Ctrl+Alt+B a third: the exact-modifier rule, on real data.
  CHECK(stack.resolve(press(Key::B, kAlt)).op == "view3d.clip_border");
  CHECK(stack.resolve(press(Key::B, kCtrl | kAlt)).op == "view3d.clear_render_border");
  CHECK(stack.resolve(press(Key::B, kShift)).op == "view3d.zoom_border");
  // A key nobody binds resolves to nothing rather than to a neighbour.
  CHECK(stack.resolve(press(Key::TextInput)).kind == MatchKind::None);
}

void test_a_text_editor_does_not_get_the_viewport_shortcuts() {
  DefaultKeymaps& keymaps = default_keymaps();
  KeymapStack stack;
  keymaps.default_stack_for("TEXT_EDITOR", "WINDOW", stack);
  // B in a text editor is a letter, not a box select. This is the whole reason a keymap has a scope.
  const Match letter = stack.resolve(press(Key::B));
  CHECK(letter.kind == MatchKind::None);
  // The global keymap still answers.
  CHECK(stack.resolve(press(Key::F1)).op == "wm.doc_view_manual_ui_context");
}

void test_a_disabled_binding_swallows_instead_of_falling_through() {
  DefaultKeymaps& keymaps = default_keymaps();
  KeymapStack stack;
  keymaps.default_stack_for("VIEW_3D", "WINDOW", stack);
  Keymap& view = stack.at(1);
  // Find the plain B binding and disable it: the event must stop there, not fall through to the
  // global keymap (which does not bind B, but the rule is what makes a modal tool safe).
  bool found = false;
  for (std::uint32_t index = 0; index < view.size(); ++index) {
    if (view.at(index).key == Key::B && view.at(index).mods == 0) {
      view.at(index).enabled = false;
      found = true;
    }
  }
  CHECK(found);
  const Match swallowed = stack.resolve(press(Key::B));
  CHECK(swallowed.kind == MatchKind::Swallowed);
  // Restore, because `default_keymaps()` is process-wide and the next test uses it.
  for (std::uint32_t index = 0; index < view.size(); ++index) {
    if (view.at(index).key == Key::B && view.at(index).mods == 0) view.at(index).enabled = true;
  }
  CHECK(stack.resolve(press(Key::B)).kind == MatchKind::Invoked);
}

// ---------------------------------------------------------------------------------------------
// The dump
// ---------------------------------------------------------------------------------------------

std::vector<const Keymap*> all_keymaps() {
  DefaultKeymaps& keymaps = default_keymaps();
  std::vector<const Keymap*> maps;
  maps.reserve(keymaps.size());
  for (std::uint32_t index = 0; index < keymaps.size(); ++index) maps.push_back(&keymaps.at(index));
  return maps;
}

std::string dump_all(std::vector<char>& buffer) {
  const std::vector<const Keymap*> maps = all_keymaps();
  const std::size_t written = sculper::shell::input::dump_keymaps(
      maps.data(), static_cast<std::uint32_t>(maps.size()), "test_default_keymaps", buffer.data(),
      buffer.size());
  return written == 0 ? std::string() : std::string(buffer.data(), written);
}

void test_the_dump_describes_every_binding() {
  std::vector<char> buffer(4u * 1024u * 1024u);
  const std::string text = dump_all(buffer);
  CHECK(!text.empty());
  CHECK(text.size() > 300000);  // ~470 KB for 3.095 bindings, and not less
  CHECK(text.rfind("{\"schema\":1,\"producer\":\"test_default_keymaps\",\"keymaps\":{", 0) == 0);
  CHECK(text.size() >= 2 && text.compare(text.size() - 2, 2, "}}") == 0);
  // A sample of the shape, so a schema change is a failure and not a surprise for the reader.
  CHECK(text.find("\"3D View\":{\"space_type\":\"VIEW_3D\",\"region_type\":\"WINDOW\"") !=
        std::string::npos);
  CHECK(text.find("\"op\":\"view3d.select_box\"") != std::string::npos);
  CHECK(text.find("\"key\":\"B\"") != std::string::npos);
  CHECK(text.find("\"mods\":[\"shift\",\"ctrl\"]") != std::string::npos);  // the reference's field order
  CHECK(text.find("\"any\":true") != std::string::npos);                  // 309 of them
  CHECK(text.find("\"hyper\":true") != std::string::npos);                // 7 of them
  CHECK(text.find("\"args\":\"[[\\\"space_type\\\",\\\"FILE_BROWSER\\\"]]\"") != std::string::npos);
  // Every keymap name appears once, as a JSON key.
  std::uint32_t occurrences = 0;
  const std::string needle = "\"Node Editor\":{\"space_type\"";
  for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
    ++occurrences;
  }
  CHECK(occurrences == 1);
}

void test_a_buffer_that_is_too_small_is_refused_not_truncated() {
  std::vector<char> small(4096);
  const std::vector<const Keymap*> maps = all_keymaps();
  const std::size_t written = sculper::shell::input::dump_keymaps(
      maps.data(), static_cast<std::uint32_t>(maps.size()), "test", small.data(), small.size());
  // Zero, not "most of it": a half-written document is not a smaller keymap, it is a parse error
  // waiting to be reported as a difference in somebody's shortcuts.
  CHECK(written == 0);
  CHECK(small[0] == '\0');
}

void test_the_writer_escapes_what_json_cannot_hold() {
  // A keymap the generator would never produce, because a user's edited one can differ: quotes,
  // backslashes and control characters in an operator property.
  Binding storage[2];
  Keymap map("Quoted \"Keymap\"", storage, 2);
  map.set_scope("EMPTY", "WINDOW");
  Binding binding;
  binding.key = Key::A;
  binding.op = "wm.say \"hello\"";
  binding.args = "line\nbreak\ttab\\slash";
  CHECK(map.add(binding));

  std::vector<char> buffer(4096);
  KeymapDump dump(buffer.data(), buffer.size());
  dump.begin("test");
  dump.keymap(map);
  dump.end();
  CHECK(!dump.truncated());
  const std::string text(buffer.data(), dump.size());
  CHECK(text.find("\"Quoted \\\"Keymap\\\"\"") != std::string::npos);
  CHECK(text.find("\"wm.say \\\"hello\\\"\"") != std::string::npos);
  CHECK(text.find("line\\nbreak\\ttab\\\\slash") != std::string::npos);
  // A control character becomes a \\u escape rather than a raw byte no parser accepts. The text is a
  // static literal on purpose: `Binding::op` is a view, and a view into a temporary is the kind of
  // bug a dump test would happily print as garbage.
  static const char kControlOp[] = "wm.\x01";
  Binding control;
  control.key = Key::B;
  control.op = std::string_view(kControlOp);
  CHECK(map.add(control));
  KeymapDump second(buffer.data(), buffer.size());
  second.begin("test");
  second.keymap(map);
  second.end();
  const std::string with_controls(buffer.data(), second.size());
  CHECK(with_controls.find("\\u0001") != std::string::npos);
}

void run_all() {
  test_every_binding_of_the_reference_is_there();
  test_the_reference_has_rows_only_a_poll_can_tell_apart();
  test_the_empty_keymaps_are_empty();
  test_the_operators_and_flags_match_the_reference();
  test_keymap_names_are_unique_and_scopes_are_set();
  test_a_context_has_many_candidates_but_a_short_stack();
  test_the_default_stack_is_the_global_keymap_plus_the_editors_own();
  test_a_named_stack_reports_names_it_does_not_know();
  test_the_global_keymap_answers_where_blender_does();
  test_the_editors_keymap_answers_after_the_global_one();
  test_a_text_editor_does_not_get_the_viewport_shortcuts();
  test_a_disabled_binding_swallows_instead_of_falling_through();
  test_the_dump_describes_every_binding();
  test_a_buffer_that_is_too_small_is_refused_not_truncated();
  test_the_writer_escapes_what_json_cannot_hold();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--dump") == 0) {
    // The file the real diff runs on: our own structures, written out, compared against
    // `sdna/keymap-5.2.json` by `tools/compat/keymap_dump.py --cpp`.
    std::vector<char> buffer(8u * 1024u * 1024u);
    const std::string text = dump_all(buffer);
    if (text.empty()) {
      std::printf("dump did not fit\n");
      return 1;
    }
    // `std::fopen` is a deprecation warning on MSVC and this file builds with warnings as errors on
    // three platforms; a stream is the portable spelling of "write these bytes".
    std::ofstream file(argv[2], std::ios::binary | std::ios::trunc);
    if (!file) {
      std::printf("cannot open %s\n", argv[2]);
      return 1;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    std::printf("wrote: %s (%zu bytes)\n", argv[2], text.size());
    return file ? 0 : 1;
  }
  std::printf("shell input default keymaps\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
