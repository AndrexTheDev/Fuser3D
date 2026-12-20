// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The update surface, implemented as text and numbers. See `update_surface.h` for why it is a view
// model and not a dialog.

#include "update_surface.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sculper::app {

namespace {

constexpr std::uint64_t kMiB = 1024u * 1024u;

/// Fixed-size string copy that always terminates. `std::strncpy` does not, and a heading that runs off
/// the end of its buffer is a bug that shows as garbage on a user's screen.
void copy_text(char* destination, std::size_t size, const char* source) {
  if (size == 0) return;
  std::size_t written = 0;
  if (source != nullptr) {
    while (written + 1 < size && source[written] != '\0') {
      destination[written] = source[written];
      ++written;
    }
  }
  destination[written] = '\0';
}

}  // namespace

void UpdateVersion::set_label(const char* text) { copy_text(label.data(), label.size(), text); }

bool operator<(const UpdateVersion& left, const UpdateVersion& right) {
  if (left.major != right.major) return left.major < right.major;
  if (left.minor != right.minor) return left.minor < right.minor;
  return left.patch < right.patch;
}

bool operator==(const UpdateVersion& left, const UpdateVersion& right) {
  return left.major == right.major && left.minor == right.minor && left.patch == right.patch;
}

bool operator!=(const UpdateVersion& left, const UpdateVersion& right) { return !(left == right); }

const char* phase_name(UpdatePhase phase) {
  switch (phase) {
    case UpdatePhase::Idle: return "idle";
    case UpdatePhase::Checking: return "checking";
    case UpdatePhase::UpToDate: return "up to date";
    case UpdatePhase::Available: return "available";
    case UpdatePhase::Downloading: return "downloading";
    case UpdatePhase::Ready: return "ready";
    case UpdatePhase::Installing: return "installing";
    case UpdatePhase::Failed: return "failed";
  }
  return "unknown";
}

void format_megabytes(char* out, std::size_t size, std::uint64_t bytes) {
  if (out == nullptr || size == 0) return;
  const double mebibytes = static_cast<double>(bytes) / static_cast<double>(kMiB);
  std::snprintf(out, size, "%.1f MB", mebibytes);
}

int percent_of(std::uint64_t done, std::uint64_t total) {
  if (total == 0) return 0;
  if (done >= total) return 100;
  // Integer arithmetic on purpose: 41.9 of 93.2 is 44 %, not 44.999 %, and a bar that reads 100 %
  // while a byte is still missing is a lie the user notices.
  const std::uint64_t percent = (done * 100u) / total;
  return static_cast<int>(percent);
}

void UpdateSurface::set_current(const UpdateVersion& version) {
  current_ = version;
  describe();
}

void UpdateSurface::set_channel(const char* channel) {
  copy_text(channel_.data(), channel_.size(), channel);
  describe();
}

void UpdateSurface::begin_check() {
  clear_failure();
  phase_ = UpdatePhase::Checking;
  describe();
}

void UpdateSurface::checked_up_to_date() {
  clear_failure();
  reset_offer();
  phase_ = UpdatePhase::UpToDate;
  describe();
}

void UpdateSurface::offer(const UpdateVersion& available, std::uint64_t package_bytes,
                          const PatchOffer& patch) {
  if (package_bytes == 0) {
    // Without a size there is no progress and no percentage; a download that cannot say how far it is
    // is worse than one that has not started.
    set_reason("package size", "the manifest announced no size");
    return;
  }
  if (available == current_ || available < current_) {
    reset_offer();
    phase_ = UpdatePhase::UpToDate;
    set_reason("not newer", "the offered version is not newer than this installation");
    describe();
    return;
  }
  if (has_skipped_ && available == skipped_) {
    reset_offer();
    phase_ = UpdatePhase::UpToDate;
    set_reason("skipped", "this version was skipped for this session");
    describe();
    return;
  }
  clear_failure();
  has_offer_ = true;
  available_ = available;
  package_bytes_ = package_bytes;
  done_bytes_ = 0;
  if (patch.hops > 0 && patch.bytes >= package_bytes) {
    // The same rule as the updater's: a patch that is not smaller costs more than it saves. The offer
    // stays, the patch does not - and the reason says so instead of quietly dropping the number.
    patch_ = {};
    set_reason("patch", "the patch costs at least as much as the package, so the full package is offered");
  } else {
    patch_ = patch.hops > 0 ? patch : PatchOffer{};
  }
  phase_ = UpdatePhase::Available;
  describe();
}

