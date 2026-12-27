// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the theme reader and the application's self-check: the first thing in this tree that is a
// *program* rather than a library, and the checks it makes about its own bytes.
//
// The claims: the reader returns exactly what the writer put in (round trip over every assignment),
// a short image is refused instead of read past its end, an unterminated name is a finding and not a
// string_view into the next field, the self-check passes on a theme this build wrote and fails - with
// a sentence naming the reason - on every way the file can be wrong: truncated, foreign, one byte
// changed, missing, or a directory.
//
// Run: make -C sculper/tests test

#include "../app/self_check.h"

#include <sculper/btheme_assignments.h>
#include <sculper/btheme_offsets.h>
#include <sculper/btheme_reader.h>
#include <sculper/btheme_writer.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using sculper::app::run_self_check;
using sculper::app::SelfCheckReport;
using sculper::theme::kBThemeAssignments;
using sculper::theme::kBThemeNameCapacity;
using sculper::theme::kBThemeNameOffset;
using sculper::theme::kBThemeSize;
using sculper::theme::kThemeName;
using sculper::theme::read_theme_file;
using sculper::theme::ThemeVerdict;
using sculper::theme::ThemeView;
using sculper::theme::verdict_name;
using sculper::theme::write_theme;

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

namespace fs = std::filesystem;

struct Scratch {
  fs::path directory;

  Scratch() {
    std::error_code error;
    directory = fs::temp_directory_path(error) /
                ("sculper-app-" + std::to_string(static_cast<unsigned long>(counter())));
    fs::create_directories(directory, error);
  }
  ~Scratch() {
    std::error_code error;
    fs::remove_all(directory, error);
  }
  static int counter() {
    static int value = 0;
    return ++value;
  }

  std::string write(const std::string& name, const std::vector<std::uint8_t>& bytes) const {
    const fs::path path = directory / name;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    return path.string();
  }
};

std::vector<std::uint8_t> theme_bytes(const char* name = kThemeName) {
  std::vector<std::uint8_t> bytes(kBThemeSize, 0);
  const auto result = write_theme(bytes, name);
  if (!result.ok()) std::printf("  note: the writer refused '%s'\n", result.failed_path.data());
  return bytes;
}

// ---- the reader ----------------------------------------------------------------------------

void test_the_reader_returns_what_the_writer_put_in() {
  const std::vector<std::uint8_t> bytes = theme_bytes();
  const ThemeView view = ThemeView::read(bytes, kThemeName);
  CHECK(view.ok());
  CHECK(view.verdict() == ThemeVerdict::kOk);
  CHECK(view.identity().name == kThemeName);
  CHECK(view.identity().terminated);
  CHECK(view.fields() == kBThemeAssignments.size());
  CHECK(view.out_of_range() == 0);

  // Every assignment, not a sample of three: the table and the offsets are generated, so a drift
  // anywhere is the failure mode, not a drift in the fields somebody happened to test.
  int mismatches = 0;
  for (const auto& assignment : kBThemeAssignments) {
    std::array<std::uint8_t, 4> colour{};
    if (!view.colour(assignment.path, &colour)) {
      ++mismatches;
      continue;
    }
    if (colour[0] != assignment.r || colour[1] != assignment.g || colour[2] != assignment.b ||
        colour[3] != assignment.a) {
      ++mismatches;
    }
  }
  std::printf("  note: %zu assignments read back, %d mismatch(es)\n", kBThemeAssignments.size(),
              mismatches);
  CHECK(mismatches == 0);
}

void test_a_short_image_is_refused() {
  const std::vector<std::uint8_t> bytes(kBThemeSize - 1, 0);
  const ThemeView view = ThemeView::read(bytes, "");
  CHECK(!view.ok());
  CHECK(view.verdict() == ThemeVerdict::kTooSmall);
  CHECK(view.fields() == 0);
  // Nothing is read: a colour query on an invalid view answers false instead of a value from
  // whatever follows the buffer.
  std::array<std::uint8_t, 4> colour{1, 2, 3, 4};
  CHECK(!view.colour(kBThemeAssignments.front().path, &colour));
  check(colour[0] == 1 && colour[1] == 2 && colour[2] == 3 && colour[3] == 4,
        "an invalid view does not touch the caller's colour", __LINE__);
}

