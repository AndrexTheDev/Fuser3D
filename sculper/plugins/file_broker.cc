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
  }
  return "unknown refusal";
}

FileBroker::FileBroker(FileDialog dialog, std::uint32_t max_grants, std::uint32_t uses_per_grant)
    : dialog_(std::move(dialog)),
      max_grants_(max_grants == 0 ? 1 : max_grants),
      uses_per_grant_(uses_per_grant == 0 ? 1 : uses_per_grant) {}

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
}

void FileBroker::revoke_all() {
  stats_.revoked += static_cast<std::uint32_t>(grants_.size());
  grants_.clear();
}

}  // namespace sculper::plugins
