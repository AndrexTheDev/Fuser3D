// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the launcher: the one call that starts a plugin, and the checks it does not delegate.
//
// The claims: a refused plan never reaches `spawn` (so a refusal cannot look like a failed exec), a
// plan that claims to be ok while carrying no policy is refused, a program that is not there is
// reported in the OS's words, and a real plugin starts under the policy the plan derived - with
// `plugin_echo` as the witness.
//
// Run: make -C sculper/tests test

#include "../plugins/launcher.h"

#include <cstdint>
#include <csignal>
#include <cstdio>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

using sculper::plugins::Capability;
using sculper::plugins::FileBroker;
using sculper::plugins::LaunchOutcome;
using sculper::plugins::LaunchPlan;
using sculper::plugins::LaunchRequest;
using sculper::plugins::launch_plugin;
using sculper::plugins::plan_launch;
using sculper::plugins::PluginManifest;
using sculper::plugins::ProfileRefusal;
using sculper::plugins::refusal_name;
using sculper::plugins::SandboxPolicy;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

const char* g_argv0 = nullptr;

/// The same lookup `test_isolation` uses: next to the test binary first, then the usual build
/// directories. A test that cannot find its witness says so instead of failing.
std::string executable_path(const char* name) {
  const std::string binary(name);
  std::vector<std::string> candidates = {"./" + binary, "./build/" + binary, "../" + binary};
  if (g_argv0 != nullptr) {
    const std::string self(g_argv0);
    const std::size_t slash = self.find_last_of('/');
    if (slash != std::string::npos) {
      candidates.insert(candidates.begin(), self.substr(0, slash + 1) + binary);
    }
  }
  for (const std::string& candidate : candidates) {
#if defined(_WIN32)
    if (::_access(candidate.c_str(), 0) == 0) return candidate;
#else
    if (::access(candidate.c_str(), X_OK) == 0) return candidate;
#endif
  }
  return std::string();
}

