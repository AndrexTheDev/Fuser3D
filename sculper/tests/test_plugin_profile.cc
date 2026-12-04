// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the per-plugin profile: the policy a plugin earns from what it declared.
//
// The claims: no capability combination gets more than the shared default (checked over all 32
// subsets, not three examples), declaring more never takes access away, the socket refusal is a
// refusal and not a silent drop, a plugin that may do nothing does not start, a read-only plugin
// cannot write anywhere, and a caching plugin's scratch directory is the only thing it can write.
//
// Run: make -C sculper/tests test

#include "../plugins/file_broker.h"
#include "../plugins/plugin_profile.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

using sculper::plugins::FileAccess;
using sculper::plugins::FileBroker;
using sculper::plugins::FileRequest;
using sculper::plugins::plan_launch;
using sculper::plugins::policy_with_grants;
using sculper::plugins::PluginManifest;
using sculper::plugins::Capability;
using sculper::plugins::CapabilitySet;
using sculper::plugins::default_plugin_policy;
using sculper::plugins::PluginProfile;
using sculper::plugins::profile_for;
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

/// `/tmp` and not a made-up directory: `default_plugin_policy` adds a path only if it exists, so a
/// plugin directory that is not there would make these tests assert about a string nobody grants.
/// On Windows the call adds the directory unconditionally, which is why the same constant works for
/// both branches of that function.
constexpr const char* kPlugin = "/tmp";
constexpr const char* kScratch = "/tmp/sculper-scratch";

CapabilitySet set_of(const std::vector<Capability>& capabilities) {
  CapabilitySet set;
  for (const Capability& capability : capabilities) set.add(capability);
  return set;
}

std::set<std::string> as_set(const std::vector<std::string>& paths) {
  return {paths.begin(), paths.end()};
}

/// Every subset of the six capabilities, minus `kNetwork` (which is always refused) - handed out as a
/// bit pattern so the property tests below are over the whole space.
std::vector<CapabilitySet> all_grantable_sets() {
  std::vector<CapabilitySet> sets;
  for (std::uint32_t pattern = 1; pattern < (1u << 5); ++pattern) {  // bits 0..4, no network
    CapabilitySet set;
    set = CapabilitySet{};
    for (std::uint32_t bit = 0; bit < 5; ++bit) {
      if ((pattern & (1u << bit)) != 0) set.add(static_cast<Capability>(bit));
    }
    sets.push_back(set);
  }
  return sets;
}

// ---- the four rules ------------------------------------------------------------------------

void test_a_manifest_without_capabilities_is_refused() {
  const PluginProfile profile = profile_for(CapabilitySet{}, kPlugin, kScratch);
  CHECK(!profile.ok());
  CHECK(profile.refusal == ProfileRefusal::kNoCapabilities);
  CHECK(profile.reason == refusal_name(ProfileRefusal::kNoCapabilities));
  CHECK(profile.policy.read_only_paths.empty());
  CHECK(profile.policy.read_write_paths.empty());
  CHECK(!profile.may_cache);
}

void test_a_manifest_without_a_directory_is_refused() {
  const PluginProfile profile =
      profile_for(set_of({Capability::kSceneRead}), "", kScratch);
  CHECK(!profile.ok());
  CHECK(profile.refusal == ProfileRefusal::kNoDirectory);
  CHECK(profile.policy.read_only_paths.empty());
}

void test_network_is_refused_rather_than_dropped() {
  // The rule the protocol already states ("never granted silently") made concrete: the plugin is not
  // started with a policy that quietly lacks sockets, because then its socket call fails at run time
  // with a kernel error and looks like a host bug.
  const PluginProfile profile = profile_for(set_of({Capability::kNetwork}), kPlugin, kScratch);
  CHECK(!profile.ok());
  CHECK(profile.refusal == ProfileRefusal::kNetworkNotGrantable);
  CHECK(profile.reason == refusal_name(ProfileRefusal::kNetworkNotGrantable));
  CHECK(profile.policy.read_only_paths.empty());
  CHECK(profile.policy.read_write_paths.empty());

  // Network plus everything else is still refused: the fix is to remove the socket, and nothing a
  // plugin adds to its manifest can buy that sentence away.
  const PluginProfile greedy = profile_for(
      set_of({Capability::kNetwork, Capability::kGeometry, Capability::kShading,
              Capability::kSceneRead, Capability::kSceneWrite, Capability::kUiPanel}),
      kPlugin, kScratch);
  CHECK(greedy.refusal == ProfileRefusal::kNetworkNotGrantable);
  CHECK(greedy.policy.read_write_paths.empty());
}

