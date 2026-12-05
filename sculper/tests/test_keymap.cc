// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the keymap core: the matcher, the table and the stack.
//
// No platform, no window, no clock. A keymap is data and a lookup, so "which operator does
// Ctrl+Shift+S invoke here" has an answer that can be compared with a string - and that is the
// only form in which the parity promise from document 06 ("identical default keymaps, verified by
// an automatic diff") is testable at all.
// Run: make -C sculper/tests test

#include "../shell/input/keymap.h"

#include <cstdint>
#include <cstdio>
#include <set>
#include <string>

using sculper::shell::input::Binding;
using sculper::shell::input::Event;
using sculper::shell::input::EventKind;
using sculper::shell::input::format_binding;
using sculper::shell::input::Gesture;
using sculper::shell::input::kAlt;
using sculper::shell::input::kCtrl;
using sculper::shell::input::Key;
using sculper::shell::input::Keymap;
using sculper::shell::input::key_name;
using sculper::shell::input::KeymapStack;
using sculper::shell::input::KeyValue;
using sculper::shell::input::kOs;
using sculper::shell::input::kShift;
using sculper::shell::input::Match;
using sculper::shell::input::matches;
using sculper::shell::input::MatchKind;
using sculper::shell::input::ModifierMask;
using sculper::shell::input::value_name;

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

Binding key_binding(Key key, std::string_view op, ModifierMask mods = 0) {
  Binding binding;
  binding.key = key;
  binding.mods = mods;
  binding.op = op;
  return binding;
}

Event key_press(Key key, ModifierMask mods = 0) {
  Event event;
  event.kind = EventKind::KeyPress;
  event.key = key;
  event.mods = mods;
  return event;
}

Event key_release(Key key, ModifierMask mods = 0) {
  Event event = key_press(key, mods);
  event.kind = EventKind::KeyRelease;
  return event;
}

Event mouse(EventKind kind, Key button, ModifierMask mods = 0) {
  Event event;
  event.kind = kind;
  event.key = button;
  event.mods = mods;
  return event;
}

// ---------------------------------------------------------------------------------------------
// Matching
// ---------------------------------------------------------------------------------------------

void test_a_plain_key_matches_only_itself() {
  const Binding binding = key_binding(Key::S, "wm.save");
  CHECK(matches(binding, key_press(Key::S)));
  CHECK(!matches(binding, key_press(Key::A)));
  CHECK(!matches(binding, key_press(Key::S, kCtrl)));  // exact modifiers: Ctrl+S is not S
  CHECK(!matches(binding, key_release(Key::S)));       // press binding, release event
}

void test_modifiers_are_exact() {
  const Binding save = key_binding(Key::S, "wm.save_as_mainfile", kCtrl);
  CHECK(matches(save, key_press(Key::S, kCtrl)));
  CHECK(!matches(save, key_press(Key::S)));                    // missing Ctrl
  CHECK(!matches(save, key_press(Key::S, static_cast<ModifierMask>(kCtrl | kShift))));  // extra Shift
  const Binding undo = key_binding(Key::Z, "ed.undo", static_cast<ModifierMask>(kCtrl | kShift));
  CHECK(matches(undo, key_press(Key::Z, static_cast<ModifierMask>(kCtrl | kShift))));
  CHECK(!matches(undo, key_press(Key::Z, kCtrl)));
}

void test_a_wildcard_binding_requires_one_of_its_bits() {
  Binding binding = key_binding(Key::S, "wm.any_ctrl_s");
  binding.any_mods = kCtrl;
  CHECK(matches(binding, key_press(Key::S, kCtrl)));
  CHECK(matches(binding, key_press(Key::S, static_cast<ModifierMask>(kCtrl | kShift))));
  CHECK(!matches(binding, key_press(Key::S)));        // the wildcard still has to be there
  CHECK(!matches(binding, key_press(Key::S, kShift)));  // and a different modifier is not it
  CHECK(!matches(binding, key_press(Key::S, kAlt)));
}

void test_os_and_alt_are_distinct() {
  const Binding with_command = key_binding(Key::S, "wm.save", kOs);
  CHECK(matches(with_command, key_press(Key::S, kOs)));
  CHECK(!matches(with_command, key_press(Key::S, kAlt)));
}

void test_release_bindings_fire_on_release_only() {
  Binding binding = key_binding(Key::Space, "view.confirm");
  binding.value = KeyValue::Release;
  CHECK(!matches(binding, key_press(Key::Space)));
  CHECK(matches(binding, key_release(Key::Space)));
}

