// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "plugin_check.h"

#include "../plugins/file_broker.h"
#include "../plugins/plugin_profile.h"
#include "../plugins/session.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace sculper::app {
namespace {

using sculper::plugins::Capability;
using sculper::plugins::CapabilitySet;
using sculper::plugins::FileBroker;
using sculper::plugins::LaunchPlan;
using sculper::plugins::LaunchRequest;
using sculper::plugins::plan_launch;
using sculper::plugins::PluginManifest;
using sculper::plugins::PluginSession;
using sculper::plugins::RequestType;
using sculper::plugins::required_capability;

std::string parent_directory(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

/// A directory the plugin may write to - the same thing a real host gives it. Without one the plan
/// would start a plugin with no writable path at all, which is a configuration nothing runs in.
std::string make_scratch() {
  std::error_code error;
  const std::filesystem::path base = std::filesystem::temp_directory_path(error);
  if (error) return std::string();
  const std::filesystem::path candidate = base / "sculper-plugin-check";
  std::filesystem::create_directories(candidate, error);
  if (error) return std::string();
  return candidate.string();
}

/// The first request type the granted capabilities actually allow. `required_capability` is the one
/// mapping from request to capability, so this cannot disagree with the host about what a call needs.
RequestType first_allowed_request(const CapabilitySet& granted) {
  for (const RequestType type :
       {RequestType::kAddMesh, RequestType::kEvaluateMaterial, RequestType::kQueryScene,
        RequestType::kModifyScene, RequestType::kDrawPanel}) {
    if (granted.has(required_capability(type))) return type;
  }
  return RequestType::kQueryScene;
}

const char* request_name(RequestType type) {
  switch (type) {
    case RequestType::kAddMesh:
      return "add-mesh";
    case RequestType::kEvaluateMaterial:
      return "evaluate-material";
    case RequestType::kQueryScene:
      return "query-scene";
    case RequestType::kModifyScene:
      return "modify-scene";
    case RequestType::kDrawPanel:
      return "draw-panel";
  }
  return "unknown";
}

}  // namespace

std::vector<std::string> capability_names() { return sculper::plugins::capability_names(); }

bool parse_capabilities(const std::string& text, CapabilitySet* out, std::string* unknown) {
  if (out == nullptr) return false;
  // The out-parameter is cleared first: a caller that reports "unknown capability: X" after a call
  // that succeeded would otherwise read the previous call's typo, which is a wrong sentence rather
  // than a missing one.
  if (unknown != nullptr) unknown->clear();
  bool any = false;
  std::size_t start = 0;
  while (start <= text.size()) {
    const std::size_t comma = text.find(',', start);
    const std::string name = text.substr(start, comma == std::string::npos ? std::string::npos
                                                                          : comma - start);
    if (!name.empty()) {
      Capability capability = Capability::kGeometry;
      if (!sculper::plugins::capability_from_name(name, &capability)) {
        if (unknown != nullptr) *unknown = name;
        return false;
      }
      out->add(capability);
      any = true;
    }
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return any;
}

PluginCheckReport run_plugin_check(const PluginCheckRequest& request) {
  const std::string& program = request.program;
  PluginCheckReport report;
  // Every check brings its own sentence for both outcomes: "FAIL the program exists" is not a
  // diagnosis, and a report whose failing line reads like a success is worse than no report.
  auto add = [&report](bool ok, std::string when_ok, std::string when_failed) {
    report.checks.push_back(PluginCheckLine{ok, ok ? std::move(when_ok) : std::move(when_failed)});
  };
  auto finish = [&report](int exit_code) {
    std::size_t passed = 0;
    for (const PluginCheckLine& line : report.checks) passed += line.ok ? 1 : 0;
    if (exit_code == 0) {
      report.verdict = "plugin-check: " + std::to_string(passed) + " of " +
                       std::to_string(report.checks.size()) + " checks passed";
    } else {
      for (const PluginCheckLine& line : report.checks) {
        if (!line.ok) {
          report.verdict = "plugin-check: " + line.text;
          break;
        }
      }
      if (report.verdict.empty()) report.verdict = "plugin-check: nothing was checked";
    }
    report.exit_code = exit_code;
    return report;
  };

  // 1. Is there a file at all? A path that does not exist is a usage error, not a plugin verdict -
  //    and it is checked before a policy is built from a directory that is not there either.
  std::error_code error;
  const bool exists = std::filesystem::is_regular_file(program, error) && !error;
  add(exists, "the program exists: " + program, "there is no program at " + program);
  if (!exists) return finish(2);

  // 2. Where the declaration comes from. A descriptor next to the binary is the path an author does
  //    not have to configure; `--capability` is the one-liner, and when both exist they have to
  //    agree - two sources of truth that disagree are worse than one.
  const std::string descriptor_path =
      request.descriptor_path.empty()
          ? parent_directory(program) + "/" + sculper::plugins::kDescriptorFileName
          : request.descriptor_path;
  std::error_code descriptor_error;
  const bool have_descriptor =
      std::filesystem::is_regular_file(descriptor_path, descriptor_error) && !descriptor_error;

  PluginManifest manifest;
  manifest.plugin_id = 0;
  if (have_descriptor) {
    const sculper::plugins::DescriptorReport descriptor =
        sculper::plugins::read_descriptor(descriptor_path);
    if (!descriptor.ok) {
      add(false, "", "the descriptor is refused: " + descriptor.reason);
      std::error_code cleanup;
      std::filesystem::remove_all(make_scratch(), cleanup);
      return finish(2);
    }
    const sculper::plugins::PluginDescriptor& declared = descriptor.descriptor;
    add(true,
        "the descriptor reads: " + declared.id + " " + declared.version + ", " +
            std::to_string(declared.capabilities.count()) + " declared capability(ies)",
        "");
    if (request.declared_on_command_line &&
        request.declared != declared.capabilities) {
      add(false, "",
          "the command line and the descriptor disagree: " + std::to_string(request.declared.count()) +
              " capability(ies) there, " + std::to_string(declared.capabilities.count()) +
              " here; a declaration has one source");
      std::error_code cleanup;
      std::filesystem::remove_all(make_scratch(), cleanup);
      return finish(2);
    }
    if (request.declared_on_command_line) {
      add(true, "the command line and the descriptor declare the same capability(ies)", "");
    }
    manifest = declared.manifest();
  } else if (request.declared_on_command_line) {
    // No descriptor: the id is not a permission, and the session compares capabilities, not ids, so
    // zero is honest here.
    manifest.capabilities = request.declared;
    add(true, "there is no descriptor next to the program; the capabilities came from the command line",
        "");
  } else {
    add(false, "",
        "there is no descriptor at " + descriptor_path +
            " and no --capability was given; the format is four keys and one array (plugin.json)");
    return finish(2);
  }
  const CapabilitySet expected = manifest.capabilities;
  const std::string scratch = make_scratch();
  FileBroker broker(nullptr);
  const LaunchPlan plan = plan_launch(manifest, parent_directory(program), scratch, broker);
  add(plan.ok, "the plan allows " + std::to_string(plan.granted.count()) + " declared capability(ies)",
      "the plan refuses it before a process exists: " + plan.reason);
  if (!plan.ok) {
    std::error_code cleanup;
    if (!scratch.empty()) std::filesystem::remove_all(scratch, cleanup);
    return finish(2);
  }

  LaunchRequest launch;
  launch.program = program;
  PluginSession session = PluginSession::open(plan, launch);
  if (!session.ok()) {
    const std::uint32_t unrequested = session.report().handshake.unrequested_capabilities;
    add(false, "", "it did not get to work: " + session.report().reason);
    std::error_code cleanup;
    if (!scratch.empty()) std::filesystem::remove_all(scratch, cleanup);
    // A plugin that claims more than it was granted is one more "your descriptor and this program
    // disagree"; a plugin that never spoke at all is the plugin's own problem.
    return finish(unrequested != 0 ? 2 : 1);
  }
  add(true, "it announced itself and the handshake accepted it", "");
  // A plugin that speaks an older minor is fine; one that speaks a newer one is refused above. This
  // line exists so the reader knows which version actually governs the calls that follow.
  add(!session.report().handshake.version_skew,
      "the protocol it speaks is the one this build speaks",
      "the plugin is older than this build: the protocol was negotiated down");

  // 3. One call. The request type is the first one the granted capabilities allow, so a plugin that
  //    only reads the scene is never asked to modify it - and the answer has to come back, which is
  //    the difference between "the process is alive" and "the pipe works in both directions".
  const RequestType type = first_allowed_request(expected);
  std::uint8_t payload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  std::vector<std::uint8_t> reply;
  const sculper::plugins::CallOutcome outcome =
      session.call(type, payload, static_cast<std::uint32_t>(sizeof(payload)), &reply);
  const bool answered = outcome == sculper::plugins::CallOutcome::kOk;
  add(answered,
      std::string("it answered a call (") + request_name(type) + ", " +
          std::to_string(sizeof(payload)) + " bytes in, " + std::to_string(reply.size()) +
          " bytes back)",
      std::string("it did not answer a ") + request_name(type) + " call");

  // 4. And it stops. A plugin that answers and then refuses to die is a process leak, which the host
  //    will hit on every reload.
  session.close();
  const bool stopped = session.transport() == nullptr || !session.transport()->alive();
  add(stopped, "it stopped when asked", "it was still running after it was told to stop");

  std::error_code cleanup;
  if (!scratch.empty()) std::filesystem::remove_all(scratch, cleanup);
  bool all_ok = true;
  for (const PluginCheckLine& line : report.checks) all_ok = all_ok && line.ok;
  return finish(all_ok ? 0 : 1);
}

PluginCheckReport run_plugin_check(const std::string& program, const CapabilitySet& expected) {
  PluginCheckRequest request;
  request.program = program;
  request.declared = expected;
  request.declared_on_command_line = true;
  return run_plugin_check(request);
}

}  // namespace sculper::app
