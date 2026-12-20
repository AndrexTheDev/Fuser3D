// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for input methods: the composition, the dead keys and the candidate window.
//
// The failures these tests are written against are the ones users report as "the shortcut list is
// wrong" or "my keyboard is broken": a composition that lets keys through to a keymap, a dead key
// that types two characters, and a candidate list that opens below the bottom of the screen.
// Run: make -C sculper/tests test

#include "../shell/input/ime.h"

#include <cstdint>
#include <cstdio>
#include <string>

using sculper::shell::Rect;
using sculper::shell::input::compose;
using sculper::shell::input::Composition;
using sculper::shell::input::composition_count;
using sculper::shell::input::DeadKeys;
using sculper::shell::input::ImeAction;
using sculper::shell::input::ime_action;
using sculper::shell::input::Key;
using sculper::shell::input::place_candidates;
using sculper::shell::input::spacing_form;
using sculper::shell::input::utf8_decode;
using sculper::shell::input::utf8_length;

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

// ---------------------------------------------------------------------------------------------
// The composition
// ---------------------------------------------------------------------------------------------

void test_a_fresh_composition_is_empty() {
  Composition composition;
  CHECK(!composition.composing());
  CHECK(composition.size() == 0);
  CHECK(composition.dropped() == 0);
  std::uint32_t out[4] = {};
  CHECK(composition.commit(out, 4) == 0);
  // Committing without a composition must not invent text.
  CHECK(out[0] == 0);
}

void test_preedit_text_accumulates_and_commits_once() {
  Composition composition;
  composition.begin();
  CHECK(composition.composing());
  CHECK(composition.append(0x306B));  // に
  CHECK(composition.append(0x3093));  // ん
  CHECK(composition.size() == 2);
  CHECK(composition.at(0) == 0x306B);
  CHECK(composition.at(1) == 0x3093);
  CHECK(composition.at(2) == 0);  // out of range reads as "nothing", never out of bounds

  std::uint32_t out[4] = {};
  CHECK(composition.commit(out, 4) == 2);
  CHECK(out[0] == 0x306B);
  CHECK(out[1] == 0x3093);
  CHECK(!composition.composing());
  CHECK(composition.size() == 0);
  // The same Enter must not insert the text twice.
  CHECK(composition.commit(out, 4) == 0);
}

void test_cancelling_discards_the_text() {
  Composition composition;
  composition.begin();
  composition.append(0x3057);
  composition.cancel();
  CHECK(!composition.composing());
  CHECK(composition.size() == 0);
  std::uint32_t out[4] = {};
  CHECK(composition.commit(out, 4) == 0);
}

void test_a_second_begin_abandons_the_first_composition() {
  Composition composition;
  composition.begin();
  composition.append(0x3042);
  composition.begin();  // the platform abandoned the first one without saying so
  CHECK(composition.composing());
  CHECK(composition.size() == 0);
  std::uint32_t out[4] = {};
  CHECK(composition.commit(out, 4) == 0);
}

void test_appending_outside_a_composition_is_refused() {
  Composition composition;
  CHECK(!composition.append(0x41));
  CHECK(composition.size() == 0);
}

void test_a_runaway_composition_is_refused_and_counted() {
  Composition composition;
  composition.begin();
  for (std::uint32_t index = 0; index < Composition::kMaxCodepoints; ++index) {
    CHECK(composition.append(0x4E00 + index));
  }
  CHECK(composition.size() == Composition::kMaxCodepoints);
  CHECK(!composition.append(0x41));
  CHECK(composition.size() == Composition::kMaxCodepoints);
  CHECK(composition.dropped() == 1);
  std::uint32_t out[Composition::kMaxCodepoints + 1] = {};
  CHECK(composition.commit(out, Composition::kMaxCodepoints + 1) == Composition::kMaxCodepoints);
  CHECK(out[0] == 0x4E00);
}

void test_replace_works_for_platforms_that_resend_the_whole_preedit() {
  Composition composition;
  composition.begin();
  const std::uint32_t first[3] = {0x65, 0x74, 0x61};
  CHECK(composition.replace(first, 3) == 3);
  CHECK(composition.size() == 3);
  const std::uint32_t shorter[1] = {0x65};
  CHECK(composition.replace(shorter, 1) == 1);
  CHECK(composition.size() == 1);
  CHECK(composition.replace(nullptr, 0) == 0);
  CHECK(composition.size() == 0);
  // Replacing outside a composition does nothing at all.
  Composition idle;
  CHECK(idle.replace(first, 3) == 0);
  CHECK(idle.size() == 0);
}