void test_a_refusal_always_names_itself() {
  // Every refusal value has a distinct, non-empty sentence, and "none" is not one of the sentences a
  // plugin can be refused with - a log line that says "none" while refusing is worse than silence.
  const ProfileRefusal values[] = {ProfileRefusal::kNone, ProfileRefusal::kNoCapabilities,
                                   ProfileRefusal::kNetworkNotGrantable, ProfileRefusal::kNoDirectory};
  std::set<std::string> names;
  for (const ProfileRefusal value : values) {
    const std::string name = refusal_name(value);
    CHECK(!name.empty());
    names.insert(name);
  }
  CHECK(names.size() == 4);
}

// ---- narrowing, over the whole space -------------------------------------------------------

void test_no_combination_gets_more_than_the_shared_default() {
  const SandboxPolicy shared = default_plugin_policy(kPlugin, kScratch);
  const std::set<std::string> default_read = as_set(shared.read_only_paths);
  const std::set<std::string> default_write = as_set(shared.read_write_paths);

  const std::vector<CapabilitySet> sets = all_grantable_sets();
  CHECK(sets.size() == 31);
  int wider_read = 0;
  int wider_write = 0;
  int without_network_denial = 0;
  for (const CapabilitySet& set : sets) {
    const PluginProfile profile = profile_for(set, kPlugin, kScratch);
    CHECK(profile.ok());
    for (const std::string& path : profile.policy.read_only_paths) {
      if (default_read.count(path) == 0) ++wider_read;
    }
    for (const std::string& path : profile.policy.read_write_paths) {
      if (default_write.count(path) == 0) ++wider_write;
    }
    if (!profile.policy.deny_network || !profile.policy.require) ++without_network_denial;
  }
  // Any wider path over any of the 31 sets would be this file inventing a right.
  std::printf("  note: 31 capability sets - %d read and %d write paths beyond the shared default, "
              "%d without network denial\n", wider_read, wider_write, without_network_denial);
  CHECK(wider_read == 0);
  CHECK(wider_write == 0);
  CHECK(without_network_denial == 0);
}

void test_declaring_more_never_takes_access_away() {
  // Monotone in the declaration: for every pair of sets where one is a subset of the other, the
  // larger one's paths contain the smaller one's. Otherwise the cheapest way to get more access
  // would be to declare a capability that is not needed - which teaches plugin authors to overstate.
  const std::vector<CapabilitySet> sets = all_grantable_sets();
  int violations = 0;
  for (const CapabilitySet& smaller : sets) {
    for (const CapabilitySet& larger : sets) {
      if ((smaller.mask() & larger.mask()) != smaller.mask()) continue;  // not a subset
      const PluginProfile a = profile_for(smaller, kPlugin, kScratch);
      const PluginProfile b = profile_for(larger, kPlugin, kScratch);
      for (const std::string& path : a.policy.read_only_paths) {
        if (as_set(b.policy.read_only_paths).count(path) == 0) ++violations;
      }
      for (const std::string& path : a.policy.read_write_paths) {
        if (as_set(b.policy.read_write_paths).count(path) == 0) ++violations;
      }
    }
  }
  CHECK(violations == 0);
}

void test_only_caching_capabilities_earn_the_scratch_directory() {
  // A plugin that reads the scene, writes the scene or draws a panel computes over what the host
  // hands it: it has no business writing anywhere, and a scratch directory that nothing uses is a
  // directory a future bug writes into.
  for (Capability capability :
       {Capability::kSceneRead, Capability::kSceneWrite, Capability::kUiPanel}) {
    const PluginProfile profile = profile_for(set_of({capability}), kPlugin, kScratch);
    CHECK(profile.ok());
    CHECK(profile.policy.read_write_paths.empty());
    CHECK(!profile.may_cache);
  }
  for (Capability capability : {Capability::kGeometry, Capability::kShading}) {
    const PluginProfile profile = profile_for(set_of({capability}), kPlugin, kScratch);
    CHECK(profile.ok());
    CHECK(profile.may_cache);
    CHECK(profile.policy.read_write_paths.size() == 1);
    if (!profile.policy.read_write_paths.empty()) {
      CHECK(profile.policy.read_write_paths.front() == kScratch);
    }
  }
}

void test_an_empty_scratch_directory_is_not_an_error() {
  // Nothing to grant: the plugin starts, it simply has no cache. Refusing here would make the host
  // responsible for a directory it may not be allowed to create.
  const PluginProfile profile = profile_for(set_of({Capability::kGeometry}), kPlugin, "");
  CHECK(profile.ok());
  CHECK(!profile.may_cache);
  CHECK(profile.policy.read_write_paths.empty());
}

