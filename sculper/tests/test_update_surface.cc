// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the update panel as a view model: which facts it may show in which state, that progress
// only moves forward, that "ready" needs a verified signature, and that the buttons offered are the
// ones that would work. The drawing side is not tested here - it reads `line()`.
// Run: make -C sculper/tests test

#include "../app/update_surface.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using sculper::app::format_megabytes;
using sculper::app::PatchOffer;
using sculper::app::percent_of;
using sculper::app::phase_name;
using sculper::app::UpdatePhase;
using sculper::app::UpdateSurface;
using sculper::app::UpdateVersion;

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

bool contains(const char* haystack, const char* needle) {
  return std::strstr(haystack, needle) != nullptr;
}

UpdateVersion version(std::uint32_t major, std::uint32_t minor, std::uint32_t patch,
                      const char* label = "") {
  UpdateVersion value;
  value.major = major;
  value.minor = minor;
  value.patch = patch;
  value.set_label(label);
  return value;
}

constexpr std::uint64_t kMiB = 1024u * 1024u;

/// A surface that is checked, offered 0.9.0 with a 93 MB package, and downloading.
UpdateSurface downloading(std::uint64_t package = 93u * kMiB, PatchOffer patch = {}) {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.set_channel("stable");
  surface.checked_up_to_date();
  surface.offer(version(0, 9, 0), package, patch);
  surface.begin_download();
  return surface;
}

void test_the_panel_starts_without_an_opinion() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  CHECK(surface.phase() == UpdatePhase::Idle);
  CHECK(contains(surface.line(0), "No update check yet"));
  // Channel defaults to stable and is drawn, so a stable user can see what they are on.
  CHECK(contains(surface.line(0), "stable"));
  CHECK(std::strcmp(surface.action(0), "") == 0);
  surface.set_channel("beta");
  CHECK(contains(surface.line(0), "beta"));
}

void test_a_newer_version_is_offered_with_its_size() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.set_channel("stable");
  surface.offer(version(0, 9, 0), 93u * kMiB);
  CHECK(surface.phase() == UpdatePhase::Available);
  CHECK(surface.has_offer());
  CHECK(contains(surface.line(0), "Sculper 0.9.0 is available"));
  CHECK(contains(surface.full_text(), "93.0 MB"));
  CHECK(contains(surface.full_text(), "stable"));
  CHECK(surface.action_count() == 2);
  CHECK(std::strcmp(surface.action(0), "Download") == 0);
  CHECK(std::strcmp(surface.action(1), "Skip this version") == 0);
  // Nothing is downloaded yet, so nothing claims a percentage.
  CHECK(surface.percent() == 0);
  CHECK(!contains(surface.full_text(), "%"));
}

void test_an_offer_that_is_not_newer_is_refused_and_says_so() {
  UpdateSurface surface;
  surface.set_current(version(0, 9, 0));
  surface.offer(version(0, 9, 0), 10u * kMiB);
  CHECK(surface.phase() == UpdatePhase::UpToDate);
  CHECK(!surface.has_offer());
  CHECK(std::strcmp(surface.reason(), "not newer") == 0);
  CHECK(contains(surface.full_text(), "is up to date"));
  // A downgrade is the same refusal: a panel that offers 0.7.0 over 0.9.0 would undo work.
  surface.offer(version(0, 7, 0), 10u * kMiB);
  CHECK(surface.phase() == UpdatePhase::UpToDate);
  CHECK(!surface.has_offer());
}

void test_an_offer_without_a_size_is_refused() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.offer(version(0, 9, 0), 0);
  CHECK(!surface.has_offer());
  CHECK(std::strcmp(surface.reason(), "package size") == 0);
  // The phase did not become "available": there is nothing to download.
  CHECK(surface.phase() == UpdatePhase::Idle);
}