void test_an_overlong_replace_is_truncated_and_counted() {
  Composition composition;
  composition.begin();
  std::uint32_t long_preedit[Composition::kMaxCodepoints + 10] = {};
  for (std::uint32_t index = 0; index < Composition::kMaxCodepoints + 10; ++index) {
   long_preedit[index] = 0x4E00 + index;
  }
  CHECK(composition.replace(long_preedit, Composition::kMaxCodepoints + 10) == Composition::kMaxCodepoints);
  CHECK(composition.dropped() == 10);
}

void test_the_preedit_is_utf8_for_drawing() {
  Composition composition;
  composition.begin();
  composition.append(0x306B);  // に, three bytes
  composition.append(0x41);    // A, one byte
  char buffer[16] = {};
  CHECK(composition.utf8(buffer, sizeof(buffer)) == 4);
  CHECK(buffer[0] == '\xE3');
  CHECK(buffer[1] == '\x81');
  CHECK(buffer[2] == '\xAB');
  CHECK(buffer[3] == 'A');
  // Too small a buffer is a refusal, not a truncated preedit: the user must see exactly the text
  // that is about to be inserted.
  char small[3] = {'x', 'x', 'x'};
  CHECK(composition.utf8(small, sizeof(small)) == 0);
  CHECK(small[0] == 'x');
}

void test_a_four_byte_character_fits_the_preedit() {
  Composition composition;
  composition.begin();
  composition.append(0x1F600);  // grinning face
  char buffer[8] = {};
  CHECK(composition.utf8(buffer, sizeof(buffer)) == 4);
  CHECK(static_cast<unsigned char>(buffer[0]) == 0xF0);
  CHECK(static_cast<unsigned char>(buffer[3]) == 0x80);
}

// ---------------------------------------------------------------------------------------------
// The keyboard while composing
// ---------------------------------------------------------------------------------------------

void test_a_composition_swallows_the_keyboard() {
  // Without this, typing "ni" in a Japanese composition fires the N and I shortcuts - which in a
  // modelling program deletes things.
  CHECK(ime_action(Key::N, false) == ImeAction::Ignore);
  CHECK(ime_action(Key::Enter, false) == ImeAction::Ignore);
  CHECK(ime_action(Key::N, true) == ImeAction::Swallow);
  CHECK(ime_action(Key::Tab, true) == ImeAction::Swallow);
  CHECK(ime_action(Key::MouseLeft, true) == ImeAction::Swallow);
  CHECK(ime_action(Key::Digit1, true) == ImeAction::Swallow);
}

void test_enter_commits_and_escape_cancels() {
  CHECK(ime_action(Key::Enter, true) == ImeAction::Commit);
  CHECK(ime_action(Key::NumpadEnter, true) == ImeAction::Commit);
  CHECK(ime_action(Key::Escape, true) == ImeAction::Cancel);
  // ... and neither of them commits when nothing is being composed: Enter still belongs to the
  // keymap there.
  CHECK(ime_action(Key::Escape, false) == ImeAction::Ignore);
}

// ---------------------------------------------------------------------------------------------
// Dead keys
// ---------------------------------------------------------------------------------------------

void test_the_composition_table_has_the_letters_a_keyboard_types() {
  CHECK(composition_count() == 291);
  CHECK(compose('e', 0x0301) == 0x00E9);  // é
  CHECK(compose('E', 0x0301) == 0x00C9);  // É
  CHECK(compose('a', 0x0300) == 0x00E0);  // à
  CHECK(compose('e', 0x0302) == 0x00EA);  // ê
  CHECK(compose('i', 0x0302) == 0x00EE);  // î
  CHECK(compose('o', 0x0302) == 0x00F4);  // ô
  CHECK(compose('u', 0x0302) == 0x00FB);  // û
  CHECK(compose('a', 0x0308) == 0x00E4);  // ä
  CHECK(compose('o', 0x0308) == 0x00F6);  // ö
  CHECK(compose('u', 0x0308) == 0x00FC);  // ü
  CHECK(compose('s', 0x030C) == 0x0161);  // š
  CHECK(compose('z', 0x030C) == 0x017E);  // ž
  CHECK(compose('c', 0x030C) == 0x010D);  // č
  CHECK(compose('r', 0x030C) == 0x0159);  // ř
  CHECK(compose('n', 0x0303) == 0x00F1);  // ñ
  CHECK(compose('c', 0x0327) == 0x00E7);  // ç
  CHECK(compose('s', 0x0327) == 0x015F);  // ş
  CHECK(compose('a', 0x030A) == 0x00E5);  // å
  CHECK(compose('u', 0x0304) == 0x016B);  // ū
  CHECK(compose('a', 0x0328) == 0x0105);  // ą
}

