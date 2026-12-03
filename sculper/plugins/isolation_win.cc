// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Windows half of `isolation.h` - which is currently a refusal, and says why.
//
// The mechanism that would work here is an **AppContainer**: a token without the user's SIDs, a
// capability set that names the one directory the plugin may write, and a profile for the scratch
// space. It is the right answer and it is not written yet. The two things that must not happen
// instead are worth naming, because both look like progress:
//
//  * **A job object is not a jail.** It limits what the plugin *costs*; the plugin still reads every
//    file the user can read and still opens sockets. `sandbox_win.cc` uses it for cost, and this file
//    refuses to pretend it answers the access question.
//
//  * **`CreateRestrictedToken` alone is not enough either.** Dropping SIDs leaves the user's own
//    files readable if they are readable "by everyone", which on a typical profile they are not - but
//    on a shared or domain-joined machine they may be. AppContainer is the supported answer, so it is
//    the one this file names.
//
// `isolation_mechanism()` is what the host logs, and `apply_isolation` returns false with that
// sentence: a policy that cannot be enforced stops the plugin instead of silently running it wide open.

#include "isolation.h"

#if defined(_WIN32)

namespace sculper::plugins {

bool isolation_available() { return false; }

std::string isolation_mechanism() {
  return "none (Windows needs an AppContainer token, which is not implemented; a job object limits "
         "cost, not access)";
}

bool apply_isolation(const SandboxPolicy& policy, IsolationReport* report) {
  IsolationReport local;
  IsolationReport& out = report != nullptr ? *report : local;
  out = IsolationReport{};
  out.mechanism = isolation_mechanism();
  if (!policy.asks_for_anything()) {
    out.ok = true;
    return true;
  }
  out.error = "isolation is not available on this platform: " + out.mechanism;
  return false;
}

}  // namespace sculper::plugins

#endif  // defined(_WIN32)
