// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Barrier planning. The decision table is in the header; this is the bookkeeping.

#include "../graph/execute.h"

namespace sculper::graph {

const char* access_name(Access access) {
  switch (access) {
    case Access::Undefined: return "undefined";
    case Access::ShaderRead: return "shader-read";
    case Access::ColorAttachment: return "color-attachment";
    case Access::DepthAttachment: return "depth-attachment";
    case Access::TransferWrite: return "transfer-write";
    case Access::Present: return "present";
  }
  return "?";
}

bool is_write(Access access) {
  // ShaderRead and Present only consume; everything else writes.
  return access != Access::Undefined && access != Access::ShaderRead && access != Access::Present;
}

void BarrierPlanner::reset() {
  for (Entry& entry : entries_) {
    entry = Entry{};
  }
  stats_ = BarrierStats{};
}

Access BarrierPlanner::state(ResourceId resource) const {
  if (resource == 0 || resource >= entries_.size()) {
    return Access::Undefined;
  }
  return entries_[resource].state;
}

bool BarrierPlanner::touched(ResourceId resource) const {
  if (resource == 0 || resource >= entries_.size()) {
    return false;
  }
  return entries_[resource].used;
}

BarrierStats BarrierPlanner::stats() const { return stats_; }

bool BarrierPlanner::plan(ResourceId resource, Access access, std::uint32_t pass,
                          std::vector<Barrier>& out) {
  if (resource == 0 || resource >= entries_.size() || access == Access::Undefined) {
    // No resource, out of range, or "no access" - nothing to synchronise. Returning false here is
    // not an error: a caller may plan a resource the frame never touches.
    return false;
  }

  Entry& entry = entries_[resource];
  const Access before = entry.state;
  const bool first_use = !entry.used;

  if (first_use) {
    // A new resource has no contents worth preserving and no prior writer to wait for.
    entry.state = access;
    entry.used = true;
    if (is_write(access)) {
      entry.last_write_pass = pass;
    }
    ++stats_.suppressed;
    return false;
  }

  const bool same_state = before == access;
  const bool read_after_read = before == Access::ShaderRead && access == Access::ShaderRead;
  if (read_after_read) {
    ++stats_.suppressed;
    return false;
  }

  if (same_state && !is_write(access)) {
    // Two reads of the same resource in the same state: no barrier, no state change.
    ++stats_.suppressed;
    return false;
  }

  const bool write_after_write = same_state && is_write(access) && entry.last_write_pass != pass;
  if (same_state && is_write(access) && entry.last_write_pass == pass) {
    // The same pass writing the same resource twice is one usage, not two.
    ++stats_.suppressed;
    return false;
  }

  Barrier barrier;
  barrier.resource = resource;
  barrier.before = before;
  barrier.after = access;
  out.push_back(barrier);

  entry.state = access;
  if (is_write(access)) {
    entry.last_write_pass = pass;
  }
  ++stats_.transitions;
  if (write_after_write) {
    ++stats_.write_after_write;
  }
  return true;
}

}  // namespace sculper::graph