void test_auto_repeat_needs_permission() {
  const Binding once = key_binding(Key::S, "wm.save");
  Event repeat = key_press(Key::S);
  repeat.kind = EventKind::KeyRepeat;
  CHECK(!matches(once, repeat));

  Binding repeatable = key_binding(Key::ArrowLeft, "ed.move_cursor");
  repeatable.accepts_repeat = true;
  Event repeated_arrow = key_press(Key::ArrowLeft);
  repeated_arrow.kind = EventKind::KeyRepeat;
  CHECK(matches(repeatable, repeated_arrow));
  CHECK(matches(repeatable, key_press(Key::ArrowLeft)));  // the first press, too
}

void test_mouse_buttons_are_keys() {
  const Binding select = key_binding(Key::MouseLeft, "view.select");
  CHECK(matches(select, mouse(EventKind::PointerPress, Key::MouseLeft)));
  CHECK(!matches(select, mouse(EventKind::PointerRelease, Key::MouseLeft)));
  CHECK(!matches(select, key_press(Key::M)));  // a click is not "M"

  Binding drag_end = key_binding(Key::MouseLeft, "view.drag_end");
  drag_end.value = KeyValue::Release;
  CHECK(matches(drag_end, mouse(EventKind::PointerRelease, Key::MouseLeft)));
}

void test_the_wheel_is_a_key_and_motion_is_not() {
  const Binding zoom = key_binding(Key::WheelUp, "view.zoom_in");
  Event notch;
  notch.kind = EventKind::Wheel;
  notch.key = Key::WheelUp;
  notch.wheel = 1;
  CHECK(matches(zoom, notch));
  CHECK(!matches(key_binding(Key::A, "x"), notch));  // a wheel event never fires a letter binding

  Event motion;
  motion.kind = EventKind::PointerMove;
  motion.key = Key::MouseLeft;
  CHECK(!matches(key_binding(Key::MouseLeft, "x"), motion));
}

void test_gesture_values_are_decided_by_the_dispatcher() {
  // A click is a press *and* a release with no movement in between; the matcher only sees the
  // event and the stamp the dispatcher put on it.
  Binding click = key_binding(Key::MouseLeft, "view.click");
  click.value = KeyValue::Click;
  Event released = mouse(EventKind::PointerRelease, Key::MouseLeft);
  released.gesture = Gesture::Click;
  CHECK(matches(click, released));
  CHECK(!matches(click, mouse(EventKind::PointerRelease, Key::MouseLeft)));  // plain release
  CHECK(!matches(click, mouse(EventKind::PointerPress, Key::MouseLeft)));

  Binding double_click = key_binding(Key::MouseLeft, "view.rename");
  double_click.value = KeyValue::DoubleClick;
  Event second = mouse(EventKind::PointerPress, Key::MouseLeft);
  second.gesture = Gesture::DoubleClick;
  CHECK(matches(double_click, second));
  CHECK(!matches(double_click, mouse(EventKind::PointerPress, Key::MouseLeft)));

  Binding drag = key_binding(Key::MouseLeft, "view.transform");
  drag.value = KeyValue::ClickDrag;
  Event dragging = mouse(EventKind::PointerPress, Key::MouseLeft);
  dragging.gesture = Gesture::Drag;
  CHECK(matches(drag, dragging));
  CHECK(!matches(drag, mouse(EventKind::PointerPress, Key::MouseLeft)));
  // A drag is announced once, at the start, not on every motion event.
  Event motion = mouse(EventKind::PointerMove, Key::MouseLeft);
  motion.gesture = Gesture::Drag;
  CHECK(!matches(drag, motion));

  Binding either = key_binding(Key::Space, "view.toggle");
  either.value = KeyValue::Any;
  CHECK(matches(either, key_press(Key::Space)));
  CHECK(matches(either, key_release(Key::Space)));
  Event repeated = key_press(Key::Space);
  repeated.kind = EventKind::KeyRepeat;
  CHECK(!matches(either, repeated));  // "either instant" still excludes auto-repeat
}

void test_a_wheel_key_is_not_a_pointer_button() {
  // WheelZoom and LMB live in the same range of the enum; the matcher keeps them apart so a future
  // key added by hand cannot turn a zoom into a selection.
  Event notch;
  notch.kind = EventKind::Wheel;
  notch.key = Key::WheelUp;
  CHECK(!matches(key_binding(Key::MouseLeft, "view.select"), notch));
  CHECK(matches(key_binding(Key::WheelUp, "view.zoom_in"), notch));
  CHECK(!matches(key_binding(Key::WheelUp, "view.zoom_in"),
                 mouse(EventKind::PointerPress, Key::WheelUp)));  // a wheel key is not a button
  CHECK(!matches(key_binding(Key::A, "x"), mouse(EventKind::PointerPress, Key::MouseLeft)));
}

