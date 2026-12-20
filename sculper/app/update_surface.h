// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The update surface: what the application *tells* a user about an update, and what it lets them do
// about it.
//
// Purpose: the updater (`tools/packaging/updater.py`) decides what to download and refuses what it
// cannot verify; this is the other half - the panel that says "0.9.0 is available, 93 MB, or 1.8 MB
// as three patches", that shows a progress number that goes one way only, and that offers exactly the
// buttons that make sense in the current state. Without it the update path exists and nobody can see
// it, which is why the roadmap counts it as open work.
//
// Design decisions:
//
//  * A view model, not a dialog. No window, no GPU, no allocation: the same shape as the perf overlay
//    (`app/overlay.h`), because the interesting half of a UI is which facts it may show in which
//    state, and that half is testable as text and numbers. The drawing side reads `line()`.
//
//  * The surface never re-decides what the updater decided. It does not compare channels and does not
//    check digests; it does refuse the two things a caller bug must not be able to show: an offer that
//    is not newer than what runs, and a package that reaches "ready" without a verified signature.
//    Both refusals are recorded with a reason instead of being swallowed.
//
//  * Progress only moves forward. A byte count that goes backwards is ignored rather than drawn, and
//    one past the announced size is clamped: a bar that jumps back is the kind of detail that makes a
//    user distrust every other number on the panel.
//
//  * "Install and restart" is refused while the application runs, for the same reason the updater
//    refuses to replace a running editor: an installer cannot replace open files, and an offer that
//    fails after a click is worse than a sentence that explains it.
//
//  * A skipped version stays skipped for the session, and only for that version: "not now" is an
//    answer about 0.9.0, not about updates in general.
//
//  * Fixed buffers, formatted numbers with units. Same reasoning as the overlay: a test can assert the
//    string, and a number cannot be misread.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace sculper::app {

/// A version as the surface needs it: three numbers to order by, and a label to show.
///
/// Ordering is numeric and nothing else. The real order - prerelease labels, build metadata - lives in
/// the updater, which is the side that has to decide whether to update at all; here the comparison only
/// protects the panel from offering a downgrade.
struct UpdateVersion {
  std::uint32_t major = 0;
  std::uint32_t minor = 0;
  std::uint32_t patch = 0;
  /// `""` or e.g. `"-beta.2"`, kept short because it is drawn in a heading.
  std::array<char, 24> label{};

  void set_label(const char* text);
  const char* label_text() const { return label.data(); }
};

bool operator<(const UpdateVersion& left, const UpdateVersion& right);
bool operator==(const UpdateVersion& left, const UpdateVersion& right);
bool operator!=(const UpdateVersion& left, const UpdateVersion& right);

/// What the manifest offers *instead of* the full package for this installation.
struct PatchOffer {
  std::size_t hops = 0;      ///< 0 means there is no patch for this version
  std::uint64_t bytes = 0;   ///< total patch bytes for all hops
};

enum class UpdatePhase : std::uint8_t {
  Idle = 0,    ///< nothing has been asked yet
  Checking,    ///< a check is in flight
  UpToDate,    ///< checked, and there is nothing newer for this channel
  Available,   ///< there is a newer version and it is not being downloaded yet
  Downloading,
  Ready,       ///< downloaded, verified, waiting for the restart
  Installing,  ///< the restart was requested
  Failed,      ///< the check, the download or the signature failed - `reason()` says which
};

const char* phase_name(UpdatePhase phase);

/// Numbers a user can read: "41.9 MB", and a percentage that is 100 only when it is complete.
void format_megabytes(char* out, std::size_t size, std::uint64_t bytes);
int percent_of(std::uint64_t done, std::uint64_t total);

class UpdateSurface {
 public:
  static constexpr std::size_t kMaxLines = 6;
  static constexpr std::size_t kMaxLineChars = 120;
  static constexpr std::size_t kMaxActions = 2;
  static constexpr std::size_t kMaxActionChars = 32;
  static constexpr std::size_t kMaxReasonChars = 32;
  static constexpr std::size_t kMaxMessageChars = 160;
  static constexpr std::size_t kMaxTextChars = kMaxLines * (kMaxLineChars + 1);

