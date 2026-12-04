// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The call that starts a plugin, and the only one.
//
// Everything up to here decided *what* a plugin may do: `plugin_profile.h` derives a policy from the
// manifest, `file_broker.h` adds the files a person chose, `plan_launch` folds both into one decision.
// `pipe.h` knows how to start a process under a policy and is careful about the child. What was
// missing is the line between them - and the reason it is a function and not three lines in a host is
// the failure mode of the three lines: a caller that has a `LaunchPlan`, checks `plan.ok` in four
// places and forgets one of them starts a plugin the plan refused.
//
// So the check lives here. `launch_plugin` starts what the plan allows and nothing else, and it does
// not trust the plan either:
//
//  * **A refused plan never reaches `spawn`.** Not "spawn is called and then cancelled" - the program
//    is not even looked at, so a refusal cannot be confused with an exec failure in the log.
//
//  * **A plan that claims to be ok but carries no policy is refused.** A hand-built `LaunchPlan` with
//    `ok = true` and a default `SandboxPolicy` is the shape of a bypass: the plugin would run
//    unconfined and the report would say "policy asked for nothing". The answer is the same sentence a
//    plugin with no capabilities gets, because it is the same situation - nothing was decided.
//
//  * **A failure to start is reported in the OS's words, not in ours.** When `spawn` fails (the binary
//    is missing, the loader cannot run, a limit could not be applied) its `error` is what the caller
//    gets; rewriting it into "could not start plugin" throws away the only sentence that says why.

#pragma once

#include <string>
#include <vector>

#include "pipe.h"
#include "plugin_profile.h"

namespace sculper::plugins {

/// What to start, apart from what it may do. `args[0]` is filled in from `program`.
struct LaunchRequest {
  std::string program;
  std::vector<std::string> args;
  SandboxLimits limits{};
};

struct LaunchOutcome {
  bool started = false;
  std::string reason;  ///< empty on success, otherwise the sentence for the log
  SpawnResult spawn;   ///< on a refusal: every field empty, which is the point
};

/// Starts `request.program` under `plan.policy` if - and only if - the plan allows it.
///
/// The returned transport is the plugin's stdin/stdout; the caller owns it.
LaunchOutcome launch_plugin(const LaunchPlan& plan, const LaunchRequest& request);

}  // namespace sculper::plugins