void test_a_patch_is_shown_with_what_it_saves() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  PatchOffer patch;
  patch.hops = 3;
  patch.bytes = 2u * kMiB;
  surface.offer(version(0, 9, 0), 93u * kMiB, patch);
  CHECK(surface.saved_bytes() == 91u * kMiB);
  CHECK(contains(surface.full_text(), "3 hops"));
  CHECK(contains(surface.full_text(), "2.0 MB instead of 93.0 MB"));
  CHECK(contains(surface.full_text(), "91.0 MB saved"));
}

void test_a_patch_that_costs_more_than_the_package_is_not_offered() {
  // The same rule the updater applies before a single byte is downloaded - kept in the panel too,
  // because a "98 % saved" that is really "-4 %" is worse than no patch at all.
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  PatchOffer patch;
  patch.hops = 6;
  patch.bytes = 120u * kMiB;
  surface.offer(version(0, 9, 0), 93u * kMiB, patch);
  CHECK(surface.has_offer());
  CHECK(surface.patch().hops == 0);
  CHECK(surface.saved_bytes() == 0);
  CHECK(std::strcmp(surface.reason(), "patch") == 0);
  CHECK(contains(surface.full_text(), "full package is offered"));
  CHECK(!contains(surface.full_text(), "hops"));
}

void test_progress_only_moves_forward_and_stops_at_the_end() {
  UpdateSurface surface = downloading();
  CHECK(surface.phase() == UpdatePhase::Downloading);
  surface.progress(10u * kMiB);
  CHECK(surface.done_bytes() == 10u * kMiB);
  CHECK(surface.percent() == 10);
  surface.progress(5u * kMiB);  // backwards: ignored, not drawn
  CHECK(surface.done_bytes() == 10u * kMiB);
  CHECK(surface.ignored_events() == 1);
  surface.progress(200u * kMiB);  // past the end: clamped
  CHECK(surface.done_bytes() == 93u * kMiB);
  CHECK(surface.percent() == 100);
  CHECK(contains(surface.full_text(), "93.0 MB of 93.0 MB"));
  CHECK(contains(surface.full_text(), "(100%)"));
  CHECK(surface.ignored_events() == 1);  // clamping is not an ignored event: it was drawn
}

void test_progress_outside_a_download_is_ignored_and_counted() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.progress(1u * kMiB);
  CHECK(surface.done_bytes() == 0);
  CHECK(surface.ignored_events() == 1);
  CHECK(surface.percent() == 0);  // and no division by the zero package size
}

void test_a_download_that_ends_early_is_a_size_failure() {
  UpdateSurface surface = downloading();
  surface.progress(93u * kMiB - 1);
  surface.finished(true);
  CHECK(surface.phase() == UpdatePhase::Failed);
  CHECK(std::strcmp(surface.reason(), "size") == 0);
  CHECK(contains(surface.line(0), "The update failed: size"));
}

void test_ready_requires_a_verified_signature() {
  UpdateSurface surface = downloading();
  surface.progress(93u * kMiB);
  surface.finished(false, "signtool verify refused x.exe");
  CHECK(surface.phase() == UpdatePhase::Failed);
  CHECK(std::strcmp(surface.reason(), "signature") == 0);
  CHECK(contains(surface.full_text(), "signtool verify refused"));
  // And the button that installs is not offered from there.
  CHECK(!surface.install());
  CHECK(std::strcmp(surface.action(0), "Retry") == 0);
}

void test_a_verified_download_becomes_ready() {
  UpdateSurface surface = downloading();
  surface.progress(93u * kMiB);
  surface.finished(true);
  CHECK(surface.phase() == UpdatePhase::Ready);
  CHECK(contains(surface.line(0), "ready to install on restart"));
  CHECK(contains(surface.full_text(), "signature verified"));
  CHECK(surface.action_count() == 2);
  CHECK(std::strcmp(surface.action(0), "Install and restart") == 0);
  CHECK(std::strcmp(surface.action(1), "Later") == 0);
}

