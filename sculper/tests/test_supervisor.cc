// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the watchdog: the decisions taken about a plugin that stops talking.
//
// Two halves, on purpose. The state machine is tested against a scripted link where every millisecond
// is written down - "hung at 201, retried at 301, quarantined on the third crash" - because a policy
// that can only be checked by waiting is a policy nobody checks. Then the same code is pointed at a
// real child process that is stopped with SIGSTOP: alive, holding its pipe, and never answering
// again. That is the case the pipe tests cannot see and the only one the watchdog exists for.

#include "../plugins/pipe.h"
#include "../plugins/supervisor.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#include <ctime>
#include <unistd.h>
#endif

using sculper::plugins::HostLimits;
using sculper::plugins::PipePlugin;
using sculper::plugins::PluginLink;
using sculper::plugins::PluginManifest;
using sculper::plugins::PluginState;
using sculper::plugins::plugin_state_name;
using sculper::plugins::ReplySink;
using sculper::plugins::CallId;
using sculper::plugins::CallOutcome;
using sculper::plugins::RequestType;
using sculper::plugins::RestartPolicy;
using sculper::plugins::Supervisor;
using sculper::plugins::SupervisorAction;
using sculper::plugins::supervisor_action_name;

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_argv0 = nullptr;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

/// A plugin that does exactly what the test tells it to, at the millisecond the test says.
class ScriptedLink : public PluginLink {
 public:
  bool start() override {
    ++start_calls;
    if (start_fails) {
      running = false;
      return false;
    }
    running = true;
    alive_flag = true;
    frame_ms = 0;
    return true;
  }
  void stop() override {
    ++stop_calls;
    running = false;
    alive_flag = false;
  }
  bool alive() const override { return alive_flag; }
  bool ping() override {
    ++pings;
    return ping_works;
  }
  std::uint32_t pump(std::uint64_t now_ms, std::uint32_t byte_budget) override {
    ++pumps;
    last_pump_ms = now_ms;
    last_budget = byte_budget;
    return 0;
  }
  std::uint64_t last_frame_ms() const override { return frame_ms; }
  bool busy() const override { return busy_flag; }

  // The script.
  void say(std::uint64_t now_ms) { frame_ms = now_ms; }
  bool start_fails = false;
  bool ping_works = true;
  bool alive_flag = true;
  bool busy_flag = false;
  std::uint64_t frame_ms = 0;
  std::uint32_t start_calls = 0;
  std::uint32_t stop_calls = 0;
  std::uint32_t pings = 0;
  std::uint32_t pumps = 0;
  std::uint64_t last_pump_ms = 0;
  std::uint32_t last_budget = 0;
  bool running = false;
};

RestartPolicy test_policy() {
  RestartPolicy policy;
  policy.silence_ms = 200;
  policy.heartbeat_ms = 100;
  policy.backoff_ms = 100;
  policy.max_backoff_ms = 400;
  policy.max_restarts = 3;
  policy.restart_window_ms = 10000;
  policy.stable_ms = 5000;
  return policy;
}

// ---------------------------------------------------------------------------------------------
// The policy itself
// ---------------------------------------------------------------------------------------------

void test_the_policy_clamps_what_the_machine_cannot_take() {
  RestartPolicy broken;
  broken.silence_ms = 0;
  broken.heartbeat_ms = 99999;
  broken.backoff_ms = 1;
  broken.max_backoff_ms = 0;
  broken.max_restarts = 1000;
  broken.restart_window_ms = 0;
  broken.stable_ms = 0;
  const RestartPolicy sane = broken.sane();
  CHECK(sane.silence_ms == 50);        // a zero silence would declare a hang before the hello
  CHECK(sane.heartbeat_ms == 50);      // never louder than the silence it is meant to prevent
  CHECK(sane.backoff_ms == 10);
  CHECK(sane.max_backoff_ms == 10);    // never below the first backoff
  CHECK(sane.max_restarts == 100);
  CHECK(sane.restart_window_ms == 1000);
  CHECK(sane.stable_ms == 50);         // "stable" must be longer than "silent"

  // A heartbeat of 0 is allowed and means "no pings"; the others stay as they were.
  RestartPolicy quiet;
  quiet.heartbeat_ms = 0;
  CHECK(quiet.sane().heartbeat_ms == 0);
  CHECK(quiet.sane().silence_ms == 2000);  // the default: two seconds of silence is a hang
}

