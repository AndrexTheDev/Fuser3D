// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "supervisor.h"

#include <algorithm>

namespace sculper::plugins {
namespace {

constexpr std::uint32_t kMinSilenceMs = 50;
constexpr std::uint32_t kMaxSilenceMs = 60000;
constexpr std::uint32_t kMinBackoffMs = 10;
constexpr std::uint32_t kMaxBackoffMs = 60000;
constexpr std::uint32_t kMaxRestarts = 100;
constexpr std::uint32_t kMinWindowMs = 1000;
constexpr std::uint32_t kMaxWindowMs = 3600000;

std::uint32_t clamp_u32(std::uint32_t value, std::uint32_t low, std::uint32_t high) {
  return std::min(std::max(value, low), high);
}

}  // namespace

const char* plugin_state_name(PluginState state) {
  switch (state) {
    case PluginState::kIdle:
      return "idle";
    case PluginState::kRunning:
      return "running";
    case PluginState::kCrashed:
      return "crashed";
    case PluginState::kHung:
      return "hung";
    case PluginState::kQuarantined:
      return "quarantined";
  }
  return "unknown";
}

const char* supervisor_action_name(SupervisorAction action) {
  switch (action) {
    case SupervisorAction::kNone:
      return "none";
    case SupervisorAction::kStarted:
      return "started";
    case SupervisorAction::kRestarted:
      return "restarted";
    case SupervisorAction::kStartFailed:
      return "start-failed";
    case SupervisorAction::kPinged:
      return "pinged";
    case SupervisorAction::kHung:
      return "hung";
    case SupervisorAction::kCrashed:
      return "crashed";
    case SupervisorAction::kQuarantined:
      return "quarantined";
    case SupervisorAction::kStopped:
      return "stopped";
  }
  return "unknown";
}

RestartPolicy RestartPolicy::sane() const {
  RestartPolicy policy = *this;
  policy.silence_ms = clamp_u32(policy.silence_ms, kMinSilenceMs, kMaxSilenceMs);
  policy.heartbeat_ms = clamp_u32(policy.heartbeat_ms, 0, policy.silence_ms);
  policy.backoff_ms = clamp_u32(policy.backoff_ms, kMinBackoffMs, kMaxBackoffMs);
  policy.max_backoff_ms = clamp_u32(policy.max_backoff_ms, policy.backoff_ms, kMaxBackoffMs);
  policy.max_restarts = clamp_u32(policy.max_restarts, 0, kMaxRestarts);
  policy.restart_window_ms = clamp_u32(policy.restart_window_ms, kMinWindowMs, kMaxWindowMs);
  // "Stable" only means something if it is longer than the silence that declares a hang.
  policy.stable_ms = clamp_u32(policy.stable_ms, policy.silence_ms, kMaxWindowMs);
  return policy;
}

Supervisor::Supervisor(const RestartPolicy& policy, PluginLink* link)
    : policy_(policy.sane()), link_(link) {}

bool Supervisor::window_open(std::uint64_t now_ms) const {
  if (stats_.restarts_in_window == 0) return false;
  return now_ms < window_start_ms_ + policy_.restart_window_ms;
}

void Supervisor::reset_window(std::uint64_t now_ms) {
  stats_.restarts_in_window = 0;
  window_start_ms_ = now_ms;
}

void Supervisor::note_running(std::uint64_t now_ms) {
  state_ = PluginState::kRunning;
  stats_.running_since_ms = now_ms;
  last_ping_ms_ = now_ms;
  next_attempt_ms_ = 0;
}

SupervisorAction Supervisor::schedule_retry(std::uint64_t now_ms) {
  if (!window_open(now_ms)) reset_window(now_ms);
  if (stats_.restarts_in_window >= policy_.max_restarts) {
    // The plugin has used up its patience: a fourth crash in the window is not bad luck.
    ++stats_.quarantines;
    state_ = PluginState::kQuarantined;
    next_attempt_ms_ = 0;
    return SupervisorAction::kQuarantined;
  }
  ++stats_.restarts_in_window;
  std::uint64_t delay = policy_.backoff_ms;
  for (std::uint32_t step = 1; step < stats_.restarts_in_window; ++step) {
    if (delay >= policy_.max_backoff_ms) break;
    delay *= 2;
  }
  next_attempt_ms_ = now_ms + std::min<std::uint64_t>(delay, policy_.max_backoff_ms);
  return SupervisorAction::kStartFailed;  // the caller may have last tried to start or to run
}

SupervisorAction Supervisor::attempt_start(std::uint64_t now_ms) {
  if (!link_->start()) {
    ++stats_.failed_starts;
    return schedule_retry(now_ms);
  }
  const bool again = stats_.starts > 0;
  ++stats_.starts;
  if (again) ++stats_.restarts;
  note_running(now_ms);
  return again ? SupervisorAction::kRestarted : SupervisorAction::kStarted;
}

SupervisorAction Supervisor::start_now(std::uint64_t now_ms) {
  if (link_ == nullptr) return SupervisorAction::kNone;
  if (state_ == PluginState::kQuarantined) return SupervisorAction::kQuarantined;
  if (state_ == PluginState::kRunning) return SupervisorAction::kNone;
  return attempt_start(now_ms);
}

SupervisorAction Supervisor::tick(std::uint64_t now_ms, std::uint32_t byte_budget) {
  if (link_ == nullptr) return SupervisorAction::kNone;
  if (state_ == PluginState::kQuarantined) return SupervisorAction::kNone;

  // 1. Not running: is it time for the next attempt? The first attempt never waits.
  if (state_ == PluginState::kIdle || state_ == PluginState::kCrashed ||
      state_ == PluginState::kHung) {
    if (next_attempt_ms_ != 0 && now_ms < next_attempt_ms_) return SupervisorAction::kNone;
    return attempt_start(now_ms);
  }

  // 2. Running: read what arrived, then judge the plugin by what it sent.
  link_->pump(now_ms, byte_budget);

  // A plugin that stayed up long enough earns its restart budget back: one crash a day is not a
  // broken plugin, and quarantining it on the fourth day would be wrong.
  if (stats_.restarts_in_window > 0 &&
      now_ms >= stats_.running_since_ms + policy_.stable_ms) {
    reset_window(now_ms);
  }

  if (!link_->alive()) {
    link_->stop();
    ++stats_.crashes;
    const SupervisorAction retry = schedule_retry(now_ms);
    state_ = retry == SupervisorAction::kQuarantined ? PluginState::kQuarantined
                                                     : PluginState::kCrashed;
    return retry == SupervisorAction::kQuarantined ? SupervisorAction::kQuarantined
                                                   : SupervisorAction::kCrashed;
  }

  const std::uint64_t last_word =
      std::max<std::uint64_t>(link_->last_frame_ms(), stats_.running_since_ms);
  const bool busy = link_->busy();

  // Silence only counts when the plugin owes nothing. A call it is working on is not silence, and a
  // call that ran past its deadline has already stopped making it busy.
  if (!busy && now_ms > last_word + policy_.silence_ms) {
    link_->stop();  // a silent plugin gets the same treatment as a dead one, and no grace period
    ++stats_.hangs;
    const SupervisorAction retry = schedule_retry(now_ms);
    state_ = retry == SupervisorAction::kQuarantined ? PluginState::kQuarantined
                                                     : PluginState::kHung;
    return retry == SupervisorAction::kQuarantined ? SupervisorAction::kQuarantined
                                                   : SupervisorAction::kHung;
  }

  // 3. Nothing to do and nothing heard: ask the plugin to prove it is listening.
  if (policy_.heartbeat_ms > 0 && !busy &&
      now_ms >= last_ping_ms_ + policy_.heartbeat_ms &&
      now_ms >= last_word + policy_.heartbeat_ms) {
    if (link_->ping()) {
      ++stats_.heartbeats;
      last_ping_ms_ = now_ms;
      return SupervisorAction::kPinged;
    }
  }
  return SupervisorAction::kNone;
}

void Supervisor::shutdown() {
  if (link_ != nullptr) link_->stop();
  state_ = PluginState::kIdle;
  next_attempt_ms_ = 0;
  reset_window(0);
}

void Supervisor::clear_quarantine() {
  if (state_ != PluginState::kQuarantined) return;
  state_ = PluginState::kIdle;
  next_attempt_ms_ = 0;
  reset_window(0);
}

}  // namespace sculper::plugins
