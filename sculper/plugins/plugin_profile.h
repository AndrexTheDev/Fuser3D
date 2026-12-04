// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The policy a plugin earns, derived from what it declared - not one policy for all of them.
//
// `isolation.h` enforces a `SandboxPolicy` and is careful about *how* it bites. It says nothing about
// *which* policy a plugin should get, and until now there was one answer for everybody: install
// directory read-only, one scratch directory read-write, no sockets. A plugin that only reads the
// scene got the same rights as one that compiles shaders, because the host had no way to tell them
// apart - it does, the manifest. This file is the join between the two.
//
// Four rules, each of them a thing a test can fail on:
//
//  * **The profile is narrow, and provably narrower.** It starts from `default_plugin_policy` and
//    *removes* what the declarations do not justify - it never adds. So for every capability set the
//    profile's paths are a subset of the default's, which is the property the suite checks over all
//    32 subsets rather than on the three examples somebody thought of.
//
//  * **More declared capability never means less access.** A plugin that asks for scene reading and
//    shader compilation gets at least what a plugin asking for scene reading alone gets. The opposite
//    would be a policy that punishes honesty, and a plugin author would learn to declare everything.
//
//  * **What cannot be granted is refused, not quietly dropped.** `kNetwork` exists in the protocol and
//    this build has no broker for sockets, so a manifest declaring it does not get "everything except
//    network" - it gets a refusal with a reason. A plugin that believes it may open a socket and
//    cannot will misbehave in ways that look like host bugs; a refusal at handshake is a sentence the
//    author can act on.
//
//  * **A plugin that may do nothing is not started.** No capabilities is not a minimal plugin, it is
//    a plugin whose every request the host would refuse; starting it only produces a log full of
//    errors. The refusal names that, so the author reads "declares no capabilities" instead of
//    wondering why the panel stays empty.

#pragma once

#include <cstdint>
#include <string>

#include "file_broker.h"
#include "host.h"
#include "isolation.h"

namespace sculper::plugins {

/// Why a manifest did not earn a profile. `kNone` is the only value that starts a plugin.
enum class ProfileRefusal : std::uint8_t {
  kNone = 0,
  kNoCapabilities,       ///< the manifest declares nothing to do
  kNetworkNotGrantable,  ///< `kNetwork` declared, and this build has no socket broker
  kNoDirectory,          ///< no plugin directory to make readable: nothing to run from
};

/// The stable name of a refusal, for the log and for the plugin author's bug report. Kept in one
/// function so a message that a test asserts on cannot be reworded in one place and not the other.
std::string refusal_name(ProfileRefusal refusal);

/// What a manifest earned.
struct PluginProfile {
  SandboxPolicy policy;
  ProfileRefusal refusal = ProfileRefusal::kNone;
  std::string reason;      ///< empty when `ok()`, otherwise the sentence for the log
  bool may_cache = false;  ///< the scratch directory was granted read-write

  bool ok() const { return refusal == ProfileRefusal::kNone; }
};

/// The narrowest policy that lets `capabilities` work in this build.
///
/// `scratch_directory` is granted read-write only to capabilities that produce caches (`kGeometry`,
/// `kShading`); a plugin that only reads or writes the scene computes over what the host hands it.
/// An empty scratch directory is not an error - there is simply nothing to grant, and `may_cache`
/// says so.
PluginProfile profile_for(const CapabilitySet& capabilities, const std::string& plugin_directory,
                          const std::string& scratch_directory);

/// The plugin's profile plus the files the user has granted it through the dialog (`file_broker.h`).
///
/// Adding only, and to the *policy*: the two lists grow, `deny_network` and `require` are untouched,
/// and a path that is already in the list is not added twice - a policy that grows a duplicate on
/// every grant is a policy that eventually fails to apply for a reason nobody can read. A spent grant
/// contributes nothing, because `readable_paths` already says so.
SandboxPolicy policy_with_grants(const SandboxPolicy& policy, const FileBroker& broker);

/// The decision to start a plugin, made in one place: what its manifest earned, what the user granted,
/// and the policy that comes out of both.
///
/// This is the assembly the two files on either side deliberately do not do themselves - the profile
/// decides what a capability is worth, the broker decides which files a person chose, and somebody has
/// to put them together exactly once. `ok == false` means the plugin does not start, and `reason` is
/// the sentence the author reads: a `kNetwork` manifest and a plugin with no capabilities both end
/// here, and both end here *before* a process exists.
struct LaunchPlan {
  bool ok = false;
  PluginProfile profile;
  SandboxPolicy policy;  ///< meaningful only when `ok`; empty otherwise, so nothing spawns on a refusal
  /// What the manifest declared, and therefore the most the plugin may announce at handshake. A plugin
  /// that claims more than its descriptor promised is refused there (`Host::require_capabilities`),
  /// because the capability mask - not the policy - is what decides which request types the host
  /// forwards. Empty on a refusal, like the policy.
  CapabilitySet granted;
  std::string reason;
};

LaunchPlan plan_launch(const PluginManifest& manifest, const std::string& plugin_directory,
                       const std::string& scratch_directory, const FileBroker& broker);

}  // namespace sculper::plugins