// ---- the policy is the one the sandbox enforces ---------------------------------------------

void test_the_profile_asks_for_isolation() {
  // A profile that does not set `require` would be a policy the sandbox may skip - the one thing a
  // profile must never do. `deny_network` is on for every granted profile, including the read-only
  // ones: reading the scene is not a reason to reach the network.
  for (const CapabilitySet& set : all_grantable_sets()) {
    const PluginProfile profile = profile_for(set, kPlugin, kScratch);
    CHECK(profile.ok());
    CHECK(profile.policy.require);
    CHECK(profile.policy.deny_network);
    CHECK(profile.policy.asks_for_anything());
    // The plugin's own directory is where its binary and assets live; a profile without it would
    // refuse the exec instead of isolating the plugin.
    const std::set<std::string> read = as_set(profile.policy.read_only_paths);
    CHECK(read.count(kPlugin) == 1);
  }
}

void test_the_same_manifest_gives_the_same_profile() {
  const CapabilitySet set = set_of({Capability::kGeometry, Capability::kSceneRead});
  const PluginProfile first = profile_for(set, kPlugin, kScratch);
  const PluginProfile second = profile_for(set, kPlugin, kScratch);
  CHECK(first.policy.read_only_paths == second.policy.read_only_paths);
  CHECK(first.policy.read_write_paths == second.policy.read_write_paths);
  CHECK(first.refusal == second.refusal);
  CHECK(first.may_cache == second.may_cache);

  // And the order of the declaration does not matter: a bitmask has no order, which is why the
  // protocol carries one.
  CapabilitySet reversed;
  reversed.add(Capability::kSceneRead);
  reversed.add(Capability::kGeometry);
  CHECK(profile_for(reversed, kPlugin, kScratch).policy.read_only_paths ==
        first.policy.read_only_paths);
}


// ---- the profile and the broker, together ---------------------------------------------------

void test_a_granted_file_joins_the_policy_and_a_revocation_leaves_it() {
  namespace fs = std::filesystem;
  std::error_code error;
  const fs::path directory =
      fs::temp_directory_path(error) / "sculper-profile-grant";
  fs::create_directories(directory, error);
  const fs::path file = directory / "granted.png";
  { std::ofstream out(file); out << "pixels"; }

  FileBroker broker([&](const FileRequest&) { return file.string(); });
  const PluginProfile profile = profile_for(set_of({Capability::kSceneRead}), kPlugin, kScratch);
  CHECK(profile.ok());

  FileRequest request;
  request.access = FileAccess::kRead;
  request.purpose = "Select a texture";
  CHECK(broker.request(request).refusal == sculper::plugins::BrokerRefusal::kNone);

  const SandboxPolicy with = policy_with_grants(profile.policy, broker);
  const std::set<std::string> paths = as_set(with.read_only_paths);
  CHECK(paths.count(fs::canonical(file).string()) == 1);
  // The profile's own rights are unchanged and the granted file added nothing to the write side:
  // the dialog chose a file to read, not a directory to write in.
  CHECK(with.read_write_paths == profile.policy.read_write_paths);
  CHECK(with.deny_network);
  CHECK(with.require);
  CHECK(with.read_only_paths.size() == profile.policy.read_only_paths.size() + 1);

  // Twice through the same broker does not duplicate the path.
  CHECK(policy_with_grants(with, broker).read_only_paths.size() == with.read_only_paths.size());

  broker.revoke_all();
  const SandboxPolicy after = policy_with_grants(profile.policy, broker);
  CHECK(after.read_only_paths == profile.policy.read_only_paths);

  fs::remove_all(directory, error);
}


// ---- the assembly: manifest + grants -> the decision to start -------------------------------

PluginManifest manifest_with(const std::vector<Capability>& capabilities) {
  PluginManifest manifest;
  manifest.plugin_id = 7;
  manifest.capabilities = set_of(capabilities);
  return manifest;
}

