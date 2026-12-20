// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "launcher.h"

namespace sculper::plugins {

LaunchOutcome launch_plugin(const LaunchPlan& plan, const LaunchRequest& request) {
  LaunchOutcome outcome;

  if (!plan.ok) {
    // The reason comes from the plan, and `spawn` is not called: the program is not looked at, so a
    // refusal in the log cannot look like a failed exec.
    outcome.reason = plan.reason.empty() ? "the plugin's plan was refused" : plan.reason;
    return outcome;
  }

  if (!plan.policy.asks_for_anything()) {
    // A plan cannot be ok and unconfined at the same time. This is the hand-built-plan case, and it
    // gets the same sentence as a plugin that declared nothing, because nothing was decided here.
    outcome.reason = refusal_name(ProfileRefusal::kNoCapabilities);
    return outcome;
  }

  if (request.program.empty()) {
    outcome.reason = "no program to start";
    return outcome;
  }

  std::vector<std::string> storage;
  storage.reserve(request.args.size() + 1);
  storage.push_back(request.program);
  storage.insert(storage.end(), request.args.begin(), request.args.end());

  std::vector<char*> argv;
  argv.reserve(storage.size() + 1);
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);

  outcome.spawn = PipeTransport::spawn(storage.front().c_str(), argv.data(), request.limits,
                                       plan.policy);
  outcome.started = outcome.spawn.transport != nullptr;
  if (!outcome.started) {
    // The OS's own words: "no such file", "isolation could not be applied", a named limit. Replacing
    // that with a sentence of our own would throw away the only explanation there is.
    outcome.reason = outcome.spawn.error.empty() ? "the plugin did not start" : outcome.spawn.error;
  }
  return outcome;
}

}  // namespace sculper::plugins
