// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "file_broker.h"

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace sculper::plugins {
namespace {

/// The name to show the plugin: the last component, never the path. An empty result means the path
/// ended in a separator, which `canonical` does not produce.
std::string display_name_of(const std::string& path) {
  const std::filesystem::path resolved(path);
  const std::string name = resolved.filename().string();
  return name.empty() ? resolved.parent_path().filename().string() : name;
}

/// `canonical` resolves every symlink and refuses to invent a path that does not exist - both of
/// which are the point: the grant has to name the file the user saw, not the link they clicked.
bool resolve(const std::string& path, std::string* out) {
  std::error_code error;
  const std::filesystem::path resolved = std::filesystem::canonical(path, error);
  if (error || resolved.empty()) return false;
  *out = resolved.string();
  return true;
}

}  // namespace

std::string refusal_name(BrokerRefusal refusal) {
  switch (refusal) {
    case BrokerRefusal::kNone:
      return "none";
    case BrokerRefusal::kPathInRequest:
      return "the request named a path; a plugin asks for a file, not for a place";
    case BrokerRefusal::kNoPurpose:
      return "the request has no sentence to show the user";
    case BrokerRefusal::kCancelled:
      return "the user closed the dialog";
    case BrokerRefusal::kUnusablePath:
      return "the dialog returned a path that does not resolve to an existing file";
    case BrokerRefusal::kTooManyGrants:
      return "too many open file grants; release one first";
    case BrokerRefusal::kUnknownHandle:
      return "no grant has this handle";
    case BrokerRefusal::kSpent:
      return "the grant's uses are used up; ask again";
    case BrokerRefusal::kScopeMismatch:
      return "the grant is for the other access mode";
    case BrokerRefusal::kNotAFile:
      return "the grant is a directory; a stream needs a file";
    case BrokerRefusal::kTooManyStreams:
      return "too many open streams; close one first";
    case BrokerRefusal::kUnknownStream:
      return "no stream has this token";
    case BrokerRefusal::kBadOffset:
      return "the offset or the range is not representable, or past the size limit";
    case BrokerRefusal::kStreamBudget:
      return "the stream's write budget is used up";
  }
  return "unknown refusal";
}

FileBroker::FileBroker(FileDialog dialog, std::uint32_t max_grants, std::uint32_t uses_per_grant,
                       std::uint64_t max_stream_bytes)
    : dialog_(std::move(dialog)),
      max_grants_(max_grants == 0 ? 1 : max_grants),
      uses_per_grant_(uses_per_grant == 0 ? 1 : uses_per_grant),
      max_stream_bytes_(max_stream_bytes == 0 ? 1 : max_stream_bytes) {}

FileBroker::~FileBroker() = default;

FileAnswer FileBroker::request(const FileRequest& request) {
  FileAnswer answer;

  // First, before anything is looked at: a request that names a path is not a request. The broker
  // does not resolve it, does not check whether it exists, and does not show it to the user - a
  // `stat` on a path a plugin chose is already the observation the allowlist exists to prevent.
  if (!request.path.empty()) {
    answer.refusal = BrokerRefusal::kPathInRequest;
    answer.reason = refusal_name(answer.refusal);
    ++stats_.refused;
    return answer;
  }
  if (request.purpose.empty()) {
    answer.refusal = BrokerRefusal::kNoPurpose;
    answer.reason = refusal_name(answer.refusal);
    ++stats_.refused;
    return answer;
  }
  if (grants_.size() >= max_grants_) {
    answer.refusal = BrokerRefusal::kTooManyGrants;
    answer.reason = refusal_name(answer.refusal);
    ++stats_.refused;
    return answer;
  }
  if (!dialog_) {
    // No UI, no grant. The alternative - granting something plausible - would be a file the user
    // never chose, which is exactly the class of bug this file is written against.
    answer.refusal = BrokerRefusal::kCancelled;
    answer.reason = refusal_name(answer.refusal);
    ++stats_.cancelled;
    return answer;
  }

  std::string chosen = dialog_(request);
  if (chosen.empty()) {
    answer.refusal = BrokerRefusal::kCancelled;
    answer.reason = refusal_name(answer.refusal);
    ++stats_.cancelled;
    return answer;
  }

  FileGrant grant;
  if (!resolve(chosen, &grant.canonical_path)) {
    answer.refusal = BrokerRefusal::kUnusablePath;
    answer.reason = refusal_name(answer.refusal);
    ++stats_.refused;
    return answer;
  }

  grant.handle = next_handle_++;
  grant.access = request.access;
  grant.kind = request.kind;
  grant.remaining = uses_per_grant_;
  answer.display_name = display_name_of(grant.canonical_path);
  answer.handle = grant.handle;
  grants_.push_back(grant);
  ++stats_.granted;
  return answer;
}

bool FileBroker::open(std::uint64_t handle, FileAccess access) {
  const auto found = std::find_if(grants_.begin(), grants_.end(),
                                  [handle](const FileGrant& grant) { return grant.handle == handle; });
  if (found == grants_.end()) return false;
  if (found->access != access) return false;  // a refusal that does not consume the budget
  if (found->remaining == 0) {
    ++stats_.spent;
    return false;
  }
  --found->remaining;
  ++stats_.opens;
  return true;
}

const FileGrant* FileBroker::find(std::uint64_t handle) const {
  const auto found = std::find_if(grants_.begin(), grants_.end(),
                                  [handle](const FileGrant& grant) { return grant.handle == handle; });
  return found == grants_.end() ? nullptr : &*found;
}

std::vector<std::string> FileBroker::readable_paths() const {
  std::vector<std::string> paths;
  for (const FileGrant& grant : grants_) {
    if (grant.remaining == 0) continue;  // a spent grant extends nothing
    paths.push_back(grant.canonical_path);
  }
  return paths;
}

std::vector<std::string> FileBroker::writable_paths() const {
  std::vector<std::string> paths;
  for (const FileGrant& grant : grants_) {
    if (grant.remaining == 0) continue;
    if (grant.access != FileAccess::kWrite) continue;
    paths.push_back(grant.canonical_path);
  }
  return paths;
}

void FileBroker::revoke(std::uint64_t handle) {
  const auto found = std::find_if(grants_.begin(), grants_.end(),
                                  [handle](const FileGrant& grant) { return grant.handle == handle; });
  if (found == grants_.end()) return;
  grants_.erase(found);
  ++stats_.revoked;
  // Streams on a revoked grant are closed: a stream that outlives its grant is a file handle the
  // policy no longer covers, which is the one state this file exists to make impossible.
  for (auto stream = streams_.begin(); stream != streams_.end();) {
    if (stream->grant != handle) {
      ++stream;
      continue;
    }
    ++stats_.streams_closed;
    stream = streams_.erase(stream);  // the fstream closes its own descriptor
  }
}

void FileBroker::revoke_all() {
  stats_.revoked += static_cast<std::uint32_t>(grants_.size());
  grants_.clear();
  stats_.streams_closed += static_cast<std::uint32_t>(streams_.size());
  streams_.clear();
}

std::uint64_t FileBroker::open_stream(std::uint64_t grant_handle, FileAccess access,
                                      BrokerRefusal* refusal) {
  auto refuse = [refusal](BrokerRefusal value) -> std::uint64_t {
    if (refusal != nullptr) *refusal = value;
    return 0;
  };
  const auto found = std::find_if(grants_.begin(), grants_.end(), [grant_handle](const FileGrant& grant) {
    return grant.handle == grant_handle;
  });
  if (found == grants_.end()) return refuse(BrokerRefusal::kUnknownHandle);
  if (found->access != access) return refuse(BrokerRefusal::kScopeMismatch);
  if (found->kind != FileKind::kFile) return refuse(BrokerRefusal::kNotAFile);
  if (found->remaining == 0) {
    ++stats_.spent;
    return refuse(BrokerRefusal::kSpent);
  }
  if (streams_.size() >= max_grants_) return refuse(BrokerRefusal::kTooManyStreams);

  // `in` even for writing: a write stream must be able to read back what it wrote to check it, and
  // `ios::out` alone would truncate the file the user picked.
  const auto mode = access == FileAccess::kWrite
                        ? (std::ios::in | std::ios::out | std::ios::binary)
                        : (std::ios::in | std::ios::binary);
  auto file = std::make_unique<std::fstream>(found->canonical_path, mode);
  if (!file->is_open()) return refuse(BrokerRefusal::kUnusablePath);

  --found->remaining;
  ++stats_.opens;
  Stream stream;
  stream.token = next_stream_++;
  stream.grant = grant_handle;
  stream.access = access;
  stream.file = std::move(file);
  const std::uint64_t token = stream.token;
  streams_.push_back(std::move(stream));
  ++stats_.streams_opened;
  return token;
}

bool FileBroker::read_stream(std::uint64_t stream_token, std::uint64_t offset, std::uint8_t* out,
                             std::size_t capacity, std::size_t* read, BrokerRefusal* refusal) {
  auto refuse = [refusal](BrokerRefusal value) {
    if (refusal != nullptr) *refusal = value;
    return false;
  };
  const auto found = std::find_if(streams_.begin(), streams_.end(),
                                  [stream_token](const Stream& stream) { return stream.token == stream_token; });
  if (found == streams_.end()) return refuse(BrokerRefusal::kUnknownStream);
  if (found->access != FileAccess::kRead) return refuse(BrokerRefusal::kScopeMismatch);
  if (!found->file) return refuse(BrokerRefusal::kUnknownStream);
  if (out == nullptr && capacity != 0) return refuse(BrokerRefusal::kBadOffset);

  // The offset is the plugin's number and is not trusted: it is clamped to what a stream position can
  // hold before it is used, so a `uint64_t` far past the end cannot wrap into the beginning.
  std::fstream& file = *found->file;
  file.clear();
  file.seekg(static_cast<std::streamoff>(std::min<std::uint64_t>(offset, 0x7fffffff)), std::ios::beg);
  if (!file.good() && !file.eof()) return refuse(BrokerRefusal::kBadOffset);
  std::size_t got = 0;
  if (capacity != 0) {
    file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(capacity));
    got = static_cast<std::size_t>(file.gcount());
  }
  file.clear();
  if (read != nullptr) *read = got;  // a short read is the end of the file, not an error
  stats_.bytes_read += got;
  return true;
}