void test_the_first_tick_starts_the_plugin_exactly_once() {
  ScriptedLink link;
  Supervisor supervisor(test_policy(), &link);
  CHECK(supervisor.state() == PluginState::kIdle);
  CHECK(!supervisor.callable());

  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);
  CHECK(supervisor.state() == PluginState::kRunning);
  CHECK(supervisor.callable());
  CHECK(link.start_calls == 1);
  CHECK(supervisor.stats().starts == 1);
  CHECK(supervisor.stats().restarts == 0);
  CHECK(supervisor.stats().running_since_ms == 0);

  // A second tick with nothing to do does not start anything again.
  CHECK(supervisor.tick(10, 1024) == SupervisorAction::kNone);
  CHECK(link.start_calls == 1);
  CHECK(link.pumps == 1);  // it did read, though: the watchdog looks before it judges
  CHECK(link.last_pump_ms == 10);
  CHECK(link.last_budget == 1024);
}

void test_a_quiet_plugin_is_asked_to_prove_it_is_listening() {
  ScriptedLink link;
  Supervisor supervisor(test_policy(), &link);
  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);

  CHECK(supervisor.tick(99, 1024) == SupervisorAction::kNone);   // not yet due
  CHECK(supervisor.tick(100, 1024) == SupervisorAction::kPinged);
  CHECK(link.pings == 1);
  CHECK(supervisor.stats().heartbeats == 1);
  CHECK(supervisor.tick(150, 1024) == SupervisorAction::kNone);  // one ping per heartbeat period
  CHECK(supervisor.tick(200, 1024) == SupervisorAction::kPinged);
  CHECK(link.pings == 2);

  // A plugin that talks is not pinged: its own frames are proof enough.
  link.say(250);
  CHECK(supervisor.tick(250, 1024) == SupervisorAction::kNone);
  CHECK(supervisor.tick(300, 1024) == SupervisorAction::kNone);  // 250 + 100 is 350
  CHECK(supervisor.tick(350, 1024) == SupervisorAction::kPinged);

  // A failed ping is not a death: the pipe took the bytes or it did not, the silence decides. And a
  // ping is a question, not an answer - it does not count as the plugin having spoken, which is why
  // this plugin is hung at 500 and not at 350 (the last frame was at 250, silence is 200).
  link.ping_works = false;
  CHECK(supervisor.tick(400, 1024) == SupervisorAction::kNone);
  CHECK(supervisor.state() == PluginState::kRunning);
  CHECK(supervisor.tick(451, 1024) == SupervisorAction::kHung);
}

void test_a_busy_plugin_is_working_and_not_silent() {
  ScriptedLink link;
  Supervisor supervisor(test_policy(), &link);
  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);

  link.busy_flag = true;
  for (std::uint64_t now = 100; now <= 20000; now += 1000) {
    CHECK(supervisor.tick(now, 1024) == SupervisorAction::kNone);
  }
  // Twenty seconds of silence with a call in flight: no ping (it would queue behind the work) and no
  // hang (the plugin owes an answer). The call's own deadline is what ends this, not the watchdog.
  CHECK(link.pings == 0);
  CHECK(supervisor.stats().hangs == 0);
  CHECK(supervisor.state() == PluginState::kRunning);

  // The call's deadline passes, the plugin is no longer busy, and now the silence counts.
  link.busy_flag = false;
  CHECK(supervisor.tick(21000, 1024) == SupervisorAction::kHung);
  CHECK(supervisor.stats().hangs == 1);
}

void test_silence_hangs_exactly_one_millisecond_after_the_limit() {
  ScriptedLink link;
  RestartPolicy policy = test_policy();
  policy.heartbeat_ms = 0;  // no pings: this test is only about the silence
  Supervisor supervisor(policy, &link);
  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);

  CHECK(supervisor.tick(200, 1024) == SupervisorAction::kNone);  // 200 is not *more* than 200
  CHECK(supervisor.tick(201, 1024) == SupervisorAction::kHung);
  CHECK(supervisor.state() == PluginState::kHung);
  CHECK(link.stop_calls == 1);
  CHECK(!link.running);  // a silent plugin is stopped, not given the grace period a polite one gets
  CHECK(supervisor.stats().hangs == 1);
  CHECK(supervisor.stats().crashes == 0);
  CHECK(supervisor.next_attempt_ms() == 301);  // 201 + the first backoff

  CHECK(supervisor.tick(300, 1024) == SupervisorAction::kNone);  // backing off, not starting
  CHECK(link.start_calls == 1);
  CHECK(supervisor.tick(301, 1024) == SupervisorAction::kRestarted);
  CHECK(supervisor.state() == PluginState::kRunning);
  CHECK(link.start_calls == 2);
  CHECK(supervisor.stats().restarts == 1);
  CHECK(supervisor.stats().running_since_ms == 301);
}

