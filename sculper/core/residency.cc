// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Residency bookkeeping. The rules live in the header; this file is the arithmetic.

#include "../core/residency.h"

namespace sculper::core {
namespace {

constexpr std::uint64_t scaled(std::uint64_t bytes, double fraction) {
  // Integer maths on purpose: a budget that depends on floating-point rounding is a budget that
  // differs between compilers, and this number decides whether a frame fits.
  const auto percent = static_cast<std::uint64_t>(fraction * 100.0 + 0.5);
  return (bytes / 100u) * percent + ((bytes % 100u) * percent) / 100u;
}

}  // namespace

ResidencyBudget budget_for(const DevicePolicy& policy, bool unified_memory) {
  ResidencyBudget budget;
  const std::uint64_t total = static_cast<std::uint64_t>(policy.vram_budget_mb) * 1024u * 1024u;
  budget.hard_limit = total;
  budget.target_bytes = scaled(total, unified_memory ? kUnifiedTargetFraction : kTargetFraction);
  return budget;
}

ResidencyManager::ResidencyManager(ResidencyBudget budget) : budget_(budget) {
  if (budget_.hard_limit == 0) {
    budget_.hard_limit = budget_.target_bytes;
  }
  if (budget_.target_bytes > budget_.hard_limit) {
    budget_.target_bytes = budget_.hard_limit;
  }
}

bool ResidencyManager::find(std::uint32_t id, std::size_t& index) const {
  for (std::size_t i = 0; i < resources_.size(); ++i) {
    if (resources_[i].in_use && resources_[i].id == id) {
      index = i;
      return true;
    }
  }
  return false;
}

std::uint64_t ResidencyManager::used_bytes() const { return used_bytes_; }

std::size_t ResidencyManager::pick_victim() const {
  std::size_t best = kMaxResources;
  for (std::size_t i = 0; i < resources_.size(); ++i) {
    const ResidentResource& candidate = resources_[i];
    if (!candidate.in_use || candidate.pinned) {
      continue;
    }
    if (best == kMaxResources) {
      best = i;
      continue;
    }
    const ResidentResource& current = resources_[best];
    // Lowest priority first, then the one unused for longest, then the larger one.
    if (candidate.priority != current.priority) {
      if (candidate.priority < current.priority) {
        best = i;
      }
      continue;
    }
    if (candidate.last_used != current.last_used) {
      if (candidate.last_used < current.last_used) {
        best = i;
      }
      continue;
    }
    if (candidate.bytes > current.bytes) {
      best = i;
    }
  }
  return best;
}

void ResidencyManager::forget(std::size_t index) {
  used_bytes_ -= resources_[index].bytes;
  resources_[index] = ResidentResource{};
}

ResidencyOutcome ResidencyManager::deny(DenialReason reason) {
  ++denials_;
  ResidencyOutcome outcome;
  outcome.decision = Residency::Denied;
  outcome.reason = reason;
  return outcome;
}

ResidencyOutcome ResidencyManager::request(std::uint32_t id, std::uint64_t bytes,
                                           std::uint8_t priority, std::uint64_t frame) {
  // Every refusal below happens before anything is evicted, so a denied request really does
  // change nothing - the caller's alternative is to drop quality, not to clean up after us.
  if (bytes == 0) {
    return deny(DenialReason::ZeroSized);
  }
  if (bytes > budget_.hard_limit) {
    return deny(DenialReason::TooLarge);
  }

  // Re-requesting a resident id is a resize: the slot is reused and the old entry forgotten.
  std::size_t existing = kMaxResources;
  const bool resident = find(id, existing);

  std::size_t slot = resident ? existing : kMaxResources;
  if (!resident) {
    for (std::size_t i = 0; i < resources_.size(); ++i) {
      if (!resources_[i].in_use) {
        slot = i;
        break;
      }
    }
    if (slot == kMaxResources) {
      return deny(DenialReason::TableFull);
    }
  }

  // Pinned bytes can never be freed, so they bound what any amount of eviction could achieve.
  std::uint64_t pinned_bytes = 0;
  for (const ResidentResource& resource : resources_) {
    if (resource.in_use && resource.pinned && resource.id != id) {
      pinned_bytes += resource.bytes;
    }
  }
  if (bytes > budget_.hard_limit - pinned_bytes) {
    return deny(DenialReason::Pinned);
  }

  ResidencyOutcome outcome;
  outcome.decision = Residency::Resident;

  if (resident) {
    forget(existing);
  }

  // Evict until the new resource fits the target, or until nothing evictable is left.
  while (used_bytes_ + bytes > budget_.target_bytes) {
    const std::size_t victim = pick_victim();
    if (victim == kMaxResources) {
      break;
    }
    outcome.evicted_bytes += resources_[victim].bytes;
    ++outcome.evicted_count;
    ++evictions_;
    forget(victim);
  }

  ResidentResource& entry = resources_[slot];
  entry.id = id;
  entry.bytes = bytes;
  entry.priority = priority;
  entry.last_used = frame;
  entry.pinned = false;
  entry.in_use = true;
  used_bytes_ += bytes;
  if (used_bytes_ > peak_bytes_) {
    peak_bytes_ = used_bytes_;
  }
  return outcome;
}

bool ResidencyManager::touch(std::uint32_t id, std::uint64_t frame) {
  std::size_t index = kMaxResources;
  if (!find(id, index)) {
    return false;
  }
  resources_[index].last_used = frame;
  return true;
}

bool ResidencyManager::reprioritise(std::uint32_t id, std::uint8_t priority) {
  std::size_t index = kMaxResources;
  if (!find(id, index)) {
    return false;
  }
  resources_[index].priority = priority;
  return true;
}

bool ResidencyManager::pin(std::uint32_t id, bool pinned) {
  std::size_t index = kMaxResources;
  if (!find(id, index)) {
    return false;
  }
  resources_[index].pinned = pinned;
  return true;
}

bool ResidencyManager::release(std::uint32_t id) {
  std::size_t index = kMaxResources;
  if (!find(id, index)) {
    return false;
  }
  forget(index);
  return true;
}

bool ResidencyManager::is_resident(std::uint32_t id) const {
  std::size_t index = kMaxResources;
  return find(id, index);
}

ResidencyStats ResidencyManager::stats() const {
  ResidencyStats stats;
  stats.resident_bytes = used_bytes_;
  stats.peak_bytes = peak_bytes_;
  stats.target_bytes = budget_.target_bytes;
  stats.hard_limit = budget_.hard_limit;
  stats.evictions = evictions_;
  stats.denials = denials_;
  for (const ResidentResource& resource : resources_) {
    if (resource.in_use) {
      ++stats.resident_count;
    }
  }
  return stats;
}

void ResidencyManager::reset_counters() {
  evictions_ = 0;
  denials_ = 0;
  peak_bytes_ = used_bytes_;
}

}  // namespace sculper::core