bool FileBroker::write_stream(std::uint64_t stream_token, std::uint64_t offset, const std::uint8_t* in,
                              std::size_t bytes, BrokerRefusal* refusal) {
  auto refuse = [refusal](BrokerRefusal value) {
    if (refusal != nullptr) *refusal = value;
    return false;
  };
  const auto found = std::find_if(streams_.begin(), streams_.end(),
                                  [stream_token](const Stream& stream) { return stream.token == stream_token; });
  if (found == streams_.end()) return refuse(BrokerRefusal::kUnknownStream);
  if (found->access != FileAccess::kWrite) return refuse(BrokerRefusal::kScopeMismatch);
  if (!found->file) return refuse(BrokerRefusal::kUnknownStream);
  if (in == nullptr && bytes != 0) return refuse(BrokerRefusal::kBadOffset);

  // The cap is on the bytes this stream wrote, not on an offset a plugin could set and reset: a
  // write at offset 0 is the same 64 MiB as one that appends.
  if (found->written + bytes > max_stream_bytes_) return refuse(BrokerRefusal::kStreamBudget);
  std::fstream& file = *found->file;
  file.clear();
  file.seekp(static_cast<std::streamoff>(std::min<std::uint64_t>(offset, 0x7fffffff)), std::ios::beg);
  if (!file.good()) return refuse(BrokerRefusal::kBadOffset);
  if (bytes != 0) {
    file.write(reinterpret_cast<const char*>(in), static_cast<std::streamsize>(bytes));
    file.flush();
    if (!file.good()) return refuse(BrokerRefusal::kBadOffset);
  }
  file.clear();
  found->written += bytes;
  stats_.bytes_written += bytes;
  return true;
}

std::uint64_t FileBroker::stream_size(std::uint64_t stream_token) const {
  const auto found = std::find_if(streams_.begin(), streams_.end(),
                                  [stream_token](const Stream& stream) { return stream.token == stream_token; });
  if (found == streams_.end() || !found->file) return 0;
  std::fstream& file = *found->file;
  const std::streampos here = file.tellg();
  file.clear();
  file.seekg(0, std::ios::end);
  const std::streampos end = file.tellg();
  file.clear();
  if (here >= std::streampos(0)) file.seekg(here);
  return end < std::streampos(0) ? 0 : static_cast<std::uint64_t>(end);
}

bool FileBroker::close_stream(std::uint64_t stream_token) {
  const auto found = std::find_if(streams_.begin(), streams_.end(),
                                  [stream_token](const Stream& stream) { return stream.token == stream_token; });
  if (found == streams_.end()) return false;
  streams_.erase(found);  // the fstream closes its own descriptor
  ++stats_.streams_closed;
  return true;
}

}  // namespace sculper::plugins
