// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the gesture state machine.
//
// The interesting part of a dispatcher is not the happy path, it is the sequence nobody writes a
// test for: a drag that must not also be a click, a second click that arrives late, a double click
// whose second click lands twenty pixels away, a release with no press. Every one of those is a
// real bug report somewhere, and all of them are a few lines here.
// Run: make -C sculper/tests test

#include "../shell/input/dispatch.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using sculper::shell::input::Binding;
using sculper::shell::input::DispatchConfig;
using sculper::shell::input::Dispatcher;
using sculper::shell::input::distance_squared;
using sculper::shell::input::Event;
using sculper::shell::input::EventKind;
using sculper::shell::input::Gesture;
using sculper::shell::input::kCtrl;
using sculper::shell::input::Key;
using sculper::shell::input::Keymap;
using sculper::shell::input::KeymapStack;
using sculper::shell::input::KeyValue;
using sculper::shell::input::MatchKind;
using sculper::shell::input::ModifierMask;
using sculper::shell::input::Outcome;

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

/// Records everything the dispatcher emits, in order.
struct Recorder {
  std::vector<Event> events;

  static void sink(void* context, const Event& event) {
    static_cast<Recorder*>(context)->events.push_back(event);
  }

  void attach(Dispatcher& dispatcher) { dispatcher.set_sink(&Recorder::sink, this); }
  std::size_t size() const { return events.size(); }
  const Event& at(std::size_t index) const { return events[index]; }
  void clear() { events.clear(); }
  std::size_t count(EventKind kind, Gesture gesture) const {
    std::size_t found = 0;
    for (const Event& event : events) {
      if (event.kind == kind && event.gesture == gesture) ++found;
    }
    return found;
  }
};

Event press(std::int32_t x, std::int32_t y, double time_ms, Key button = Key::MouseLeft,
            ModifierMask mods = 0) {
  Event event;
  event.kind = EventKind::PointerPress;
  event.key = button;
  event.mods = mods;
  event.x = x;
  event.y = y;
  event.time_ms = time_ms;
  return event;
}

Event release(std::int32_t x, std::int32_t y, double time_ms, Key button = Key::MouseLeft) {
  Event event = press(x, y, time_ms, button);
  event.kind = EventKind::PointerRelease;
  return event;
}

Event move(std::int32_t x, std::int32_t y, double time_ms, Key button = Key::MouseLeft) {
  Event event = press(x, y, time_ms, button);
  event.kind = EventKind::PointerMove;
  return event;
}

// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

void test_distance_is_exact_integers() {
  CHECK(distance_squared(0, 0, 0, 0) == 0);
  CHECK(distance_squared(0, 0, 3, 4) == 25);      // the 3-4-5 triangle, no float involved
  CHECK(distance_squared(3, 4, 0, 0) == 25);      // symmetric
  CHECK(distance_squared(-3, -4, 0, 0) == 25);
  CHECK(distance_squared(0, 0, 4, 0) == 16);
  // Far corners of a big surface must not overflow into a negative number.
  CHECK(distance_squared(-30000, -30000, 30000, 30000) == 0x7FFFFFFF);
}

// ---------------------------------------------------------------------------------------------
// Press, release, click
// ---------------------------------------------------------------------------------------------

void test_a_press_goes_out_immediately() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  CHECK(dispatcher.feed(press(10, 20, 0.0)) == 1);
  CHECK(recorder.size() == 1);
  CHECK(recorder.at(0).kind == EventKind::PointerPress);
  CHECK(recorder.at(0).gesture == Gesture::None);
  CHECK(recorder.at(0).x == 10 && recorder.at(0).y == 20);
  CHECK(dispatcher.button_down(Key::MouseLeft));
}

void test_a_short_release_is_a_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 20, 0.0));
  dispatcher.feed(release(11, 21, 40.0));  // one pixel of hand tremor is still a click
  CHECK(recorder.count(EventKind::PointerRelease, Gesture::Click) == 1);
  CHECK(dispatcher.stats().clicks == 1);
  CHECK(!dispatcher.button_down(Key::MouseLeft));
  CHECK(dispatcher.click_count() == 1);
}

void test_a_release_without_a_press_is_forwarded_but_not_a_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  CHECK(dispatcher.feed(release(0, 0, 5.0)) == 1);
  CHECK(recorder.size() == 1);
  CHECK(recorder.at(0).gesture == Gesture::None);  // no click invented out of nothing
  CHECK(dispatcher.stats().clicks == 0);
}