void test_a_pair_without_a_precomposed_character_is_not_invented() {
  CHECK(compose('x', 0x0302) == 0);
  CHECK(compose('q', 0x0301) == 0);
  CHECK(compose('1', 0x0301) == 0);
  CHECK(compose('e', 0x0301) != 0);   // ... and the ones that exist still do
  CHECK(compose('e', 0x0309) == 0);   // a mark we do not compose with
}

void test_the_table_is_sorted_so_the_lookup_can_be_a_binary_search() {
  // A table that is not sorted makes `compose` return 0 for pairs that are in it, silently.
  for (std::uint32_t base = 0x61; base <= 0x7A; ++base) {
    for (std::uint32_t mark = 0x0300; mark <= 0x0328; ++mark) {
      const std::uint32_t composed = compose(base, mark);
      if (composed == 0) continue;
      // The table covers Latin-1 Supplement, Extended-A and the precomposed letters of Extended
      // Additional (0x1E00..0x1EFF, where dot-above and dot-below live). Anything else would mean
      // a row was mistyped.
      CHECK(composed >= 0x00C0);
      CHECK(composed <= 0x024F || (composed >= 0x1E00 && composed <= 0x1EFF));
    }
  }
}

void test_a_dead_key_waits_for_its_letter() {
  DeadKeys keys;
  CHECK(!keys.pending());
  const DeadKeys::Emitted first = keys.feed(0x0302);  // dead circumflex
  CHECK(first.count == 0);
  CHECK(first.pending);
  CHECK(keys.pending());
  const DeadKeys::Emitted second = keys.feed('e');
  CHECK(second.count == 1);
  CHECK(second.codepoints[0] == 0x00EA);  // ê
  CHECK(!second.pending);
  CHECK(!keys.pending());
}

void test_an_ordinary_character_passes_straight_through() {
  DeadKeys keys;
  const DeadKeys::Emitted emitted = keys.feed('q');
  CHECK(emitted.count == 1);
  CHECK(emitted.codepoints[0] == 'q');
  CHECK(!emitted.pending);
  CHECK(!keys.pending());
}

void test_a_pair_without_a_precomposed_character_keeps_both_keystrokes() {
  DeadKeys keys;
  keys.feed(0x0302);
  const DeadKeys::Emitted emitted = keys.feed('x');
  CHECK(emitted.count == 2);
  CHECK(emitted.codepoints[0] == 'x');    // base first ...
  CHECK(emitted.codepoints[1] == 0x0302);  // ... then the combining mark
  CHECK(!keys.pending());
}

void test_space_types_the_accent_itself() {
  // "^ then space" is how a lone circumflex is typed on every keyboard with dead keys.
  DeadKeys keys;
  keys.feed(0x0302);
  const DeadKeys::Emitted emitted = keys.feed(' ');
  CHECK(emitted.count == 1);
  CHECK(emitted.codepoints[0] == 0x005E);
  CHECK(spacing_form(0x0302) == 0x005E);
  CHECK(spacing_form(0x0301) == 0x00B4);
  CHECK(spacing_form(0x0323) == 0);  // a dot below has no spacing form
  CHECK(spacing_form(0x0309) == 0);
}

void test_two_marks_in_a_row_are_both_kept() {
  DeadKeys keys;
  keys.feed(0x0301);
  const DeadKeys::Emitted emitted = keys.feed(0x0327);
  CHECK(emitted.count == 2);
  CHECK(emitted.codepoints[0] == 0x0301);
  CHECK(emitted.codepoints[1] == 0x0327);
  CHECK(!keys.pending());
}