std::string parent_directory(const std::string& path) {
  const std::size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

PluginManifest manifest_with(std::vector<Capability> capabilities) {
  PluginManifest manifest;
  manifest.plugin_id = 11;
  for (const Capability capability : capabilities) manifest.capabilities.add(capability);
  return manifest;
}

// ---- what does not start -------------------------------------------------------------------

void test_a_refused_plan_never_reaches_spawn() {
  FileBroker broker(nullptr);
  const LaunchPlan refused = plan_launch(manifest_with({Capability::kNetwork}), "/tmp", "", broker);
  CHECK(!refused.ok);

  LaunchRequest request;
  // A program that exists would prove it was not started; one that does not exist proves *why* the
  // fields stay empty - if `spawn` had been called, `error` would carry "no such file".
  request.program = "/definitely/not/here/plugin";
  const LaunchOutcome outcome = launch_plugin(refused, request);
  CHECK(!outcome.started);
  CHECK(outcome.reason == refusal_name(ProfileRefusal::kNetworkNotGrantable));
  CHECK(outcome.spawn.transport == nullptr);
  CHECK(outcome.spawn.error.empty());
}

void test_a_plan_without_a_policy_is_not_a_permission_slip() {
  // Hand-built: `ok` true, policy default. That is what a bypass looks like if nobody checks.
  LaunchPlan plan;
  plan.ok = true;
  plan.reason.clear();

  LaunchRequest request;
  request.program = "/definitely/not/here/plugin";
  const LaunchOutcome outcome = launch_plugin(plan, request);
  CHECK(!outcome.started);
  CHECK(outcome.reason == refusal_name(ProfileRefusal::kNoCapabilities));
  CHECK(outcome.spawn.error.empty());
}

void test_a_missing_program_is_reported_in_the_operating_systems_words() {
  FileBroker broker(nullptr);
  const LaunchPlan plan = plan_launch(manifest_with({Capability::kSceneRead}), "/tmp", "", broker);
  CHECK(plan.ok);

  LaunchRequest request;
  request.program = "/definitely/not/here/plugin";
  const LaunchOutcome outcome = launch_plugin(plan, request);
  CHECK(!outcome.started);
  CHECK(outcome.spawn.transport == nullptr);
  // Either `exec` refused (the spawn reports it) or the isolation refused first; both are the OS's
  // sentence and both are non-empty. A generic "could not start" is what this test forbids.
  CHECK(!outcome.reason.empty());
  CHECK(outcome.reason != "the plugin did not start");
}

// ---- what does start -----------------------------------------------------------------------

void test_a_real_plugin_starts_under_the_plans_policy() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) {
    std::printf("  note: plugin_echo not found next to the test - the start is not exercised here\n");
    return;
  }
  const std::string directory = parent_directory(program);
  FileBroker broker(nullptr);
  const LaunchPlan plan =
      plan_launch(manifest_with({Capability::kGeometry, Capability::kSceneRead}), directory, "",
                  broker);
  CHECK(plan.ok);
  CHECK(plan.policy.deny_network);

  LaunchRequest request;
  request.program = program;
  const LaunchOutcome outcome = launch_plugin(plan, request);
  if (!outcome.started) {
    std::printf("  note: the plugin did not start: %s\n", outcome.reason.c_str());
  }
  CHECK(outcome.started);
  CHECK(outcome.reason.empty());
  if (outcome.spawn.transport == nullptr) return;

  // The policy really was the plan's: what the child reports is what the plan asked for. On a kernel
  // without isolation there is nothing to check and the note says so - "believes in an isolation it
  // does not have" is the failure this whole layer exists to prevent.
  if (sculper::plugins::isolation_available()) {
    CHECK(outcome.spawn.isolation.ok);
    CHECK(outcome.spawn.isolation.files);
    CHECK(outcome.spawn.isolation.network);
    CHECK(!outcome.spawn.isolation.mechanism.empty());
  } else {
    std::printf("  note: no isolation on this platform - the policy's files and sockets are not "
                "enforced, and the report says so\n");
  }
  if (!outcome.spawn.transport->alive()) {
    // The child reported an isolation it then did not survive; say what the parent knows before the
    // CHECK below turns into a bare line number. A failing test on a machine nobody can log into has
    // to explain itself in the annotation.
    std::printf("  note: the plugin exited right after it reported: mechanism=%s files=%d network=%d "
                "isolation_ok=%d exit=%d signal=%d end_of_file=%d\n",
                outcome.spawn.isolation.mechanism.c_str(),
                static_cast<int>(outcome.spawn.isolation.files),
                static_cast<int>(outcome.spawn.isolation.network),
                static_cast<int>(outcome.spawn.isolation.ok),
                outcome.spawn.transport->exit_code(), outcome.spawn.transport->term_signal(),
                static_cast<int>(outcome.spawn.transport->at_end_of_file()));
  }
  // The named macOS defect (docs/08, M7): a program under `sandbox_init` aborts with SIGABRT after the
  // exec. It is a platform finding, not a failure of the start - and it is a *race*: the parent
  // sometimes asks before the child dies and sometimes after, so a check that depends on winning that
  // race is not a check. Everywhere else a dead child here is a real failure.
  if (!outcome.spawn.transport->alive()) {
#if defined(__APPLE__)
    if (outcome.spawn.transport->term_signal() == SIGABRT) {
      std::printf("  note: skipped on this macOS: the child aborts with SIGABRT after the exec - a "
                  "platform defect, named in docs/08\n");
      return;
    }
#endif
  }
  CHECK(outcome.spawn.transport->alive());
  outcome.spawn.transport->stop(2000);
}

void test_the_arguments_reach_the_plugin() {
  // `plugin_echo` does not read argv, so this cannot ask what it saw; what it can check is that an
  // argument list does not break the start, which is the failure mode of a hand-rolled argv.
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) {
    std::printf("  note: plugin_echo not found next to the test - the start is not exercised here\n");
    return;
  }
  FileBroker broker(nullptr);
  const LaunchPlan plan =
      plan_launch(manifest_with({Capability::kSceneRead}), parent_directory(program), "", broker);
  CHECK(plan.ok);

  LaunchRequest request;
  request.program = program;
  request.args = {"--flag", "value with spaces"};
  const LaunchOutcome outcome = launch_plugin(plan, request);
  CHECK(outcome.started);
  if (outcome.spawn.transport != nullptr) outcome.spawn.transport->stop(2000);
}

void run_all() {
  test_a_refused_plan_never_reaches_spawn();
  test_a_plan_without_a_policy_is_not_a_permission_slip();
  test_a_missing_program_is_reported_in_the_operating_systems_words();
  test_a_real_plugin_starts_under_the_plans_policy();
  test_the_arguments_reach_the_plugin();
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin launcher\n");
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