void test_every_key_has_a_unique_name() {
  std::set<std::string> names;
  std::uint32_t counted = 0;
  for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(Key::Count); ++index) {
    const char* name = key_name(static_cast<Key>(index));
    CHECK(std::string(name) != "?");
    CHECK(names.insert(name).second);  // no two keys share a name
    ++counted;
  }
  CHECK(counted == static_cast<std::uint32_t>(Key::Count));
  // Spot checks for the names that ended up in the dump contract.
  CHECK(std::string(key_name(Key::MouseLeft)) == "LMB");
  CHECK(std::string(key_name(Key::Backspace)) == "Backspace");
  CHECK(std::string(key_name(Key::NDOFButtonFit)) == "NDOFButtonFit");
  CHECK(std::string(key_name(Key::Count)) == "?");  // out of range is not a crash
}

void test_every_value_has_a_name() {
  CHECK(std::string(value_name(KeyValue::Press)) == "PRESS");
  CHECK(std::string(value_name(KeyValue::Release)) == "RELEASE");
  CHECK(std::string(value_name(KeyValue::Click)) == "CLICK");
  CHECK(std::string(value_name(KeyValue::DoubleClick)) == "DOUBLE_CLICK");
  CHECK(std::string(value_name(KeyValue::ClickDrag)) == "CLICK_DRAG");
  CHECK(std::string(value_name(KeyValue::Any)) == "ANY");
}

void test_text_never_matches_a_key() {
  Event text;
  text.kind = EventKind::Text;
  text.codepoint = 's';
  text.key = Key::S;
  CHECK(!matches(key_binding(Key::S, "wm.save"), text));
  CHECK(!matches(key_binding(Key::S, "wm.save", kCtrl), text));
}

void test_a_binding_without_a_key_never_matches() {
  Binding empty;
  empty.op = "nothing";
  CHECK(!matches(empty, key_press(Key::None)));
}

// ---------------------------------------------------------------------------------------------
// The table
// ---------------------------------------------------------------------------------------------

void test_the_table_keeps_insertion_order() {
  Binding storage[4]{};
  Keymap keymap("View", storage, 4);
  CHECK(keymap.add(key_binding(Key::A, "one")));
  CHECK(keymap.add(key_binding(Key::B, "two")));
  CHECK(keymap.size() == 2);
  CHECK(keymap.at(0).op == "one");
  CHECK(keymap.at(1).op == "two");
  CHECK(!keymap.match(key_press(Key::C)));
  CHECK(keymap.match(key_press(Key::B))->op == "two");
}

void test_the_first_binding_wins() {
  Binding storage[4]{};
  Keymap keymap("View", storage, 4);
  CHECK(keymap.add(key_binding(Key::A, "first")));
  CHECK(keymap.add(key_binding(Key::A, "second")));  // unreachable, and counted as a duplicate
  CHECK(keymap.match(key_press(Key::A))->op == "first");
  CHECK(keymap.duplicates() == 1);
}

void test_a_full_table_refuses_and_counts() {
  Binding storage[2]{};
  Keymap keymap("View", storage, 2);
  CHECK(keymap.add(key_binding(Key::A, "one")));
  CHECK(keymap.add(key_binding(Key::B, "two")));
  CHECK(!keymap.add(key_binding(Key::C, "three")));
  CHECK(keymap.size() == 2);
  CHECK(keymap.dropped() == 1);
  // Refusing is not adding a broken row: the table still answers for what it has.
  CHECK(keymap.match(key_press(Key::C)) == nullptr);
}

void test_nonsense_bindings_are_refused_without_counting() {
  Binding storage[2]{};
  Keymap keymap("View", storage, 2);
  Binding no_key;
  no_key.op = "nothing";
  CHECK(!keymap.add(no_key));                       // a binding without a key is a typo
  Binding no_op = key_binding(Key::A, "");
  CHECK(!keymap.add(no_op));                        // and so is one without an operator
  CHECK(keymap.size() == 0);
  CHECK(keymap.dropped() == 0);                     // `dropped` counts capacity, not mistakes
}