void test_a_dead_process_is_a_crash_and_not_a_hang() {
  ScriptedLink link;
  Supervisor supervisor(test_policy(), &link);
  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);
  link.say(50);
  link.alive_flag = false;  // the process went away between two frames

  CHECK(supervisor.tick(60, 1024) == SupervisorAction::kCrashed);
  CHECK(supervisor.stats().crashes == 1);
  CHECK(supervisor.stats().hangs == 0);
  CHECK(supervisor.state() == PluginState::kCrashed);
  CHECK(supervisor.next_attempt_ms() == 160);

  // A start that fails is not a crash either: it is a start that failed, and it backs off the same
  // way so that a broken program path cannot become a fork bomb.
  link.start_fails = true;
  CHECK(supervisor.tick(160, 1024) == SupervisorAction::kStartFailed);
  CHECK(supervisor.stats().failed_starts == 1);
  CHECK(supervisor.state() == PluginState::kCrashed);
  CHECK(supervisor.next_attempt_ms() == 360);  // doubled: 160 + 200

  link.start_fails = false;
  CHECK(supervisor.tick(360, 1024) == SupervisorAction::kRestarted);
  CHECK(supervisor.state() == PluginState::kRunning);
}

void test_every_restart_waits_longer_than_the_last() {
  ScriptedLink link;
  RestartPolicy policy = test_policy();
  policy.max_restarts = 10;
  Supervisor supervisor(policy, &link);
  std::uint64_t now = 0;
  CHECK(supervisor.tick(now, 1024) == SupervisorAction::kStarted);

  const std::uint64_t expected_delay[] = {100, 200, 400, 400, 400};  // doubling, capped at 400
  for (const std::uint64_t delay : expected_delay) {
    now += 10;
    link.alive_flag = false;
    const SupervisorAction action = supervisor.tick(now, 1024);
    CHECK(action == SupervisorAction::kCrashed);
    CHECK(supervisor.next_attempt_ms() == now + delay);
    now = supervisor.next_attempt_ms();
    CHECK(supervisor.tick(now, 1024) == SupervisorAction::kRestarted);
  }
  CHECK(supervisor.stats().restarts == 5);
  CHECK(supervisor.state() == PluginState::kRunning);
}

void test_too_many_restarts_is_not_bad_luck_and_the_plugin_is_quarantined() {
  ScriptedLink link;
  RestartPolicy policy = test_policy();
  policy.max_restarts = 2;  // the third failure inside the window gives up
  Supervisor supervisor(policy, &link);
  std::uint64_t now = 0;
  CHECK(supervisor.tick(now, 1024) == SupervisorAction::kStarted);

  for (int crash = 0; crash < 2; ++crash) {
    now += 10;
    link.alive_flag = false;
    CHECK(supervisor.tick(now, 1024) == SupervisorAction::kCrashed);
    now = supervisor.next_attempt_ms();
    CHECK(supervisor.tick(now, 1024) == SupervisorAction::kRestarted);
  }
  CHECK(supervisor.stats().restarts_in_window == 2);

  now += 10;
  link.alive_flag = false;
  CHECK(supervisor.tick(now, 1024) == SupervisorAction::kQuarantined);
  CHECK(supervisor.state() == PluginState::kQuarantined);
  CHECK(!supervisor.callable());
  CHECK(supervisor.stats().quarantines == 1);
  CHECK(supervisor.stats().crashes == 3);

  // Quarantine is final: a hundred ticks start nothing, however long they wait.
  const std::uint32_t starts_before = link.start_calls;
  for (std::uint64_t later = now + 1000; later < now + 200000; later += 1000) {
    CHECK(supervisor.tick(later, 1024) == SupervisorAction::kNone);
  }
  CHECK(link.start_calls == starts_before);

  // An operator can forgive it, and then it is tried again with a clean budget.
  supervisor.clear_quarantine();
  CHECK(supervisor.state() == PluginState::kIdle);
  CHECK(supervisor.stats().restarts_in_window == 0);
  link.alive_flag = true;
  CHECK(supervisor.tick(now + 300000, 1024) == SupervisorAction::kRestarted);
  CHECK(supervisor.state() == PluginState::kRunning);
}

