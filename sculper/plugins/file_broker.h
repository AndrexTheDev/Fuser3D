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
//  * **The plugin never learns the path, and it does not need it.** The answer carries a handle and a
//    display name; the host keeps the mapping. The data then flows through a *stream* the broker
//    opens on the plugin's behalf (`open_stream`/`read_stream`/`write_stream`): the plugin names a
//    handle and an offset, never a file. A plugin that never learns the path cannot leak it into a
//    log, a cache or a bug report - and one that only reaches the data through a validated offset
//    cannot use the handle to read somebody else's file either.
//
//  * **Cancelling is a refusal, not an empty path.** A cancelled dialog produces no grant and a
//    sentence; a plugin that gets "" and treats it as a path writes a file called nothing. The three
//    counters (`granted`, `cancelled`, `refused`) are what a support request is read against.

#pragma once

#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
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

/// How large a file a plugin may end up with through a write stream: a plugin that fills the disk is
/// the one sandbox failure that survives a restart, and an rlimit on address space does not stop it.
inline constexpr std::uint64_t kMaxStreamBytes = 64ull * 1024ull * 1024ull;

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
  kNotAFile,         ///< a stream was asked for on a directory grant
  kTooManyStreams,   ///< more open streams than the broker allows
  kUnknownStream,    ///< no stream (ever) had this token
  kBadOffset,        ///< the offset or the range is not representable, or past `kMaxStreamBytes`
  kStreamBudget,     ///< the stream's write budget is used up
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
  std::uint32_t streams_opened = 0;   ///< streams the broker opened on the plugin's behalf
  std::uint32_t streams_closed = 0;   ///< closed by the plugin, by revocation, or by `revoke_all`
  std::uint64_t bytes_read = 0;
  std::uint64_t bytes_written = 0;
};

class FileBroker {
 public:
  /// `dialog` is the host's own UI, called *only* for a request that passed every check. A null
  /// dialog refuses every request with `kCancelled`: a broker without a UI grants nothing, which is
  /// the safe reading of "no dialog available".
  explicit FileBroker(FileDialog dialog = nullptr, std::uint32_t max_grants = 8,
                      std::uint32_t uses_per_grant = 1,
                      std::uint64_t max_stream_bytes = kMaxStreamBytes);

  /// Streams own `FILE*`s, so a broker owns descriptors: copying it would close every stream twice.
  /// Moving is fine - the vector moves, the descriptors do not.
  FileBroker(const FileBroker&) = delete;
  FileBroker& operator=(const FileBroker&) = delete;
  FileBroker(FileBroker&&) = default;
  FileBroker& operator=(FileBroker&&) = default;
  ~FileBroker();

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

  /// Opens a stream on the grant's file - the only way a plugin ever touches its bytes. Consumes one
  /// use of the grant (the same budget `open` consumes; the two are the same act, one of them asked
  /// for the data). Returns 0 and sets `refusal` when nothing was opened.
  std::uint64_t open_stream(std::uint64_t grant_handle, FileAccess access,
                            BrokerRefusal* refusal = nullptr);

  /// Reads up to `capacity` bytes at `offset`. A short read is not an error: it is the end of the
  /// file, which is what the plugin needs to know. `read` receives the byte count (may be null).
  bool read_stream(std::uint64_t stream, std::uint64_t offset, std::uint8_t* out,
                   std::size_t capacity, std::size_t* read = nullptr,
                   BrokerRefusal* refusal = nullptr);

  /// Writes `bytes` at `offset`, extending the file if needed, up to `kMaxStreamBytes` in total.
  bool write_stream(std::uint64_t stream, std::uint64_t offset, const std::uint8_t* in,
                    std::size_t bytes, BrokerRefusal* refusal = nullptr);

  /// The size the stream's file has now (after writes).
  std::uint64_t stream_size(std::uint64_t stream) const;
  bool close_stream(std::uint64_t stream);
  std::size_t stream_count() const { return streams_.size(); }

  void revoke(std::uint64_t handle);
  /// Drops every grant *and* every stream on it: a stream that outlived its grant would be a file
  /// handle the policy no longer covers.
  void revoke_all();

 private:
  /// `std::fstream` and not `std::FILE*`: MSVC treats `fopen` as C4996 and this tree builds with
  /// `/WX`, so the C API would be a warning promoted to an error on one of the three platforms that
  /// have to compile this file. The stream also owns its descriptor, which is what "the broker closes
  /// what it opened" needs.
  struct Stream {
    std::uint64_t token = 0;
    std::uint64_t grant = 0;
    FileAccess access = FileAccess::kRead;
    std::unique_ptr<std::fstream> file;
    std::uint64_t written = 0;
  };

  FileDialog dialog_;
  std::uint32_t max_grants_ = 8;
  std::uint32_t uses_per_grant_ = 1;
  std::uint64_t max_stream_bytes_ = kMaxStreamBytes;
  std::vector<FileGrant> grants_;
  std::vector<Stream> streams_;
  std::uint64_t next_handle_ = 1;
  std::uint64_t next_stream_ = 1;
  BrokerStats stats_{};
};

}  // namespace sculper::plugins
