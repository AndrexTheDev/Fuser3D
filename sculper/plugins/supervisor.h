// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The watchdog: what to do about a plugin that is alive and silent.
//
// The pipe proves that a plugin process can be started and that a dead one is noticed. It does not
// answer the harder question - a plugin that holds its pipe open, keeps its process running and never
// answers again - and a timeout on a single call is not the answer either: it tells the caller that
// one call failed, not that the plugin is finished.
//
// Six decisions:
//
//  * **Silence is measured, not assumed.** A plugin is hung when no complete frame has arrived for
//    `silence_ms` while it owes nothing - and the host is the only place that knows when a frame
//    arrived, which is why `Host::last_frame_ms` exists. The clock still comes from the caller: a
//    watchdog that reads its own clock cannot be tested at the boundary.
//
//  * **Idle is not silent.** A plugin with nothing to do is asked to prove it is listening: a
//    heartbeat frame goes out after `heartbeat_ms` of quiet, and only when no call is in flight. Pings
//    into a busy plugin would queue behind the work they are meant to watch.
//
//  * **Restart is expensive, so it is rationed.** Every restart waits longer than the last one
//    (doubling, capped), and more than `max_restarts` inside `restart_window_ms` is not a plugin with
//    bad luck - it is a plugin that is broken, and it is quarantined instead of being restarted
//    forever.
//
//  * **A plugin that stays up earns its budget back.** After `stable_ms` of uninterrupted running the
//    restart count is forgiven, so a plugin that crashes once a day is not quarantined on day four.
//
//  * **The state machine does no I/O.** `tick` takes the clock and gives back a decision; the link
//    does the spawning, killing and sending. That is what makes "hung at 301 ms, restarted at 301 ms,
//    quarantined on the fourth failure" a test instead of a flaky integration story.
//
//  * **Quarantine is final until an operator says otherwise.** A quarantined plugin is never started
//    again by the supervisor: a broken plugin that restarts itself forever is a battery drain and a
//    log flood, and the user has to be able to see that the thing is off.

#pragma once

#include <cstdint>

namespace sculper::plugins {

enum class PluginState : std::uint8_t {
  kIdle = 0,      ///< never started, or shut down on purpose
  kRunning,       ///< alive and talking
  kCrashed,       ///< the process went away
  kHung,          ///< alive, owes nothing, and has not said a word
  kQuarantined,   ///< restarted too often; every later start is refused
};

const char* plugin_state_name(PluginState state);

struct RestartPolicy {
  std::uint32_t silence_ms = 2000;      ///< no frame for this long while idle-busy-free => hung
  std::uint32_t heartbeat_ms = 500;     ///< ping after this long of quiet (0 disables pings)
  std::uint32_t backoff_ms = 100;       ///< the first restart waits this long, then doubles
  std::uint32_t max_backoff_ms = 2000;
  std::uint32_t max_restarts = 3;       ///< inside `restart_window_ms`
  std::uint32_t restart_window_ms = 10000;
  std::uint32_t stable_ms = 5000;       ///< running this long forgives the restart budget

  /// Clamps every field into a range the machine can live with: a zero silence would declare a
  /// plugin hung on the same millisecond it started talking.
  RestartPolicy sane() const;
};

struct SupervisorStats {
  std::uint32_t starts = 0;          ///< successful starts, first one included
  std::uint32_t failed_starts = 0;   ///< the link could not start it at all
  std::uint32_t crashes = 0;
  std::uint32_t hangs = 0;
  std::uint32_t restarts = 0;
  std::uint32_t quarantines = 0;
  std::uint32_t heartbeats = 0;
  std::uint32_t restarts_in_window = 0;  ///< the counter the quarantine is decided on
  std::uint64_t running_since_ms = 0;    ///< when the current run began
};

/// What the supervisor did in one tick. Exactly one action per tick, so a log line and a test case
/// can both name it.
enum class SupervisorAction : std::uint8_t {
  kNone = 0,
  kStarted,      ///< first successful start
  kRestarted,    ///< successful start after a crash, a hang or a failed start
  kStartFailed,  ///< the link could not start it; a retry is scheduled
  kPinged,
  kHung,         ///< silence found: the plugin is being stopped and the restart scheduled
  kCrashed,      ///< the process went away: restart scheduled
  kQuarantined,  ///< out of restarts; the plugin stays off
  kStopped,      ///< stopped on purpose
};

const char* supervisor_action_name(SupervisorAction action);

/// Everything the supervisor needs from a plugin, so that the decision logic can be tested with a
/// script and the same code can drive a real child process.
class PluginLink {
 public:
  virtual ~PluginLink() = default;

  /// Starts the plugin and performs its handshake. False when it could not be started or refused.
  virtual bool start() = 0;
  /// Closes the plugin down. Must be safe to call when nothing is running.
  virtual void stop() = 0;
  /// Whether the plugin process is still there.
  virtual bool alive() const = 0;
  /// Sends one heartbeat frame.
  virtual bool ping() = 0;
  /// Reads what the plugin sent and ends calls that are past their deadline. Returns how many calls
  /// finished.
  virtual std::uint32_t pump(std::uint64_t now_ms, std::uint32_t byte_budget) = 0;
  /// When the last complete frame arrived, in the caller's clock; 0 before the first one.
  virtual std::uint64_t last_frame_ms() const = 0;
  /// Whether the plugin owes an answer right now. A busy plugin is not silent, it is working - and a
  /// call that has run past its own deadline stops making it busy, which is what lets the watchdog
  /// see the hang behind the timeout.
  virtual bool busy() const = 0;
};

class Supervisor {
 public:
  Supervisor(const RestartPolicy& policy, PluginLink* link);

  /// One step of the state machine. Call it every frame; it is cheap and it never sleeps.
  SupervisorAction tick(std::uint64_t now_ms, std::uint32_t byte_budget);

  /// Starts the plugin now (the first start does not wait for a backoff). Returns what a tick would.
  SupervisorAction start_now(std::uint64_t now_ms);

  /// Stops the plugin on purpose and forgets the restart budget. A deliberate stop is not a crash.
  void shutdown();

  /// An operator decision: allow a quarantined plugin to be tried again, with a clean budget.
  void clear_quarantine();

  PluginState state() const { return state_; }
  const SupervisorStats& stats() const { return stats_; }
  const RestartPolicy& policy() const { return policy_; }
  /// Whether a call should be attempted: only a running plugin can answer.
  bool callable() const { return state_ == PluginState::kRunning; }
  /// When the next start is attempted (0 = now), for a UI that wants to say "retrying in 1.4 s".
  std::uint64_t next_attempt_ms() const { return next_attempt_ms_; }

 private:
  /// Records a failure, decides between a restart and a quarantine, and schedules the next attempt.
  SupervisorAction schedule_retry(std::uint64_t now_ms);
  SupervisorAction attempt_start(std::uint64_t now_ms);
  bool window_open(std::uint64_t now_ms) const;
  void note_running(std::uint64_t now_ms);
  void reset_window(std::uint64_t now_ms);

  RestartPolicy policy_;
  PluginLink* link_ = nullptr;
  PluginState state_ = PluginState::kIdle;
  SupervisorStats stats_{};
  std::uint64_t next_attempt_ms_ = 0;  ///< 0 = as soon as tick sees it
  std::uint64_t window_start_ms_ = 0;
  std::uint64_t last_attempt_ms_ = 0;
  std::uint64_t last_ping_ms_ = 0;
};

}  // namespace sculper::plugins