void test_a_plugin_that_stays_up_earns_its_budget_back() {
  ScriptedLink link;
  RestartPolicy policy = test_policy();
  policy.max_restarts = 1;
  policy.stable_ms = 1000;
  Supervisor supervisor(policy, &link);
  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);

  link.alive_flag = false;
  CHECK(supervisor.tick(10, 1024) == SupervisorAction::kCrashed);
  CHECK(supervisor.stats().restarts_in_window == 1);
  CHECK(supervisor.tick(110, 1024) == SupervisorAction::kRestarted);
  CHECK(supervisor.stats().restarts_in_window == 1);

  // It runs (with a call in flight, so silence is not judged) for longer than `stable_ms`: the budget
  // is forgiven before anything else is decided, so the next crash is a restart and not a quarantine.
  link.busy_flag = true;
  CHECK(supervisor.tick(1100, 1024) == SupervisorAction::kNone);
  CHECK(supervisor.stats().restarts_in_window == 1);  // 1100 < 110 + 1000
  CHECK(supervisor.tick(2200, 1024) == SupervisorAction::kNone);
  CHECK(supervisor.stats().restarts_in_window == 0);  // forgiven from 1110 onwards
  link.busy_flag = false;
  link.alive_flag = false;
  CHECK(supervisor.tick(2300, 1024) == SupervisorAction::kCrashed);
  CHECK(supervisor.state() == PluginState::kCrashed);
  CHECK(supervisor.stats().quarantines == 0);
}

void test_a_deliberate_stop_is_not_a_crash() {
  ScriptedLink link;
  Supervisor supervisor(test_policy(), &link);
  CHECK(supervisor.tick(0, 1024) == SupervisorAction::kStarted);

  supervisor.shutdown();
  CHECK(supervisor.state() == PluginState::kIdle);
  CHECK(link.stop_calls == 1);
  CHECK(supervisor.stats().crashes == 0);
  CHECK(supervisor.stats().restarts_in_window == 0);

  // And it can be brought back: a shutdown is a decision, not a death.
  CHECK(supervisor.start_now(10) == SupervisorAction::kRestarted);
  CHECK(supervisor.state() == PluginState::kRunning);
  // start_now on a running plugin does nothing.
  CHECK(supervisor.start_now(20) == SupervisorAction::kNone);
  CHECK(link.start_calls == 2);
}

void test_the_same_script_gives_the_same_numbers() {
  const auto run = []() {
    ScriptedLink link;
    Supervisor supervisor(test_policy(), &link);
    std::uint64_t now = 0;
    supervisor.tick(now, 1024);
    for (int round = 0; round < 5; ++round) {
      now += 500;
      link.alive_flag = !link.alive_flag;
      supervisor.tick(now, 1024);
      now += 50;
      supervisor.tick(now, 1024);
    }
    return supervisor.stats();
  };
  const auto first = run();
  const auto second = run();
  CHECK(first.starts == second.starts);
  CHECK(first.crashes == second.crashes);
  CHECK(first.hangs == second.hangs);
  CHECK(first.restarts == second.restarts);
  CHECK(first.quarantines == second.quarantines);
  CHECK(first.heartbeats == second.heartbeats);
}

void test_every_state_and_action_has_its_own_name() {
  const PluginState states[] = {PluginState::kIdle,  PluginState::kRunning, PluginState::kCrashed,
                               PluginState::kHung,  PluginState::kQuarantined};
  for (std::size_t a = 0; a < sizeof(states) / sizeof(states[0]); ++a) {
    CHECK(std::strlen(plugin_state_name(states[a])) > 0);
    for (std::size_t b = a + 1; b < sizeof(states) / sizeof(states[0]); ++b) {
      CHECK(std::strcmp(plugin_state_name(states[a]), plugin_state_name(states[b])) != 0);
    }
  }
  const SupervisorAction actions[] = {
      SupervisorAction::kNone,      SupervisorAction::kStarted,   SupervisorAction::kRestarted,
      SupervisorAction::kStartFailed, SupervisorAction::kPinged,  SupervisorAction::kHung,
      SupervisorAction::kCrashed,   SupervisorAction::kQuarantined, SupervisorAction::kStopped};
  for (std::size_t a = 0; a < sizeof(actions) / sizeof(actions[0]); ++a) {
    CHECK(std::strlen(supervisor_action_name(actions[a])) > 0);
    for (std::size_t b = a + 1; b < sizeof(actions) / sizeof(actions[0]); ++b) {
      CHECK(std::strcmp(supervisor_action_name(actions[a]),
                        supervisor_action_name(actions[b])) != 0);
    }
  }
}