void test_remove_takes_exactly_the_triple() {
  Binding storage[8]{};
  Keymap keymap("View", storage, 8);
  CHECK(keymap.add(key_binding(Key::A, "press_a")));
  Binding release = key_binding(Key::A, "release_a");
  release.value = KeyValue::Release;
  CHECK(keymap.add(release));
  CHECK(keymap.add(key_binding(Key::A, "ctrl_a", kCtrl)));
  CHECK(keymap.remove(Key::A, 0) == 1);              // only the press binding
  CHECK(keymap.size() == 2);
  CHECK(keymap.match(key_press(Key::A)) == nullptr);  // Ctrl+A stayed, plain A is gone
  CHECK(keymap.match(key_release(Key::A)) != nullptr);
  CHECK(keymap.remove(Key::A, 0, KeyValue::Release) == 1);
  CHECK(keymap.remove(Key::A, 0, KeyValue::Release) == 0);
}

void test_duplicates_are_counted_per_triple() {
  Binding storage[8]{};
  Keymap keymap("View", storage, 8);
  CHECK(keymap.add(key_binding(Key::A, "one")));
  CHECK(keymap.add(key_binding(Key::A, "two")));
  CHECK(keymap.add(key_binding(Key::A, "three")));
  CHECK(keymap.duplicates() == 2);
  // Different modifiers or trigger are different bindings, not duplicates.
  CHECK(keymap.add(key_binding(Key::A, "ctrl", kCtrl)));
  Binding release = key_binding(Key::A, "release");
  release.value = KeyValue::Release;
  CHECK(keymap.add(release));
  CHECK(keymap.duplicates() == 2);
}

void test_two_tables_compare_by_content() {
  Binding left_storage[4]{};
  Binding right_storage[4]{};
  Keymap left("View", left_storage, 4);
  Keymap right("View", right_storage, 4);
  CHECK(left.add(key_binding(Key::A, "one", kCtrl)));
  CHECK(right.add(key_binding(Key::A, "one", kCtrl)));
  CHECK(left == right);
  CHECK(right.add(key_binding(Key::B, "two")));
  CHECK(left != right);
  Binding third_storage[4]{};
  Keymap renamed("Graph", third_storage, 4);
  CHECK(renamed.add(key_binding(Key::B, "two")));
  CHECK(renamed != left);
}

// ---------------------------------------------------------------------------------------------
// The stack
// ---------------------------------------------------------------------------------------------

struct StackFixture {
  Binding modal_storage[8]{};
  Binding view_storage[8]{};
  Binding global_storage[8]{};
  Keymap modal{"Modal", modal_storage, 8};
  Keymap view{"View", view_storage, 8};
  Keymap global{"Global", global_storage, 8};
  KeymapStack stack;

  StackFixture() {
    modal.add(key_binding(Key::Escape, "modal.cancel"));
    modal.add(key_binding(Key::MouseLeft, "modal.confirm"));
    view.add(key_binding(Key::MouseLeft, "view.select"));
    view.add(key_binding(Key::G, "view.grab"));
    global.add(key_binding(Key::S, "wm.save", kCtrl));
    global.add(key_binding(Key::N, "wm.new", kCtrl));
    (void)stack.push(global);
    (void)stack.push(view);
  }
};

void test_the_front_keymap_wins() {
  StackFixture fixture;
  const Match match = fixture.stack.resolve(key_press(Key::S, kCtrl));
  CHECK(match.kind == MatchKind::Invoked);
  CHECK(match.op == "wm.save");
  CHECK(match.keymap == "Global");
  CHECK(match.layer == 0);  // Global was pushed first, so it is in front

  // Both View and the modal bind the left button. Pushing the modal puts it at the *end* of the
  // stack; raising it is what makes it win - two separate operations on purpose, because "pop up a
  // modal" and "this modal owns the mouse" are two decisions.
  CHECK(fixture.stack.push(fixture.modal));
  CHECK(fixture.stack.raise("Modal"));
  const Match click = fixture.stack.resolve(mouse(EventKind::PointerPress, Key::MouseLeft));
  CHECK(click.op == "modal.confirm");
  CHECK(click.keymap == "Modal");
}

void test_the_front_keymap_decides_between_two_claims() {
  StackFixture fixture;
  // The same combination in two keymaps: the earlier keymap wins, and "more specific" or "later"
  // never enters the decision. A user override therefore lives in front, not behind.
  fixture.view.add(key_binding(Key::S, "view.save_alt", kCtrl));
  const Match match = fixture.stack.resolve(key_press(Key::S, kCtrl));
  CHECK(match.op == "wm.save");
  CHECK(match.keymap == "Global");  // index 0, pushed first
  CHECK(match.layer == 0);
}