  void set_current(const UpdateVersion& version);
  const UpdateVersion& current() const { return current_; }

  /// The channel this installation is on, shown in the heading: a stable user must be able to see that
  /// they are not being offered a beta.
  void set_channel(const char* channel);
  const char* channel() const { return channel_.data(); }

  void begin_check();

  /// The check came back and there is nothing newer. Clears an earlier failure of the check.
  void checked_up_to_date();

  /// The check came back with an offer.
  ///
  /// Refused - and recorded in `reason()` - when the offered version is not newer than `current()`,
  /// when this exact version was skipped, or when the patch would cost at least as much as the full
  /// package (the same rule the updater applies before it downloads a single byte).
  void offer(const UpdateVersion& available, std::uint64_t package_bytes, const PatchOffer& patch = {});

  /// Starts the download. False when there is nothing to download.
  bool begin_download();

  /// Monotonic and clamped to the announced size. Ignored outside a download - and counted, so a test
  /// can tell "ignored" from "drawn".
  void progress(std::uint64_t bytes);

  /// The download ended. `signature_verified` is the verdict of `signtool verify /pa`, passed on by the
  /// caller; a package without it does not become `Ready`.
  void finished(bool signature_verified, const char* signature_says = "");

  void fail(const char* reason, const char* message);

  /// The application is running: an install would have to replace open files.
  void set_application_running(bool running) { running_ = running; }
  bool application_running() const { return running_; }

  /// "Install and restart". False when it cannot be done now - `reason()` says why.
  bool install();

  /// Not now: the offer stays and the version is not skipped.
  void postpone();

  /// Never this version, for this session.
  void skip();

  /// Back to the offer without a download in flight.
  void cancel();

  UpdatePhase phase() const { return phase_; }
  bool has_offer() const { return has_offer_; }
  const UpdateVersion& available() const { return available_; }
  std::uint64_t package_bytes() const { return package_bytes_; }
  std::uint64_t done_bytes() const { return done_bytes_; }
  const PatchOffer& patch() const { return patch_; }
  int percent() const { return percent_of(done_bytes_, package_bytes_); }
  /// Bytes saved by the patch for this installation; 0 when there is no patch.
  std::uint64_t saved_bytes() const;

  const char* reason() const { return reason_.data(); }    ///< "" when nothing was refused
  const char* message() const { return message_.data(); }  ///< the detail of a refusal or failure
  std::uint64_t ignored_events() const { return ignored_events_; }

  /// The panel's text. Recomputed on every state change, so `line()` never depends on a draw order.
  std::size_t line_count() const { return lines_used_; }
  const char* line(std::size_t index) const;  ///< "" past the end
  const char* full_text() const { return text_.data(); }  ///< lines joined with '\n'

  std::size_t action_count() const;
  const char* action(std::size_t index) const;  ///< "" past the end

 private:
  void clear_failure();
  void set_reason(const char* text, const char* message = "");
  void reset_offer();
  void describe();
  void add_line(const char* format, ...);

  UpdateVersion current_{};
  UpdateVersion available_{};
  UpdateVersion skipped_{};
  bool has_skipped_ = false;
  bool has_offer_ = false;
  bool running_ = false;
  UpdatePhase phase_ = UpdatePhase::Idle;
  std::uint64_t package_bytes_ = 0;
  std::uint64_t done_bytes_ = 0;
  PatchOffer patch_{};
  std::uint64_t ignored_events_ = 0;
  std::array<char, kMaxReasonChars> reason_{};
  std::array<char, kMaxMessageChars> message_{};
  std::array<char, 24> channel_{};
  std::array<std::array<char, kMaxLineChars>, kMaxLines> lines_{};
  std::array<char, kMaxTextChars> text_{};
  std::size_t lines_used_ = 0;
};

}  // namespace sculper::app