#if !defined(_WIN32)

// ---------------------------------------------------------------------------------------------
// The real thing: a child process that is alive and has stopped talking
// ---------------------------------------------------------------------------------------------

using Clock = std::chrono::steady_clock;

std::uint64_t now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
          .count());
}

std::string env_value(const char* name) {
#if defined(_MSC_VER)
  char* buffer = nullptr;
  std::size_t size = 0;
  if (::_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
    const std::string value(buffer);
    std::free(buffer);
    return value;
  }
  return std::string();
#else
  const char* value = std::getenv(name);
  return value != nullptr ? std::string(value) : std::string();
#endif
}

bool executable(const std::string& path) { return ::access(path.c_str(), X_OK) == 0; }

std::string plugin_path(const char* argv0) {
  const std::string from_env = env_value("SCULPER_PLUGIN_ECHO");
  if (!from_env.empty()) return from_env;
  std::vector<std::string> candidates = {"./plugin_echo", "./build/plugin_echo", "../plugin_echo"};
  if (argv0 != nullptr) {
    const std::string self(argv0);
    const std::size_t slash = self.find_last_of('/');
    if (slash != std::string::npos) {
      candidates.insert(candidates.begin(), self.substr(0, slash + 1) + "plugin_echo");
    }
  }
  for (const std::string& candidate : candidates) {
    if (executable(candidate)) return candidate;
  }
  return std::string();
}

PluginManifest echo_manifest() {
  PluginManifest manifest;
  manifest.version = sculper::plugins::ProtocolVersion{1, 1};
  manifest.plugin_id = 0x5C0DE001u;
  manifest.capabilities.add(sculper::plugins::Capability::kGeometry);
  manifest.capabilities.add(sculper::plugins::Capability::kShading);
  manifest.capabilities.add(sculper::plugins::Capability::kSceneRead);
  manifest.capabilities.add(sculper::plugins::Capability::kSceneWrite);
  manifest.capabilities.add(sculper::plugins::Capability::kUiPanel);
  return manifest;
}

class CountingSink : public ReplySink {
 public:
  void on_reply(CallId call, const std::uint8_t* payload, std::uint32_t bytes) override {
    ++finished;
    last_payload.assign(payload, payload + bytes);
    last_outcome = CallOutcome::kOk;
    (void)call;
  }
  void on_failure(CallId call, CallOutcome reason) override {
    ++finished;
    last_outcome = reason;
    last_failure = reason;
    (void)call;
  }
  std::size_t finished = 0;
  std::vector<std::uint8_t> last_payload;
  CallOutcome last_outcome = CallOutcome::kPending;
  CallOutcome last_failure = CallOutcome::kPending;
};

/// A one-millisecond nap for the tick loops. `nanosleep` rather than `<thread>`, because the host
/// links no thread library and this file should not be the one that changes that.
void nap() {
  struct timespec request;
  request.tv_sec = 0;
  request.tv_nsec = 1000000L;
  ::nanosleep(&request, &request);
}

/// Ticks the supervisor until `predicate` holds or the deadline passes.
template <typename Predicate>
bool tick_until(Supervisor& supervisor, Predicate predicate, std::chrono::milliseconds limit) {
  const Clock::time_point deadline = Clock::now() + limit;
  while (Clock::now() < deadline) {
    supervisor.tick(now_ms(), 1024);
    if (predicate()) return true;
    nap();
  }
  std::printf("  note: tick_until gave up after %lld ms (state %s, hangs %u, crashes %u)\n",
              static_cast<long long>(limit.count()), plugin_state_name(supervisor.state()),
              supervisor.stats().hangs, supervisor.stats().crashes);
  return false;
}