// ---------------------------------------------------------------------------------------------
// Drags
// ---------------------------------------------------------------------------------------------

void test_crossing_the_threshold_adds_a_drag_press() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(move(11, 11, 10.0));       // 1.4 px: below the 4 px threshold
  CHECK(recorder.count(EventKind::PointerPress, Gesture::Drag) == 0);
  CHECK(recorder.at(recorder.size() - 1).kind == EventKind::PointerMove);

  const std::uint8_t emitted = dispatcher.feed(move(30, 10, 20.0));  // 20 px: over it
  CHECK(emitted == 2);  // the drag press and the motion that caused it
  CHECK(recorder.at(recorder.size() - 2).gesture == Gesture::Drag);
  CHECK(recorder.at(recorder.size() - 2).kind == EventKind::PointerPress);
  CHECK(recorder.at(recorder.size() - 1).kind == EventKind::PointerMove);
  CHECK(dispatcher.stats().drags == 1);

  // The drag is announced once; further motion is only motion.
  dispatcher.feed(move(60, 10, 30.0));
  CHECK(dispatcher.stats().drags == 1);
  CHECK(recorder.count(EventKind::PointerPress, Gesture::Drag) == 1);
}

void test_a_drag_is_not_a_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(0, 0, 0.0));
  dispatcher.feed(move(40, 0, 10.0));
  dispatcher.feed(release(40, 0, 20.0));
  CHECK(recorder.count(EventKind::PointerRelease, Gesture::None) == 1);
  CHECK(recorder.count(EventKind::PointerRelease, Gesture::Click) == 0);
  CHECK(dispatcher.stats().clicks == 0);
  CHECK(dispatcher.click_count() == 0);
}

void test_the_threshold_is_configurable() {
  DispatchConfig config;
  config.drag_threshold_px = 1;
  Dispatcher dispatcher(config);
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(0, 0, 0.0));
  dispatcher.feed(move(1, 0, 5.0));  // exactly at the threshold counts as crossed
  CHECK(recorder.count(EventKind::PointerPress, Gesture::Drag) == 1);
}

void test_two_buttons_drag_independently() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(0, 0, 0.0, Key::MouseLeft));
  dispatcher.feed(move(30, 0, 10.0, Key::MouseLeft));
  dispatcher.feed(press(0, 0, 12.0, Key::MouseRight));
  dispatcher.feed(move(0, 30, 20.0, Key::MouseRight));
  CHECK(dispatcher.stats().drags == 2);
  CHECK(recorder.count(EventKind::PointerPress, Gesture::Drag) == 2);
  CHECK(dispatcher.button_down(Key::MouseLeft));
  CHECK(dispatcher.button_down(Key::MouseRight));
}

// ---------------------------------------------------------------------------------------------
// Double clicks
// ---------------------------------------------------------------------------------------------

void test_a_second_click_in_time_and_place_is_a_double_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(release(10, 10, 50.0));
  dispatcher.feed(press(11, 11, 150.0));  // 100 ms later, one pixel away
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 1);
  CHECK(dispatcher.stats().double_clicks == 1);
  dispatcher.feed(release(11, 11, 190.0));
  // Both clicks of the pair are still clicks: click, click, double-click is the order every UI
  // produces, and a CLICK binding that fired only once would look broken.
  CHECK(recorder.at(recorder.size() - 1).gesture == Gesture::Click);
  CHECK(dispatcher.stats().clicks == 2);
}

void test_a_slow_second_click_is_a_separate_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(release(10, 10, 50.0));
  dispatcher.feed(press(10, 10, 500.0));  // 450 ms later: past the 350 ms interval
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 0);
  CHECK(dispatcher.stats().double_clicks == 0);
}

void test_a_second_click_far_away_is_a_separate_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(release(10, 10, 50.0));
  dispatcher.feed(press(40, 40, 100.0));  // 42 px away: not the same object
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 0);
}

void test_a_third_click_is_not_a_second_double_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(release(10, 10, 20.0));
  dispatcher.feed(press(10, 10, 40.0));   // the double click
  dispatcher.feed(release(10, 10, 60.0));
  dispatcher.feed(press(10, 10, 80.0));   // a third click in the same sequence
  dispatcher.feed(release(10, 10, 100.0));
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 1);
  CHECK(dispatcher.stats().double_clicks == 1);
  CHECK(dispatcher.stats().clicks == 3);  // every one of the three ended in a click
}