void test_a_refused_manifest_produces_no_policy_to_spawn_on() {
  // The point of returning an empty policy instead of a default one: a caller that looks at `ok`
  // and forgets `reason` still cannot spawn, because there is nothing to spawn with.
  const PluginManifest network = manifest_with({Capability::kNetwork});
  FileBroker no_dialog(nullptr);
  const auto by_network = plan_launch(network, kPlugin, kScratch, no_dialog);
  CHECK(!by_network.ok);
  // A refused plan grants nothing either - the plugin's own announcement is measured against this
  // set, and an empty set must not read as "anything goes".
  CHECK(by_network.granted.count() == 0);
  CHECK(by_network.policy.read_only_paths.empty());
  CHECK(by_network.policy.read_write_paths.empty());
  CHECK(!by_network.policy.asks_for_anything());
  CHECK(by_network.reason == refusal_name(ProfileRefusal::kNetworkNotGrantable));

  const PluginManifest empty = manifest_with({});
  const auto by_nothing = plan_launch(empty, kPlugin, kScratch, no_dialog);
  CHECK(!by_nothing.ok);
  CHECK(!by_nothing.policy.asks_for_anything());
  CHECK(by_nothing.reason == refusal_name(ProfileRefusal::kNoCapabilities));
}

void test_a_granted_plugin_gets_profile_plus_grants() {
  namespace fs = std::filesystem;
  std::error_code error;
  const fs::path directory = fs::temp_directory_path(error) / "sculper-plan-grant";
  fs::create_directories(directory, error);
  const fs::path file = directory / "scene.png";
  { std::ofstream out(file); out << "pixels"; }

  FileBroker broker([&](const FileRequest&) { return file.string(); });
  FileRequest request;
  request.access = FileAccess::kRead;
  request.purpose = "Select a scene texture";
  CHECK(broker.request(request).refusal == sculper::plugins::BrokerRefusal::kNone);

  const PluginManifest manifest = manifest_with({Capability::kGeometry, Capability::kSceneRead});
  const auto plan = plan_launch(manifest, kPlugin, kScratch, broker);
  CHECK(plan.ok);
  CHECK(plan.reason.empty());
  // What was granted is exactly what the descriptor promised: the handshake compares the plugin's
  // claim against this, so a copy of the *narrowed* policy would be the wrong thing here.
  CHECK(plan.granted.count() == manifest.capabilities.count());
  CHECK(plan.granted == manifest.capabilities);
  CHECK(plan.policy.deny_network);
  CHECK(plan.policy.require);

  const std::set<std::string> paths = as_set(plan.policy.read_only_paths);
  CHECK(paths.count(kPlugin) == 1);
  CHECK(paths.count(fs::canonical(file).string()) == 1);
  // The granted file is a file, not a place to write: the plan's write side is the scratch directory
  // of a caching plugin and nothing else.
  CHECK(plan.policy.read_write_paths.size() == 1);

  // The profile's own rights survive the assembly unchanged.
  const PluginProfile profile = profile_for(manifest.capabilities, kPlugin, kScratch);
  for (const std::string& path : profile.policy.read_only_paths) {
    CHECK(paths.count(path) == 1);
  }

  broker.revoke_all();
  const auto after = plan_launch(manifest, kPlugin, kScratch, broker);
  CHECK(as_set(after.policy.read_only_paths).count(fs::canonical(file).string()) == 0);
  CHECK(after.policy.read_only_paths.size() == profile.policy.read_only_paths.size());

  fs::remove_all(directory, error);
}

void test_the_plan_is_the_same_decision_every_time() {
  FileBroker broker(nullptr);
  const PluginManifest manifest = manifest_with({Capability::kShading});
  const auto first = plan_launch(manifest, kPlugin, kScratch, broker);
  const auto second = plan_launch(manifest, kPlugin, kScratch, broker);
  CHECK(first.ok && second.ok);
  CHECK(first.policy.read_only_paths == second.policy.read_only_paths);
  CHECK(first.policy.read_write_paths == second.policy.read_write_paths);
  CHECK(first.policy.deny_network == second.policy.deny_network);
  CHECK(first.reason == second.reason);
}

void run_all() {
  test_a_manifest_without_capabilities_is_refused();
  test_a_manifest_without_a_directory_is_refused();
  test_network_is_refused_rather_than_dropped();
  test_a_refusal_always_names_itself();
  test_no_combination_gets_more_than_the_shared_default();
  test_declaring_more_never_takes_access_away();
  test_only_caching_capabilities_earn_the_scratch_directory();
  test_an_empty_scratch_directory_is_not_an_error();
  test_the_profile_asks_for_isolation();
  test_the_same_manifest_gives_the_same_profile();
  test_a_granted_file_joins_the_policy_and_a_revocation_leaves_it();
  test_a_refused_manifest_produces_no_policy_to_spawn_on();
  test_a_granted_plugin_gets_profile_plus_grants();
  test_the_plan_is_the_same_decision_every_time();
}

}  // namespace

int main() {
  std::printf("plugin profile\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