void test_a_disabled_binding_swallows_instead_of_falling_through() {
  StackFixture fixture;
  CHECK(fixture.stack.push(fixture.modal));
  CHECK(fixture.stack.raise("Modal"));
  fixture.modal.at(0).enabled = false;  // Escape does nothing right now...
  fixture.global.add(key_binding(Key::Escape, "wm.quit"));
  const Match match = fixture.stack.resolve(key_press(Key::Escape));
  // ...but the event does not reach Global's binding: a modal that swallows Escape by accident
  // must be a visible decision in the dump, not a race between two keymaps.
  CHECK(match.kind == MatchKind::Swallowed);
  CHECK(match.keymap == "Modal");
  CHECK(fixture.stack.stats().swallowed == 1);
  CHECK(fixture.stack.stats().invoked == 0);
}

void test_a_disabled_keymap_is_skipped_entirely() {
  StackFixture fixture;
  CHECK(fixture.stack.push(fixture.modal));
  CHECK(fixture.stack.raise("Modal"));
  fixture.stack.set_enabled(0, false);  // the Modal, in front
  const Match match = fixture.stack.resolve(mouse(EventKind::PointerPress, Key::MouseLeft));
  CHECK(match.kind == MatchKind::Invoked);
  CHECK(match.op == "view.select");
  CHECK(match.keymap == "View");
}

void test_text_is_reported_and_never_invokes() {
  StackFixture fixture;
  Event text;
  text.kind = EventKind::Text;
  text.codepoint = 'g';
  text.key = Key::G;
  const Match match = fixture.stack.resolve(text);
  CHECK(match.kind == MatchKind::Text);
  CHECK(match.op.empty());
  CHECK(fixture.stack.stats().text == 1);
  CHECK(fixture.stack.stats().invoked == 0);
}

void test_motion_is_unmatched_but_counted() {
  StackFixture fixture;
  Event motion;
  motion.kind = EventKind::PointerMove;
  motion.x = 10;
  motion.y = 20;
  CHECK(fixture.stack.resolve(motion).kind == MatchKind::None);
  CHECK(fixture.stack.stats().unmatched == 1);
  CHECK(fixture.stack.stats().resolved == 1);
}

void test_the_stack_keeps_names_unique() {
  Binding storage[4]{};
  Binding other_storage[4]{};
  Keymap first("View", storage, 4);
  Keymap second("View", other_storage, 4);
  KeymapStack stack;
  CHECK(stack.push(first));
  CHECK(!stack.push(second));  // a duplicate name would make remove(name) ambiguous
  CHECK(stack.size() == 1);
}

void test_push_refuses_when_full() {
  Binding storage[KeymapStack::kMaxKeymaps][1]{};
  Keymap keymaps[KeymapStack::kMaxKeymaps] = {
      Keymap("k0", storage[0], 1), Keymap("k1", storage[1], 1), Keymap("k2", storage[2], 1),
      Keymap("k3", storage[3], 1), Keymap("k4", storage[4], 1), Keymap("k5", storage[5], 1),
      Keymap("k6", storage[6], 1), Keymap("k7", storage[7], 1), Keymap("k8", storage[8], 1),
      Keymap("k9", storage[9], 1), Keymap("k10", storage[10], 1), Keymap("k11", storage[11], 1),
      Keymap("k12", storage[12], 1), Keymap("k13", storage[13], 1), Keymap("k14", storage[14], 1),
      Keymap("k15", storage[15], 1),
  };
  KeymapStack stack;
  for (std::uint32_t index = 0; index < KeymapStack::kMaxKeymaps; ++index) {
    CHECK(stack.push(keymaps[index]));
  }
  Binding extra_storage[1]{};
  Keymap extra("extra", extra_storage, 1);
  CHECK(!stack.push(extra));
  CHECK(stack.size() == KeymapStack::kMaxKeymaps);
}

void test_remove_and_raise_keep_the_order() {
  StackFixture fixture;
  CHECK(fixture.stack.size() == 2);   // Global, View
  CHECK(fixture.stack.raise("Global"));
  CHECK(fixture.stack.at(0).name() == "Global");
  CHECK(fixture.stack.at(1).name() == "View");
  CHECK(!fixture.stack.raise("Nope"));
  CHECK(fixture.stack.remove("Global"));
  CHECK(fixture.stack.size() == 1);
  CHECK(fixture.stack.at(0).name() == "View");
  CHECK(!fixture.stack.remove("Global"));
  // A removed keymap no longer answers.
  CHECK(fixture.stack.resolve(key_press(Key::S, kCtrl)).kind == MatchKind::None);
}

