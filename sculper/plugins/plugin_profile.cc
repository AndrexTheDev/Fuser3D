// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "plugin_profile.h"

#include <algorithm>

namespace sculper::plugins {
namespace {

/// The capabilities that produce something on disk and therefore earn the scratch directory: a mesh
/// cache, a compiled shader. The list is here and nowhere else - a second copy in the host would be
/// the place where "why can this plugin write" stops having an answer.
bool needs_a_cache(const CapabilitySet& capabilities) {
  return capabilities.has(Capability::kGeometry) || capabilities.has(Capability::kShading);
}

}  // namespace

std::string refusal_name(ProfileRefusal refusal) {
  switch (refusal) {
    case ProfileRefusal::kNone:
      return "none";
    case ProfileRefusal::kNoCapabilities:
      return "no capabilities declared";
    case ProfileRefusal::kNetworkNotGrantable:
      return "network requested, and this build grants no sockets to plugins";
    case ProfileRefusal::kNoDirectory:
      return "no plugin directory to read from";
  }
  return "unknown refusal";
}

PluginProfile profile_for(const CapabilitySet& capabilities, const std::string& plugin_directory,
                          const std::string& scratch_directory) {
  PluginProfile profile;

  // Precedence is deliberate and stable: the refusal a plugin must not be able to talk its way out
  // of comes first. A manifest that asks for sockets *and* declares nothing else is refused for the
  // sockets, because that is the sentence whose fix is "remove the socket".
  if (capabilities.has(Capability::kNetwork)) {
    profile.refusal = ProfileRefusal::kNetworkNotGrantable;
    profile.reason = refusal_name(profile.refusal);
    return profile;
  }
  if (capabilities.count() == 0) {
    profile.refusal = ProfileRefusal::kNoCapabilities;
    profile.reason = refusal_name(profile.refusal);
    return profile;
  }
  if (plugin_directory.empty()) {
    profile.refusal = ProfileRefusal::kNoDirectory;
    profile.reason = refusal_name(profile.refusal);
    return profile;
  }

  // Narrow from the default, never build up from nothing: a capability this file has not heard of
  // today then still ends up with the default's rights instead of silently with none, and the subset
  // property holds by construction rather than by remembering to add a branch.
  profile.policy = default_plugin_policy(plugin_directory, scratch_directory);
  profile.policy.deny_network = true;
  profile.policy.require = true;

  if (!needs_a_cache(capabilities)) {
    profile.policy.read_write_paths.clear();
  }
  profile.may_cache = !profile.policy.read_write_paths.empty();
  return profile;
}

SandboxPolicy policy_with_grants(const SandboxPolicy& policy, const FileBroker& broker) {
  SandboxPolicy extended = policy;
  auto add = [](std::vector<std::string>& paths, const std::string& path) {
    if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
  };
  for (const std::string& path : broker.readable_paths()) add(extended.read_only_paths, path);
  for (const std::string& path : broker.writable_paths()) add(extended.read_write_paths, path);
  return extended;
}

LaunchPlan plan_launch(const PluginManifest& manifest, const std::string& plugin_directory,
                       const std::string& scratch_directory, const FileBroker& broker) {
  LaunchPlan plan;
  plan.profile = profile_for(manifest.capabilities, plugin_directory, scratch_directory);
  if (!plan.profile.ok()) {
    // No policy on a refusal, not even a default one: a caller that spawns on `reason` alone would
    // otherwise start an isolated-looking plugin that was refused.
    plan.reason = plan.profile.reason;
    return plan;
  }
  plan.policy = policy_with_grants(plan.profile.policy, broker);
  plan.granted = manifest.capabilities;
  plan.ok = true;
  return plan;
}

}  // namespace sculper::plugins