void test_a_drag_breaks_the_click_sequence() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(release(10, 10, 20.0));   // click 1
  dispatcher.feed(press(10, 10, 40.0));
  dispatcher.feed(move(60, 10, 60.0));      // ... which turns into a drag
  dispatcher.feed(release(60, 10, 80.0));
  dispatcher.feed(press(60, 10, 100.0));    // this must not be a double click
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 1);  // only the one above
  CHECK(dispatcher.stats().resets >= 1);
}

void test_time_going_backwards_never_produces_a_double_click() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 5000.0));
  dispatcher.feed(release(10, 10, 5010.0));
  dispatcher.feed(press(10, 10, 10.0));  // the platform clock was reset
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 0);
}

void test_double_click_settings_are_honoured() {
  DispatchConfig config;
  config.double_click_ms = 1000.0;
  config.double_click_px = 40;
  Dispatcher dispatcher(config);
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(10, 10, 0.0));
  dispatcher.feed(release(10, 10, 20.0));
  dispatcher.feed(press(45, 10, 900.0));  // 35 px and 880 ms: inside this configuration
  CHECK(recorder.count(EventKind::PointerPress, Gesture::DoubleClick) == 1);
}

// ---------------------------------------------------------------------------------------------
// Everything else passes through untouched
// ---------------------------------------------------------------------------------------------

void test_keys_wheel_and_text_are_not_gestures() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  Event keyboard = press(0, 0, 0.0, Key::S, kCtrl);
  keyboard.kind = EventKind::KeyPress;
  keyboard.gesture = Gesture::Drag;  // a stale gesture from the caller must not survive
  CHECK(dispatcher.feed(keyboard) == 1);
  CHECK(recorder.at(0).kind == EventKind::KeyPress);
  CHECK(recorder.at(0).gesture == Gesture::None);
  CHECK(recorder.at(0).mods == kCtrl);
  CHECK(dispatcher.button_down(Key::S) == false);  // keys are not pointer buttons

  Event notch = press(0, 0, 1.0, Key::WheelUp);
  notch.kind = EventKind::Wheel;
  notch.wheel = 1;
  CHECK(dispatcher.feed(notch) == 1);
  CHECK(recorder.at(recorder.size() - 1).key == Key::WheelUp);

  Event text;
  text.kind = EventKind::Text;
  text.codepoint = 'x';
  CHECK(dispatcher.feed(text) == 1);
  CHECK(recorder.at(recorder.size() - 1).codepoint == 'x');
}

void test_motion_without_a_button_is_forwarded() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  CHECK(dispatcher.feed(move(5, 5, 0.0)) == 1);
  CHECK(recorder.at(0).kind == EventKind::PointerMove);
  CHECK(dispatcher.stats().drags == 0);
}

// ---------------------------------------------------------------------------------------------
// The whole point: gestures reaching a keymap
// ---------------------------------------------------------------------------------------------

struct BindingFixture {
  Binding storage[8]{};
  Keymap keymap{"3D View", storage, 8};

  BindingFixture() {
    Binding select;
    select.key = Key::MouseLeft;
    select.value = KeyValue::Click;
    select.op = "view.select";
    (void)keymap.add(select);

    Binding transform;
    transform.key = Key::MouseLeft;
    transform.value = KeyValue::ClickDrag;
    transform.op = "view.translate";
    (void)keymap.add(transform);

    Binding rename;
    rename.key = Key::MouseLeft;
    rename.value = KeyValue::DoubleClick;
    rename.op = "outliner.rename";
    (void)keymap.add(rename);
  }
};

void test_a_click_invokes_the_click_binding() {
  BindingFixture fixture;
  KeymapStack stack;
  CHECK(stack.push(fixture.keymap));
  Dispatcher dispatcher;
  dispatcher.dispatch(press(0, 0, 0.0), stack);
  const Outcome outcome = dispatcher.dispatch(release(0, 0, 30.0), stack);
  CHECK(outcome.emitted == 1);
  CHECK(outcome.invoked == 1);
  CHECK(stack.stats().invoked == 1);
}

void test_a_drag_invokes_the_click_drag_binding() {
  BindingFixture fixture;
  KeymapStack stack;
  CHECK(stack.push(fixture.keymap));
  Dispatcher dispatcher;
  const Outcome press_outcome = dispatcher.dispatch(press(0, 0, 0.0), stack);
  CHECK(press_outcome.emitted == 1);
  CHECK(press_outcome.invoked == 0);  // nothing binds a plain press here
  const Outcome drag_outcome = dispatcher.dispatch(move(30, 0, 20.0), stack);
  CHECK(drag_outcome.emitted == 2);   // drag press + motion
  CHECK(drag_outcome.invoked == 1);   // the drag press invoked translate
  const Outcome release_outcome = dispatcher.dispatch(release(30, 0, 30.0), stack);
  CHECK(release_outcome.invoked == 0);  // a dragged release is not a click
}