void test_an_unterminated_name_is_a_finding() {
  std::vector<std::uint8_t> bytes = theme_bytes();
  std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(kBThemeNameOffset),
            bytes.begin() + static_cast<std::ptrdiff_t>(kBThemeNameOffset + kBThemeNameCapacity),
            static_cast<std::uint8_t>('x'));
  const ThemeView view = ThemeView::read(bytes, "");
  CHECK(!view.ok());
  CHECK(view.verdict() == ThemeVerdict::kNameUnterminated);
  CHECK(view.identity().name.size() == kBThemeNameCapacity);
}

void test_a_foreign_theme_is_recognised_as_foreign() {
  const std::vector<std::uint8_t> bytes = theme_bytes("Somebody Else's Dark");
  const ThemeView view = ThemeView::read(bytes, kThemeName);
  CHECK(!view.ok());
  CHECK(view.verdict() == ThemeVerdict::kWrongName);
  // The same bytes with no expectation are a perfectly good theme.
  CHECK(ThemeView::read(bytes, "").ok());
}

void test_an_unknown_path_has_no_colour() {
  const std::vector<std::uint8_t> bytes = theme_bytes();
  const ThemeView view = ThemeView::read(bytes, kThemeName);
  std::array<std::uint8_t, 4> colour{};
  CHECK(!view.colour("no.such.field", &colour));
  CHECK(!view.colour("", &colour));
}

