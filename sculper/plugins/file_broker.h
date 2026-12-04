// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The one door in the allowlist: how a plugin asks for a file it was never granted.
//
// A plugin lives behind an allowlist (`isolation.h`). That is the right default and it has one
// consequence nobody likes: a plugin that imports an image, exports a mesh or opens a project cannot
// do its job with a policy that was decided before the user said which file. The obvious fix is the
// wrong one - hand the plugin a file dialog - because a dialog a plugin owns is a dialog that can be
// scripted: `../../../.ssh/id_rsa` typed into a field nobody reads, and the user's click becomes the
// permission.
//
// So the host owns the dialog and the plugin owns a *request*. Five rules, all of them testable
// without a window:
//
//  * **The request carries no path, and a request that does is refused unread.** This is the rule the
//    whole file exists for, and it is enforced before the path is even looked at: the broker does not
//    `stat` a path a plugin named, because a `stat` is already an observation - "does this file
//    exist" is a question a confined plugin must not be able to ask. `kPathInRequest` is the answer,
//    and the dialog is never called.
//
//  * **A grant is one file, chosen by the user, and it expires.** Every grant has a use budget
//    (default one: the user picked this file *for this operation*), an access scope, and a handle that
//    is never reused. A spent handle answers `kSpent`, a read handle used for writing answers
//    `kScopeMismatch` without consuming anything - a refused call that still burns the budget is a
//    bug the user experiences as "it worked once, then asked again".
//
//  * **The stored path is the real one, captured at grant time.** The dialog's answer is resolved
//    through `std::filesystem::canonical` before it is stored, so a symlink that is retargeted after
//    the click cannot redirect the grant. The grant names what the user saw, not the name that was
//    clicked - on a shared or hostile directory those are not the same thing.
//
//  * **The plugin never learns the path.** The answer carries a handle and a display name; the host
//    keeps the mapping. A plugin does not need the absolute path to use the file (the host either
//    extends the policy for the next start or proxies the I/O), and a plugin that never learns it
//    cannot leak it into a log, a cache or a bug report.
//
//  * **Cancelling is a refusal, not an empty path.** A cancelled dialog produces no grant and a
//    sentence; a plugin that gets "" and treats it as a path writes a file called nothing. The three
//    counters (`granted`, `cancelled`, `refused`) are what a support request is read against.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sculper::plugins {

enum class FileAccess : std::uint8_t {
  kRead = 0,
  kWrite = 1,
};

enum class FileKind : std::uint8_t {
  kFile = 0,
  kDirectory = 1,
};

/// What a plugin may ask for. It names a *purpose* (the sentence in the dialog), a kind, and - for
/// the dialog's default selection only - a suggested file name. `path` must stay empty; it exists so
/// that a request carrying one can be recognised and refused instead of silently ignored.
struct FileRequest {
  FileAccess access = FileAccess::kRead;
  FileKind kind = FileKind::kFile;
  std::string purpose;         ///< "Select the texture to import" - shown, never parsed
  std::string suggested_name;  ///< a *name*, not a path: display only, may be empty
  std::string path;            ///< must be empty (see the header comment)
};

enum class BrokerRefusal : std::uint8_t {
  kNone = 0,
  kPathInRequest,    ///< the plugin named a path: the request is refused unread
  kNoPurpose,        ///< a dialog without a sentence is a dialog the user clicks away
  kCancelled,        ///< the user closed the dialog; no grant, and that is not an error
  kUnusablePath,     ///< the dialog returned something that cannot be resolved to a real file
  kTooManyGrants,    ///< the plugin asked for more files at once than a person can keep track of
  kUnknownHandle,    ///< no grant ever had this handle
  kSpent,            ///< the grant's budget is used up
  kScopeMismatch,    ///< a read grant used for writing, or the other way round
};

/// The stable name of a refusal. One function, because a message a test asserts on must not be
/// reworded in one place and not the other.
std::string refusal_name(BrokerRefusal refusal);

/// What the host shows the user, and what it gets back: the chosen path, or empty for "cancelled".
using FileDialog = std::function<std::string(const FileRequest&)>;

/// One thing a plugin may open. Never a path the plugin can see: `handle` is the only name it gets.
struct FileGrant {
  std::uint64_t handle = 0;
  std::string canonical_path;  ///< resolved at grant time; the host's business, not the plugin's
  FileAccess access = FileAccess::kRead;
  FileKind kind = FileKind::kFile;
  std::uint32_t remaining = 1;  ///< uses left before the grant is spent
};

/// The answer to a request. `handle` is 0 exactly when `refusal != kNone`.
struct FileAnswer {
  BrokerRefusal refusal = BrokerRefusal::kNone;
  std::uint64_t handle = 0;
  std::string display_name;  ///< the file's *name*, for the plugin's own panel
  std::string reason;        ///< empty when granted; the sentence for the log
};

/// What the broker has done, for the log and for the tests.
struct BrokerStats {
  std::uint32_t granted = 0;
  std::uint32_t cancelled = 0;
  std::uint32_t refused = 0;     ///< every non-`kNone`, non-`kCancelled` refusal
  std::uint32_t spent = 0;       ///< handles that ran out of budget
  std::uint32_t opens = 0;       ///< successful uses
  std::uint32_t revoked = 0;     ///< grants dropped by `revoke` / `revoke_all`
};

class FileBroker {
 public:
  /// `dialog` is the host's own UI, called *only* for a request that passed every check. A null
  /// dialog refuses every request with `kCancelled`: a broker without a UI grants nothing, which is
  /// the safe reading of "no dialog available".
  explicit FileBroker(FileDialog dialog = nullptr, std::uint32_t max_grants = 8,
                      std::uint32_t uses_per_grant = 1);

  /// Asks the user. The refusal rules are applied in a fixed order - path, purpose, budget, dialog -
  /// so the same request always produces the same answer.
  FileAnswer request(const FileRequest& request);

  /// Consumes one use of `handle` for `access`. False when the grant is unknown, spent, or has the
  /// other scope; a false answer never consumes a use.
  bool open(std::uint64_t handle, FileAccess access);

  /// The grant behind `handle`, or null. The pointer is valid until the next `request`/`revoke`.
  const FileGrant* find(std::uint64_t handle) const;

  const std::vector<FileGrant>& grants() const { return grants_; }
  const BrokerStats& stats() const { return stats_; }

  /// The paths a policy would extend with, for the grants that still have budget: what the host
  /// passes to `SandboxPolicy` when it (re)starts the plugin.
  std::vector<std::string> readable_paths() const;
  std::vector<std::string> writable_paths() const;

  void revoke(std::uint64_t handle);
  void revoke_all();

 private:
  FileDialog dialog_;
  std::uint32_t max_grants_ = 8;
  std::uint32_t uses_per_grant_ = 1;
  std::vector<FileGrant> grants_;
  std::uint64_t next_handle_ = 1;
  BrokerStats stats_{};
};

}  // namespace sculper::plugins