void test_installing_is_refused_while_the_application_runs() {
  UpdateSurface surface = downloading();
  surface.progress(93u * kMiB);
  surface.finished(true);
  surface.set_application_running(true);
  CHECK(!surface.install());
  CHECK(std::strcmp(surface.reason(), "running") == 0);
  CHECK(surface.phase() == UpdatePhase::Ready);  // still offered, just not now
  CHECK(contains(surface.full_text(), "open files"));
  surface.set_application_running(false);
  CHECK(surface.install());
  CHECK(surface.phase() == UpdatePhase::Installing);
  CHECK(contains(surface.line(0), "will be installed when Sculper restarts"));
  CHECK(surface.action_count() == 0);
}

void test_installing_before_a_download_is_refused() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.offer(version(0, 9, 0), 10u * kMiB);
  CHECK(!surface.install());
  CHECK(std::strcmp(surface.reason(), "not ready") == 0);
  CHECK(surface.phase() == UpdatePhase::Available);
}

void test_skip_is_a_promise_about_this_version_only() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.checked_up_to_date();
  surface.offer(version(0, 9, 0), 10u * kMiB);
  surface.skip();
  CHECK(surface.phase() == UpdatePhase::UpToDate);
  CHECK(!surface.has_offer());
  // The same version is not offered again in this session...
  surface.offer(version(0, 9, 0), 10u * kMiB);
  CHECK(!surface.has_offer());
  CHECK(std::strcmp(surface.reason(), "skipped") == 0);
  // ...and the next one is.
  surface.offer(version(0, 9, 1), 10u * kMiB);
  CHECK(surface.has_offer());
  CHECK(surface.phase() == UpdatePhase::Available);
}

void test_later_keeps_the_offer() {
  UpdateSurface surface = downloading();
  surface.progress(4u * kMiB);
  surface.postpone();
  CHECK(surface.phase() == UpdatePhase::Available);
  CHECK(surface.done_bytes() == 0);
  CHECK(surface.has_offer());
  CHECK(surface.percent() == 0);
}

void test_cancel_returns_to_the_offer_without_a_partial_download() {
  UpdateSurface surface = downloading();
  surface.progress(20u * kMiB);
  CHECK(std::strcmp(surface.action(0), "Cancel") == 0);
  surface.cancel();
  CHECK(surface.phase() == UpdatePhase::Available);
  CHECK(surface.done_bytes() == 0);
  surface.cancel();  // not downloading: ignored
  CHECK(surface.ignored_events() == 1);
}

void test_a_failed_check_offers_a_retry_and_never_says_up_to_date() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.begin_check();
  CHECK(surface.phase() == UpdatePhase::Checking);
  surface.fail("network", "the manifest could not be fetched");
  CHECK(surface.phase() == UpdatePhase::Failed);
  CHECK(!contains(surface.full_text(), "up to date"));
  CHECK(contains(surface.full_text(), "network"));
  CHECK(surface.action_count() == 1);
  CHECK(std::strcmp(surface.action(0), "Check again") == 0);
  // A retry that succeeds clears the failure instead of leaving the message under the good news.
  surface.begin_check();
  surface.checked_up_to_date();
  CHECK(surface.phase() == UpdatePhase::UpToDate);
  CHECK(std::strcmp(surface.reason(), "") == 0);
}

void test_a_failed_download_can_be_retried() {
  UpdateSurface surface = downloading();
  surface.progress(10u * kMiB);
  surface.fail("download", "the mirror closed the connection");
  CHECK(surface.phase() == UpdatePhase::Failed);
  CHECK(surface.begin_download());
  CHECK(surface.phase() == UpdatePhase::Downloading);
  CHECK(surface.done_bytes() == 0);
  CHECK(std::strcmp(surface.reason(), "") == 0);
}

void test_the_events_of_the_wrong_state_are_ignored_not_drawn() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  surface.finished(true);   // no download
  surface.postpone();       // no offer
  surface.skip();           // no offer
  CHECK(surface.ignored_events() == 3);
  CHECK(surface.phase() == UpdatePhase::Idle);
  CHECK(!surface.begin_download());
  CHECK(std::strcmp(surface.reason(), "no offer") == 0);
}