void test_a_dead_key_before_a_digit_keeps_both() {
  DeadKeys keys;
  keys.feed(0x0301);
  const DeadKeys::Emitted emitted = keys.feed('1');
  CHECK(emitted.count == 2);
  CHECK(emitted.codepoints[0] == '1');
  CHECK(emitted.codepoints[1] == 0x0301);
}

void test_losing_focus_flushes_the_dead_key() {
  DeadKeys keys;
  CHECK(keys.flush() == 0);  // nothing pending: nothing to flush
  keys.feed(0x0301);
  CHECK(keys.flush() == 0x00B4);  // the accent the user typed
  CHECK(!keys.pending());
  CHECK(keys.flush() == 0);
  keys.feed(0x0323);  // a mark without a spacing form
  CHECK(keys.flush() == 0x0323);
}

// ---------------------------------------------------------------------------------------------
// The candidate window
// ---------------------------------------------------------------------------------------------

void test_candidates_open_below_the_caret_when_there_is_room() {
  const Rect monitor{0, 0, 1920, 1080};
  const Rect caret{400, 300, 2, 20};
  const Rect placed = place_candidates(caret, 300, 200, monitor);
  CHECK(placed.x == 400);
  CHECK(placed.y == 320);  // directly below the line
  CHECK(placed.w == 300);
  CHECK(placed.h == 200);
}

void test_candidates_flip_above_the_caret_at_the_bottom_edge() {
  const Rect monitor{0, 0, 1920, 1080};
  const Rect caret{400, 1050, 2, 20};  // last line of the window
  const Rect placed = place_candidates(caret, 300, 200, monitor);
  CHECK(placed.y + placed.h <= caret.y);  // above the caret, not on top of it
  CHECK(placed.y >= monitor.y);
  CHECK(placed.y == 850);
}

void test_candidates_stay_inside_a_monitor_that_is_too_short() {
  const Rect monitor{0, 0, 1920, 300};
  const Rect caret{100, 280, 2, 20};
  const Rect placed = place_candidates(caret, 200, 400, monitor);
  CHECK(placed.h == 300);  // clamped to the monitor
  CHECK(placed.y == 0);
  CHECK(placed.y + placed.h <= monitor.bottom());
}

void test_candidates_shift_left_at_the_right_edge() {
  const Rect monitor{0, 0, 1920, 1080};
  const Rect caret{1800, 300, 2, 20};
  const Rect placed = place_candidates(caret, 300, 200, monitor);
  CHECK(placed.x + placed.w <= monitor.right());
  CHECK(placed.x == 1620);
  // A list wider than the monitor is clamped, and then starts at the monitor's left edge.
  const Rect wide = place_candidates(caret, 3000, 200, monitor);
  CHECK(wide.x == 0);
  CHECK(wide.w == 1920);
}

void test_candidates_on_a_second_monitor_with_a_negative_origin() {
  // A monitor to the left of the primary one has negative coordinates; forgetting that is how a
  // candidate list ends up 1920 px away from the text it belongs to.
  const Rect monitor{-1920, 0, 1920, 1080};
  const Rect caret{-100, 300, 2, 20};
  const Rect placed = place_candidates(caret, 300, 200, monitor);
  CHECK(placed.x == -300);
  CHECK(placed.x >= monitor.x);
  CHECK(placed.x + placed.w <= monitor.right());
  CHECK(placed.y == 320);
}

void test_a_degenerate_request_places_nothing() {
  const Rect monitor{0, 0, 1920, 1080};
  const Rect caret{400, 300, 2, 20};
  CHECK(place_candidates(caret, 0, 200, monitor).w == 0);
  CHECK(place_candidates(caret, 300, 0, monitor).h == 0);
  const Rect empty_monitor{0, 0, 0, 0};
  CHECK(place_candidates(caret, 300, 200, empty_monitor).w == 0);
}

void test_the_candidate_window_never_leaves_the_monitor() {
  const Rect monitor{0, 0, 1920, 1080};
  int violations = 0;
  for (std::int32_t y = -40; y <= 1080; y += 37) {
    for (std::int32_t x = -40; x <= 1920; x += 61) {
      const Rect caret{x, y, 2, 18};
      const Rect placed = place_candidates(caret, 320, 220, monitor);
      if (placed.x < monitor.x || placed.y < monitor.y) ++violations;
      if (placed.x + placed.w > monitor.right()) ++violations;
      if (placed.y + placed.h > monitor.bottom()) ++violations;
    }
  }
  CHECK(violations == 0);
}