bool UpdateSurface::begin_download() {
  if (!has_offer_) {
    set_reason("no offer", "there is nothing to download");
    return false;
  }
  if (phase_ != UpdatePhase::Available && phase_ != UpdatePhase::Failed) {
    ignored_events_ += 1;
    return false;
  }
  clear_failure();
  done_bytes_ = 0;
  phase_ = UpdatePhase::Downloading;
  describe();
  return true;
}

void UpdateSurface::progress(std::uint64_t bytes) {
  if (phase_ != UpdatePhase::Downloading) {
    ignored_events_ += 1;
    return;
  }
  if (bytes <= done_bytes_) {
    // Backwards or the same number again: drawing it would make the bar jump back for a moment, and
    // "the download went backwards" is never what happened.
    ignored_events_ += 1;
    return;
  }
  done_bytes_ = bytes > package_bytes_ ? package_bytes_ : bytes;
  describe();
}

void UpdateSurface::finished(bool signature_verified, const char* signature_says) {
  if (phase_ != UpdatePhase::Downloading) {
    ignored_events_ += 1;
    return;
  }
  if (done_bytes_ < package_bytes_) {
    fail("size", "the download ended before the announced size arrived");
    return;
  }
  if (!signature_verified) {
    fail("signature", signature_says != nullptr && signature_says[0] != '\0'
                          ? signature_says
                          : "the package was not verified against a trusted root");
    return;
  }
  clear_failure();
  phase_ = UpdatePhase::Ready;
  describe();
}

void UpdateSurface::fail(const char* reason, const char* message) {
  phase_ = UpdatePhase::Failed;
  set_reason(reason, message);
  describe();
}

bool UpdateSurface::install() {
  if (phase_ != UpdatePhase::Ready) {
    set_reason("not ready", "nothing has been downloaded and verified yet");
    describe();
    return false;
  }
  if (running_) {
    set_reason("running", "close the application first: an installer cannot replace open files");
    describe();
    return false;
  }
  clear_failure();
  phase_ = UpdatePhase::Installing;
  describe();
  return true;
}

void UpdateSurface::postpone() {
  if (!has_offer_) {
    ignored_events_ += 1;
    return;
  }
  clear_failure();
  done_bytes_ = 0;
  phase_ = UpdatePhase::Available;
  describe();
}

void UpdateSurface::skip() {
  if (!has_offer_) {
    ignored_events_ += 1;
    return;
  }
  skipped_ = available_;
  has_skipped_ = true;
  reset_offer();
  clear_failure();
  phase_ = UpdatePhase::UpToDate;
  describe();
}

void UpdateSurface::cancel() {
  if (phase_ != UpdatePhase::Downloading) {
    ignored_events_ += 1;
    return;
  }
  done_bytes_ = 0;
  phase_ = UpdatePhase::Available;
  describe();
}

std::uint64_t UpdateSurface::saved_bytes() const {
  if (!has_offer_ || patch_.hops == 0) return 0;
  return patch_.bytes < package_bytes_ ? package_bytes_ - patch_.bytes : 0;
}

std::size_t UpdateSurface::action_count() const {
  switch (phase_) {
    case UpdatePhase::Available: return 2;   // download, skip this version
    case UpdatePhase::Downloading: return 1;  // cancel
    case UpdatePhase::Ready: return 2;        // install and restart, later
    case UpdatePhase::Failed: return has_offer_ ? 2 : 1;  // retry / check again, and later
    default: return 0;
  }
}

const char* UpdateSurface::action(std::size_t index) const {
  if (index >= action_count()) return "";
  const bool with_offer = has_offer_;
  switch (phase_) {
    case UpdatePhase::Available:
      return index == 0 ? "Download" : "Skip this version";
    case UpdatePhase::Downloading:
      return "Cancel";
    case UpdatePhase::Ready:
      return index == 0 ? "Install and restart" : "Later";
    case UpdatePhase::Failed:
      if (!with_offer) return "Check again";
      return index == 0 ? "Retry" : "Later";
    default:
      return "";
  }
}

const char* UpdateSurface::line(std::size_t index) const {
  if (index >= lines_used_) return "";
  return lines_[index].data();
}

void UpdateSurface::clear_failure() {
  copy_text(reason_.data(), reason_.size(), "");
  copy_text(message_.data(), message_.size(), "");
}

void UpdateSurface::set_reason(const char* text, const char* message) {
  copy_text(reason_.data(), reason_.size(), text);
  copy_text(message_.data(), message_.size(), message);
}

void UpdateSurface::reset_offer() {
  has_offer_ = false;
  available_ = UpdateVersion{};
  package_bytes_ = 0;
  done_bytes_ = 0;
  patch_ = {};
}