void test_labels_are_shown_and_truncated() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0, "-beta.2"));
  CHECK(contains(surface.full_text(), "0.8.0-beta.2"));
  UpdateVersion long_label = version(0, 9, 0, "-a-label-that-is-far-too-long-for-the-buffer");
  surface.offer(long_label, 10u * kMiB);
  CHECK(std::strlen(long_label.label_text()) == long_label.label.size() - 1);
  CHECK(contains(surface.full_text(), "0.9.0-a-label"));
}

void test_percentages_and_sizes_are_honest_at_the_edges() {
  CHECK(percent_of(0, 0) == 0);      // no denominator, no percentage
  CHECK(percent_of(5, 0) == 0);
  CHECK(percent_of(1, 3) == 33);     // floor, not round: 33 % of the bytes, 33 % shown
  CHECK(percent_of(2, 3) == 66);
  CHECK(percent_of(3, 3) == 100);
  CHECK(percent_of(4, 3) == 100);    // never past the end

  char text[16] = {};
  format_megabytes(text, sizeof text, 0);
  CHECK(std::strcmp(text, "0.0 MB") == 0);
  format_megabytes(text, sizeof text, kMiB);
  CHECK(std::strcmp(text, "1.0 MB") == 0);
  format_megabytes(text, sizeof text, 93u * kMiB / 2);
  CHECK(std::strcmp(text, "46.5 MB") == 0);
}

void test_phase_names_are_words_a_log_can_use() {
  CHECK(std::strcmp(phase_name(UpdatePhase::Idle), "idle") == 0);
  CHECK(std::strcmp(phase_name(UpdatePhase::UpToDate), "up to date") == 0);
  CHECK(std::strcmp(phase_name(UpdatePhase::Downloading), "downloading") == 0);
  CHECK(std::strcmp(phase_name(UpdatePhase::Installing), "installing") == 0);
}

void test_the_text_is_lines_joined_and_never_overflows() {
  UpdateSurface surface;
  surface.set_current(version(0, 8, 0));
  PatchOffer patch;
  patch.hops = 12;
  patch.bytes = 2u * kMiB;
  surface.offer(version(0, 9, 0), 93u * kMiB, patch);
  std::string expected;
  for (std::size_t index = 0; index < surface.line_count(); ++index) {
    if (index != 0) expected += "\n";
    expected += surface.line(index);
  }
  CHECK(surface.full_text() == expected);
  CHECK(surface.line_count() <= UpdateSurface::kMaxLines);
  CHECK(std::strlen(surface.full_text()) < UpdateSurface::kMaxTextChars);
  // Past the end is "" and not a crash.
  CHECK(std::strcmp(surface.line(surface.line_count()), "") == 0);
  CHECK(std::strcmp(surface.action(99), "") == 0);
}

}  // namespace

int main() {
  test_the_panel_starts_without_an_opinion();
  test_a_newer_version_is_offered_with_its_size();
  test_an_offer_that_is_not_newer_is_refused_and_says_so();
  test_an_offer_without_a_size_is_refused();
  test_a_patch_is_shown_with_what_it_saves();
  test_a_patch_that_costs_more_than_the_package_is_not_offered();
  test_progress_only_moves_forward_and_stops_at_the_end();
  test_progress_outside_a_download_is_ignored_and_counted();
  test_a_download_that_ends_early_is_a_size_failure();
  test_ready_requires_a_verified_signature();
  test_a_verified_download_becomes_ready();
  test_installing_is_refused_while_the_application_runs();
  test_installing_before_a_download_is_refused();
  test_skip_is_a_promise_about_this_version_only();
  test_later_keeps_the_offer();
  test_cancel_returns_to_the_offer_without_a_partial_download();
  test_a_failed_check_offers_a_retry_and_never_says_up_to_date();
  test_a_failed_download_can_be_retried();
  test_the_events_of_the_wrong_state_are_ignored_not_drawn();
  test_labels_are_shown_and_truncated();
  test_percentages_and_sizes_are_honest_at_the_edges();
  test_phase_names_are_words_a_log_can_use();
  test_the_text_is_lines_joined_and_never_overflows();

  std::printf("update surface: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