void test_stats_are_reset_on_demand() {
  StackFixture fixture;
  (void)fixture.stack.resolve(key_press(Key::G));
  (void)fixture.stack.resolve(key_press(Key::Q));
  CHECK(fixture.stack.stats().resolved == 2);
  fixture.stack.reset_stats();
  CHECK(fixture.stack.stats().resolved == 0);
  CHECK(fixture.stack.stats().invoked == 0);
}

// ---------------------------------------------------------------------------------------------
// Formatting (the dump's building block)
// ---------------------------------------------------------------------------------------------

std::string formatted(const Binding& binding) {
  char buffer[64]{};
  format_binding(binding, buffer, sizeof(buffer));
  return std::string(buffer);
}

void test_format_is_stable_and_readable() {
  CHECK(formatted(key_binding(Key::S, "x")) == "S");
  CHECK(formatted(key_binding(Key::S, "x", kCtrl)) == "Ctrl+S");
  CHECK(formatted(key_binding(Key::S, "x", static_cast<ModifierMask>(kCtrl | kShift))) ==
        "Ctrl+Shift+S");
  CHECK(formatted(key_binding(Key::Z, "x", static_cast<ModifierMask>(kCtrl | kAlt | kOs | kShift))) ==
        "Ctrl+Alt+Os+Shift+Z");
  CHECK(formatted(key_binding(Key::MouseLeft, "x")) == "LMB");
  Binding release = key_binding(Key::Space, "x");
  release.value = KeyValue::Release;
  CHECK(formatted(release) == "Space(RELEASE)");
  Binding click = key_binding(Key::MouseLeft, "x");
  click.value = KeyValue::ClickDrag;
  CHECK(formatted(click) == "LMB(CLICK_DRAG)");
  Binding any = key_binding(Key::S, "x", kAlt);
  any.any_mods = kCtrl;
  CHECK(formatted(any) == "Alt+Any+S");
}

void test_format_truncates_instead_of_overflowing() {
  char buffer[6]{};
  const std::size_t used = format_binding(key_binding(Key::S, "x", kCtrl), buffer, sizeof(buffer));
  CHECK(used < sizeof(buffer));
  CHECK(std::string(buffer) == "Ctrl+");
  char tiny[1]{};
  CHECK(format_binding(key_binding(Key::S, "x"), tiny, sizeof(tiny)) == 0);
  CHECK(tiny[0] == '\0');
  CHECK(format_binding(key_binding(Key::S, "x"), nullptr, 0) == 0);
}

void run_all() {
  test_a_plain_key_matches_only_itself();
  test_modifiers_are_exact();
  test_a_wildcard_binding_requires_one_of_its_bits();
  test_os_and_alt_are_distinct();
  test_release_bindings_fire_on_release_only();
  test_auto_repeat_needs_permission();
  test_mouse_buttons_are_keys();
  test_the_wheel_is_a_key_and_motion_is_not();
  test_gesture_values_are_decided_by_the_dispatcher();
  test_a_wheel_key_is_not_a_pointer_button();
  test_every_key_has_a_unique_name();
  test_every_value_has_a_name();
  test_text_never_matches_a_key();
  test_a_binding_without_a_key_never_matches();
  test_the_table_keeps_insertion_order();
  test_the_first_binding_wins();
  test_a_full_table_refuses_and_counts();
  test_nonsense_bindings_are_refused_without_counting();
  test_remove_takes_exactly_the_triple();
  test_duplicates_are_counted_per_triple();
  test_two_tables_compare_by_content();
  test_the_front_keymap_wins();
  test_the_front_keymap_decides_between_two_claims();
  test_a_disabled_binding_swallows_instead_of_falling_through();
  test_a_disabled_keymap_is_skipped_entirely();
  test_text_is_reported_and_never_invokes();
  test_motion_is_unmatched_but_counted();
  test_the_stack_keeps_names_unique();
  test_push_refuses_when_full();
  test_remove_and_raise_keep_the_order();
  test_stats_are_reset_on_demand();
  test_format_is_stable_and_readable();
  test_format_truncates_instead_of_overflowing();
}

}  // namespace

int main() {
  std::printf("shell input keymaps\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
