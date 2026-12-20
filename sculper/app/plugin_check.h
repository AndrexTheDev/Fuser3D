// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// `sculper --plugin-check PATH --capability LIST`: what this build can prove about a plugin binary
// without a window, and without opening one.
//
// Everything the plugin host needs now exists - a plan, a policy, a process, a pipe, a handshake, a
// call table - and until now none of it was reachable from the program. A test suite is not a product
// surface: the first question a plugin author asks is "is my plugin accepted?", and the honest answer
// is not "run our C++ tests". This is that answer, and it is the same code the editor will call.
//
// The exit codes are the interface, because a CI job and a shell script read them:
//
//   0  the plugin started, announced itself, was accepted, answered a call and stopped
//   1  a plugin was started and misbehaved - it never announced itself, or its answer did not come
//   2  nothing was started, or the request itself was wrong: the plan refused the declared
//      capabilities, the plugin claimed more than it was granted, the path does not exist, or the
//      command line was not understood
//
// The distinction between 1 and 2 is the one that matters to the person reading the output: 2 means
// "your descriptor and this program disagree", 1 means "your plugin is there and something inside it
// is wrong". A program that returns 1 for both has told the author nothing.
//
// Two rules, same as the self-check:
//
//  * **Every step reports a sentence, pass or fail.** The failing sentence is the whole point.
//  * **Nothing is claimed that was not observed.** "It answered a call" is printed because a frame
//    came back, not because the process did not immediately die.

#pragma once

#include <string>
#include <vector>

#include "../plugins/descriptor.h"
#include "../plugins/host.h"

namespace sculper::app {

struct PluginCheckLine {
  bool ok = false;
  std::string text;
};

struct PluginCheckReport {
  /// The process exit code this report stands for (see the header): 0, 1 or 2.
  int exit_code = 2;
  std::vector<PluginCheckLine> checks;
  std::string verdict;

  bool ok() const { return exit_code == 0; }
};

/// The names this build accepts on the command line, in the order the usage text lists them. The one
/// table lives in the protocol (`plugins/host.cc`); this is the same list, so the parser, the usage
/// text and the documentation cannot drift apart.
std::vector<std::string> capability_names();

/// Parses `geometry,scene-read` into a capability set. Returns false and fills `unknown` with the
/// first name that is not in the table - a plugin check that silently ignores a misspelled capability
/// would check a plugin against a smaller permission than the author meant to declare.
bool parse_capabilities(const std::string& text,
                        sculper::plugins::CapabilitySet* out,
                        std::string* unknown);

/// What to check: a program, and where its declaration comes from.
struct PluginCheckRequest {
  std::string program;
  /// What `--capability` said. Empty means "the descriptor decides".
  sculper::plugins::CapabilitySet declared;
  bool declared_on_command_line = false;
  /// Where the descriptor is. Empty means "next to the program", which is the path an author does not
  /// have to configure.
  std::string descriptor_path;
};

/// Starts the plugin under the plan its declaration earns, negotiates, makes one call and stops it
/// again. Never throws; the report says what happened.
PluginCheckReport run_plugin_check(const PluginCheckRequest& request);

/// The same with the declaration on the command line - the shape a one-liner uses.
PluginCheckReport run_plugin_check(const std::string& program,
                                   const sculper::plugins::CapabilitySet& expected);

}  // namespace sculper::app