void test_every_verdict_names_itself() {
  const ThemeVerdict values[] = {ThemeVerdict::kOk,        ThemeVerdict::kTooSmall,
                                 ThemeVerdict::kNoName,    ThemeVerdict::kNameUnterminated,
                                 ThemeVerdict::kWrongName, ThemeVerdict::kOutOfRange};
  std::vector<std::string> names;
  for (const ThemeVerdict value : values) {
    const std::string name(verdict_name(value));
    CHECK(!name.empty());
    names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  CHECK(std::unique(names.begin(), names.end()) == names.end());
  CHECK(names.size() == 6);
}

// ---- the self-check ------------------------------------------------------------------------

void test_a_theme_this_build_wrote_passes() {
  Scratch scratch;
  const std::string path = scratch.write("btheme.bin", theme_bytes());
  const SelfCheckReport report = run_self_check(path);
  for (const auto& line : report.checks) {
    if (!line.ok) std::printf("  note: failing check: %s\n", line.text.c_str());
  }
  CHECK(report.ok);
  CHECK(report.checks.size() == 7);  // six for the theme, one for the font
  CHECK(report.summary().find("7 of 7") != std::string::npos);
}

void test_a_truncated_theme_fails_with_a_sentence() {
  Scratch scratch;
  const std::vector<std::uint8_t> full = theme_bytes();
  const std::vector<std::uint8_t> cut(full.begin(), full.end() - 8);
  const std::string path = scratch.write("cut.bin", cut);
  const SelfCheckReport report = run_self_check(path);
  CHECK(!report.ok);
  CHECK(report.summary().find("15568") != std::string::npos);
}

void test_one_changed_byte_is_found_and_located() {
  Scratch scratch;
  std::vector<std::uint8_t> bytes = theme_bytes();
  // Change the first colour in the table and nothing else.
  const auto& first = kBThemeAssignments.front();
  const std::size_t offset = sculper::theme::offsets::offset_of(first.path);
  bytes[offset] = static_cast<std::uint8_t>(bytes[offset] ^ 0xffu);
  const std::string path = scratch.write("changed.bin", bytes);
  const SelfCheckReport report = run_self_check(path);
  CHECK(!report.ok);
  const std::string summary = report.summary();
  CHECK(summary.find("differ") != std::string::npos);
  // The offset is named: "1 byte(s), first at offset 2248" is a diagnosis, "bytes differ" is not.
  CHECK(summary.find(std::to_string(offset)) != std::string::npos);
  std::printf("  note: %s\n", summary.c_str());
}

void test_a_foreign_theme_fails_the_name_check() {
  Scratch scratch;
  const std::string path = scratch.write("foreign.bin", theme_bytes("Blender Dark"));
  const SelfCheckReport report = run_self_check(path);
  CHECK(!report.ok);
  CHECK(report.summary().find("not this application") != std::string::npos);
}

void test_a_missing_theme_fails_without_a_stack_trace() {
  Scratch scratch;
  const SelfCheckReport missing =
      run_self_check((scratch.directory / "nowhere.bin").string());
  CHECK(!missing.ok);
  CHECK(missing.summary().find("cannot open") != std::string::npos);

  // An empty path is the build without a theme, and that is a failure with its own sentence.
  const SelfCheckReport absent = run_self_check("");
  CHECK(!absent.ok);
  CHECK(absent.summary().find("no theme file") != std::string::npos);
}

void test_a_directory_is_an_error_and_not_an_exception() {
  // Opening a directory succeeds and the first read throws (`std::__ios_failure` on libstdc++). A
  // self-check that dies there reports nothing at all, which is worse than a wrong answer.
  Scratch scratch;
  std::vector<std::uint8_t> bytes;
  std::string error;
  CHECK(!read_theme_file(scratch.directory.string(), &bytes, &error));
  CHECK(!error.empty());
  // Named, not implied: the message says what it is, on all three platforms (Linux throws from the
  // stream, macOS and Windows return zero bytes - the pre-check is what makes them agree).
  CHECK(error.find("directory") != std::string::npos);
  const SelfCheckReport report = run_self_check(scratch.directory.string());
  CHECK(!report.ok);
  CHECK(report.summary().find("cannot read") != std::string::npos);
}

void test_a_file_that_is_not_a_theme_fails_at_the_size_check() {
  Scratch scratch;
  const std::string path = scratch.write("junk.bin", {1, 2, 3, 4});
  const SelfCheckReport report = run_self_check(path);
  CHECK(!report.ok);
  CHECK(report.summary().find("size") != std::string::npos);
}

void test_the_font_is_checked_and_a_missing_one_is_named() {
  // The font is the second file a frame cannot work without, and its absence used to be silent: the
  // window drew, and nobody could tell a build without an atlas from a design that had no text.
  Scratch scratch;
  const std::string theme = scratch.write("btheme.bin", theme_bytes());

  const SelfCheckReport missing =
      run_self_check(theme, (scratch.directory / "nowhere.ttf").string());
  CHECK(!missing.ok);
  CHECK(missing.summary().find("cannot open") != std::string::npos);

  const std::string junk = scratch.write("junk.ttf", {1, 2, 3, 4});
  const SelfCheckReport broken = run_self_check(theme, junk);
  CHECK(!broken.ok);
  CHECK(broken.summary().find("not a usable TrueType") != std::string::npos);
  // The theme checks still ran: one bad file does not hide the verdict on the others.
  CHECK(broken.checks.size() == 7);

  // And the file this build ships, when it is next to the suite. A checkout without the asset is a
  // green suite with one line saying so, not a red one about a file that was never there.
  const std::string shipped = sculper::app::default_font_path();
  if (!shipped.empty()) {
    const SelfCheckReport report = run_self_check(theme, shipped);
    CHECK(report.ok);
    CHECK(report.summary().find("7 of 7") != std::string::npos);
    bool font_line = false;
    for (const auto& line : report.checks) {
      if (line.text.find("glyph(s)") != std::string::npos) font_line = true;
    }
    CHECK(font_line);
    std::printf("  note: %s\n", report.summary().c_str());
  }
}

void run_all() {
  test_the_reader_returns_what_the_writer_put_in();
  test_a_short_image_is_refused();
  test_an_unterminated_name_is_a_finding();
  test_a_foreign_theme_is_recognised_as_foreign();
  test_an_unknown_path_has_no_colour();
  test_every_verdict_names_itself();
  test_a_theme_this_build_wrote_passes();
  test_a_truncated_theme_fails_with_a_sentence();
  test_one_changed_byte_is_found_and_located();
  test_a_foreign_theme_fails_the_name_check();
  test_a_missing_theme_fails_without_a_stack_trace();
  test_a_directory_is_an_error_and_not_an_exception();
  test_a_file_that_is_not_a_theme_fails_at_the_size_check();
  test_the_font_is_checked_and_a_missing_one_is_named();
}

}  // namespace

int main() {
  std::printf("app self-check\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