void test_a_double_click_invokes_the_double_click_binding() {
  BindingFixture fixture;
  KeymapStack stack;
  CHECK(stack.push(fixture.keymap));
  Dispatcher dispatcher;
  dispatcher.dispatch(press(0, 0, 0.0), stack);
  dispatcher.dispatch(release(0, 0, 20.0), stack);
  const Outcome second = dispatcher.dispatch(press(1, 1, 100.0), stack);
  CHECK(second.invoked == 1);
  CHECK(stack.stats().invoked == 2);  // the first click and the double click
}

void test_a_disabled_binding_swallows_the_gesture() {
  BindingFixture fixture;
  fixture.keymap.at(0).enabled = false;  // view.select is blocked by a modal
  KeymapStack stack;
  CHECK(stack.push(fixture.keymap));
  Dispatcher dispatcher;
  dispatcher.dispatch(press(0, 0, 0.0), stack);
  const Outcome outcome = dispatcher.dispatch(release(0, 0, 20.0), stack);
  CHECK(outcome.swallowed == 1);
  CHECK(outcome.invoked == 0);
  CHECK(stack.stats().swallowed == 1);
}

void test_text_through_the_dispatcher_is_text() {
  BindingFixture fixture;
  KeymapStack stack;
  CHECK(stack.push(fixture.keymap));
  Dispatcher dispatcher;
  Event text;
  text.kind = EventKind::Text;
  text.codepoint = 'a';
  const Outcome outcome = dispatcher.dispatch(text, stack);
  CHECK(outcome.text == 1);
  CHECK(outcome.invoked == 0);
}

void test_the_previous_sink_survives_a_dispatch() {
  // `dispatch()` installs its own sink for the duration of one event. A caller that had its own
  // sink must get it back - otherwise a debug recorder silently stops after the first click.
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  BindingFixture fixture;
  KeymapStack stack;
  CHECK(stack.push(fixture.keymap));
  dispatcher.dispatch(press(0, 0, 0.0), stack);
  // `dispatch` routes to the keymap stack instead of the recorder - that is the point of it.
  CHECK(recorder.size() == 0);
  dispatcher.feed(press(0, 0, 0.0));
  CHECK(recorder.size() == 1);  // and the caller's sink is back
  dispatcher.feed(release(0, 0, 20.0));
  CHECK(recorder.size() == 2);
}

void test_stats_and_reset() {
  Dispatcher dispatcher;
  Recorder recorder;
  recorder.attach(dispatcher);
  dispatcher.feed(press(0, 0, 0.0));
  dispatcher.feed(move(20, 0, 10.0));
  dispatcher.feed(release(20, 0, 20.0));
  CHECK(dispatcher.stats().raw == 3);
  CHECK(dispatcher.stats().drags == 1);
  CHECK(dispatcher.stats().emitted == recorder.size());
  dispatcher.reset_stats();
  CHECK(dispatcher.stats().raw == 0);
  CHECK(dispatcher.stats().emitted == 0);
}

void run_all() {
  test_distance_is_exact_integers();
  test_a_press_goes_out_immediately();
  test_a_short_release_is_a_click();
  test_a_release_without_a_press_is_forwarded_but_not_a_click();
  test_crossing_the_threshold_adds_a_drag_press();
  test_a_drag_is_not_a_click();
  test_the_threshold_is_configurable();
  test_two_buttons_drag_independently();
  test_a_second_click_in_time_and_place_is_a_double_click();
  test_a_slow_second_click_is_a_separate_click();
  test_a_second_click_far_away_is_a_separate_click();
  test_a_third_click_is_not_a_second_double_click();
  test_a_drag_breaks_the_click_sequence();
  test_time_going_backwards_never_produces_a_double_click();
  test_double_click_settings_are_honoured();
  test_keys_wheel_and_text_are_not_gestures();
  test_motion_without_a_button_is_forwarded();
  test_a_click_invokes_the_click_binding();
  test_a_drag_invokes_the_click_drag_binding();
  test_a_double_click_invokes_the_double_click_binding();
  test_a_disabled_binding_swallows_the_gesture();
  test_text_through_the_dispatcher_is_text();
  test_the_previous_sink_survives_a_dispatch();
  test_stats_and_reset();
}

}  // namespace

int main() {
  std::printf("shell input dispatcher\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