void test_a_stopped_child_is_hung_and_a_restart_brings_it_back() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) {
    std::printf("  note: plugin_echo not found next to the test - skipping the watchdog test\n");
    return;
  }

  RestartPolicy policy;
  policy.silence_ms = 200;
  policy.heartbeat_ms = 50;
  policy.backoff_ms = 50;
  policy.max_backoff_ms = 200;
  policy.max_restarts = 2;
  policy.stable_ms = 60000;

  HostLimits limits;
  limits.call_timeout_ms = 5000;
  PipePlugin plugin(path, echo_manifest(), limits);
  CountingSink sink;
  plugin.set_sink(&sink);
  Supervisor supervisor(policy, &plugin);

  CHECK(supervisor.start_now(now_ms()) == SupervisorAction::kStarted);
  CHECK(supervisor.state() == PluginState::kRunning);
  CHECK(plugin.alive());

  // 1. It answers, so the watchdog has nothing to do.
  const std::vector<std::uint8_t> request = {4, 5, 6};
  const std::vector<std::uint8_t> expect = {5, 6, 7};
  const CallId call = plugin.host()->call(RequestType::kAddMesh, request.data(), 3, now_ms());
  CHECK(call.valid());
  CHECK(tick_until(supervisor, [&]() { return sink.finished >= 1; }, std::chrono::seconds(15)));
  CHECK(sink.last_payload == expect);
  CHECK(supervisor.stats().hangs == 0);

  // 2. SIGSTOP: the process is still there, the pipe is still open, and no frame will ever arrive.
  const int stopped_pid = plugin.child_pid();
  CHECK(stopped_pid > 0);
  CHECK(::kill(stopped_pid, SIGSTOP) == 0);

  const bool hung = tick_until(
      supervisor, [&]() { return supervisor.state() == PluginState::kHung; },
      std::chrono::seconds(15));
  CHECK(hung);
  CHECK(supervisor.stats().hangs == 1);
  CHECK(supervisor.stats().crashes == 0);  // it was silence, not death
  CHECK(!plugin.alive());

  // 3. The backoff passes and a new process answers again - with a new pid.
  const bool back = tick_until(supervisor, [&]() { return supervisor.state() == PluginState::kRunning; },
                               std::chrono::seconds(15));
  CHECK(back);
  CHECK(supervisor.stats().restarts == 1);
  CHECK(plugin.child_pid() > 0);
  CHECK(plugin.child_pid() != stopped_pid);

  const std::size_t before = sink.finished;
  const CallId again = plugin.host()->call(RequestType::kAddMesh, request.data(), 3, now_ms());
  CHECK(again.valid());
  CHECK(tick_until(supervisor, [&]() { return sink.finished > before; }, std::chrono::seconds(15)));
  CHECK(sink.last_payload == expect);

  supervisor.shutdown();
  CHECK(supervisor.state() == PluginState::kIdle);
  CHECK(!plugin.alive());
}

void test_a_plugin_with_the_wrong_identity_is_refused() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) return;
  // The program starts and announces 0x5C0DE001; a manifest that expects another id is a start that
  // must fail, because a path that starts the wrong plugin is exactly the mistake this catches.
  PluginManifest other = echo_manifest();
  other.plugin_id = 0x12345678u;
  PipePlugin plugin(path, other);
  CHECK(!plugin.start());
  CHECK(!plugin.alive());
  CHECK(plugin.start_attempts() == 1);

  PipePlugin missing("/nonexistent/sculper-plugin", echo_manifest());
  CHECK(!missing.start());
  CHECK(missing.start_attempts() == 1);

  // And the same door for capabilities: a manifest that expects only "read the scene" does not get to
  // run a plugin that announces five. The start fails, and it fails before anything is called.
  PluginManifest narrow = echo_manifest();
  narrow.capabilities = sculper::plugins::CapabilitySet{};
  narrow.capabilities.add(sculper::plugins::Capability::kSceneRead);
  PipePlugin greedy(path, narrow);
  CHECK(!greedy.start());
  CHECK(!greedy.alive());
}

#endif  // !defined(_WIN32)

void run_all() {
  test_the_policy_clamps_what_the_machine_cannot_take();
  test_the_first_tick_starts_the_plugin_exactly_once();
  test_a_quiet_plugin_is_asked_to_prove_it_is_listening();
  test_a_busy_plugin_is_working_and_not_silent();
  test_silence_hangs_exactly_one_millisecond_after_the_limit();
  test_a_dead_process_is_a_crash_and_not_a_hang();
  test_every_restart_waits_longer_than_the_last();
  test_too_many_restarts_is_not_bad_luck_and_the_plugin_is_quarantined();
  test_a_plugin_that_stays_up_earns_its_budget_back();
  test_a_deliberate_stop_is_not_a_crash();
  test_the_same_script_gives_the_same_numbers();
  test_every_state_and_action_has_its_own_name();
#if !defined(_WIN32)
  test_a_stopped_child_is_hung_and_a_restart_brings_it_back();
  test_a_plugin_with_the_wrong_identity_is_refused();
#endif
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin supervisor\n");
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