void UpdateSurface::add_line(const char* format, ...) {
  if (lines_used_ >= kMaxLines) return;
  char* target = lines_[lines_used_].data();
  std::va_list arguments;
  va_start(arguments, format);
  std::vsnprintf(target, kMaxLineChars, format, arguments);
  va_end(arguments);
  target[kMaxLineChars - 1] = '\0';
  ++lines_used_;
}

void UpdateSurface::describe() {
  lines_used_ = 0;
  // 3 x 10 digits + two dots + a 23-character label: the truncation is real, so the buffer is sized
  // for the worst case instead of being cut by a compiler warning.
  char available_text[64] = {};
  char package_text[16] = {};
  char patch_text[16] = {};
  char saved_text[16] = {};
  std::snprintf(available_text, sizeof available_text, "%u.%u.%u%s", available_.major,
                available_.minor, available_.patch, available_.label_text());
  char current_text[64] = {};
  std::snprintf(current_text, sizeof current_text, "%u.%u.%u%s", current_.major, current_.minor,
                current_.patch, current_.label_text());
  const char* shown_channel = channel_.data()[0] == '\0' ? "stable" : channel_.data();

  switch (phase_) {
    case UpdatePhase::Idle:
      add_line("No update check yet (%s)", shown_channel);
      add_line("Sculper %s", current_text);
      break;
    case UpdatePhase::Checking:
      add_line("Checking the %s channel for updates...", shown_channel);
      add_line("Sculper %s", current_text);
      break;
    case UpdatePhase::UpToDate:
      add_line("Sculper %s is up to date", current_text);
      add_line("Channel: %s", shown_channel);
      if (reason_.data()[0] != '\0') add_line("%s: %s", reason_.data(), message_.data());
      break;
    case UpdatePhase::Available: {
      add_line("Sculper %s is available", available_text);
      format_megabytes(package_text, sizeof package_text, package_bytes_);
      add_line("Download: %s (%s)", package_text, shown_channel);
      if (patch_.hops > 0) {
        format_megabytes(patch_text, sizeof patch_text, patch_.bytes);
        format_megabytes(saved_text, sizeof saved_text, saved_bytes());
        add_line("Patch: %zu hop%s, %s instead of %s (%s saved)", patch_.hops,
                 patch_.hops == 1 ? "" : "s", patch_text, package_text, saved_text);
      }
      if (reason_.data()[0] != '\0') add_line("%s: %s", reason_.data(), message_.data());
      break;
    }
    case UpdatePhase::Downloading:
      add_line("Sculper %s is available", available_text);
      format_megabytes(package_text, sizeof package_text, package_bytes_);
      format_megabytes(patch_text, sizeof patch_text, done_bytes_);
      add_line("Download: %s of %s (%d%%)", patch_text, package_text, percent());
      if (patch_.hops > 0) {
        char patch_total_text[16] = {};
        format_megabytes(patch_total_text, sizeof patch_total_text, patch_.bytes);
        add_line("Patch: %zu hop%s, %s in patches", patch_.hops, patch_.hops == 1 ? "" : "s",
                 patch_total_text);
      }
      break;
    case UpdatePhase::Ready:
      add_line("Sculper %s is ready to install on restart", available_text);
      format_megabytes(package_text, sizeof package_text, package_bytes_);
      add_line("Downloaded and signature verified: %s (%s)", package_text, shown_channel);
      // A button that was pressed and did nothing has to say why, or the user presses it again.
      if (message_.data()[0] != '\0') add_line("%s", message_.data());
      break;
    case UpdatePhase::Installing:
      add_line("Sculper %s will be installed when Sculper restarts", available_text);
      break;
    case UpdatePhase::Failed:
      add_line("The update failed: %s", reason_.data()[0] == '\0' ? "unknown" : reason_.data());
      if (message_.data()[0] != '\0') add_line("%s", message_.data());
      if (has_offer_) add_line("Sculper %s stays available", available_text);
      break;
  }

  // Join, so a caller that wants one string does not have to walk the lines.
  std::size_t written = 0;
  for (std::size_t index = 0; index < lines_used_; ++index) {
    const char* source = lines_[index].data();
    std::size_t length = std::strlen(source);
    if (written + length + 1 >= text_.size()) break;
    std::memcpy(text_.data() + written, source, length);
    written += length;
    text_[written] = index + 1 < lines_used_ ? '\n' : '\0';
    if (index + 1 < lines_used_) ++written;
  }
  text_[written] = '\0';
}

}  // namespace sculper::app