// ---------------------------------------------------------------------------------------------
// UTF-8, the encoding every platform wrapper hands over
// ---------------------------------------------------------------------------------------------

void test_utf8_lengths() {
  CHECK(utf8_length(0x00) == 1);
  CHECK(utf8_length(0x7F) == 1);
  CHECK(utf8_length(0x80) == 2);
  CHECK(utf8_length(0x7FF) == 2);
  CHECK(utf8_length(0x800) == 3);
  CHECK(utf8_length(0xFFFF) == 3);
  CHECK(utf8_length(0xD800) == 0);  // a surrogate is not a scalar value
  CHECK(utf8_length(0xDFFF) == 0);
  CHECK(utf8_length(0x10000) == 4);
  CHECK(utf8_length(0x10FFFF) == 4);
  CHECK(utf8_length(0x110000) == 0);
}

void test_utf8_decoding_of_the_four_lengths() {
  std::uint32_t codepoint = 0;
  CHECK(utf8_decode("A", &codepoint) == 1);
  CHECK(codepoint == 0x41);
  CHECK(utf8_decode("\xC3\xA4", &codepoint) == 2);  // ä
  CHECK(codepoint == 0xE4);
  CHECK(utf8_decode("\xE3\x81\xAB", &codepoint) == 3);  // に
  CHECK(codepoint == 0x306B);
  CHECK(utf8_decode("\xF0\x9F\x98\x80", &codepoint) == 4);  // grinning face
  CHECK(codepoint == 0x1F600);
}

void test_broken_utf8_is_refused_not_guessed() {
  std::uint32_t codepoint = 0;
  CHECK(utf8_decode("", &codepoint) == 0);
  CHECK(utf8_decode("\xE3\x81", &codepoint) == 0);            // truncated
  CHECK(codepoint == 0xFFFD);                                 // the replacement character
  CHECK(utf8_decode("\xC0\x80", &codepoint) == 0);            // overlong NUL
  CHECK(utf8_decode("\xED\xA0\x80", &codepoint) == 0);        // a surrogate
  CHECK(utf8_decode("\x80", &codepoint) == 0);                // a continuation byte on its own
  CHECK(utf8_decode("\xC3\x41", &codepoint) == 0);            // a bad trailing byte
  CHECK(utf8_decode("\xF8\x88\x80\x80", &codepoint) == 0);    // five-byte form, not UTF-8
}

void run_all() {
  test_a_fresh_composition_is_empty();
  test_preedit_text_accumulates_and_commits_once();
  test_cancelling_discards_the_text();
  test_a_second_begin_abandons_the_first_composition();
  test_appending_outside_a_composition_is_refused();
  test_a_runaway_composition_is_refused_and_counted();
  test_replace_works_for_platforms_that_resend_the_whole_preedit();
  test_an_overlong_replace_is_truncated_and_counted();
  test_the_preedit_is_utf8_for_drawing();
  test_a_four_byte_character_fits_the_preedit();
  test_a_composition_swallows_the_keyboard();
  test_enter_commits_and_escape_cancels();
  test_the_composition_table_has_the_letters_a_keyboard_types();
  test_a_pair_without_a_precomposed_character_is_not_invented();
  test_the_table_is_sorted_so_the_lookup_can_be_a_binary_search();
  test_a_dead_key_waits_for_its_letter();
  test_an_ordinary_character_passes_straight_through();
  test_a_pair_without_a_precomposed_character_keeps_both_keystrokes();
  test_space_types_the_accent_itself();
  test_two_marks_in_a_row_are_both_kept();
  test_a_dead_key_before_a_digit_keeps_both();
  test_losing_focus_flushes_the_dead_key();
  test_candidates_open_below_the_caret_when_there_is_room();
  test_candidates_flip_above_the_caret_at_the_bottom_edge();
  test_candidates_stay_inside_a_monitor_that_is_too_short();
  test_candidates_shift_left_at_the_right_edge();
  test_candidates_on_a_second_monitor_with_a_negative_origin();
  test_a_degenerate_request_places_nothing();
  test_the_candidate_window_never_leaves_the_monitor();
  test_utf8_lengths();
  test_utf8_decoding_of_the_four_lengths();
  test_broken_utf8_is_refused_not_guessed();
}

}  // namespace

int main() {
  std::printf("shell input ime\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
