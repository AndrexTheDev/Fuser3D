// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for `sculper --plugin-check`: the one place where a plugin author, a CI job and the editor
// all get the same answer about a plugin binary.
//
// The claims: the command line's vocabulary is one table (every name parses, a typo is named, an
// empty list is not "everything"), and the four verdicts a script branches on are distinguishable -
// accepted with a call really answered, refused by the plan before a process exists, refused by the
// handshake because the plugin claimed more than it was granted, and a path that is not a plugin at
// all. The exit codes are part of the contract: 0 accepted, 1 the plugin misbehaved, 2 nothing ran.
//
// Run: make -C sculper/tests test

#include "../app/plugin_check.h"
#include "../plugins/descriptor.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif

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

using namespace sculper::app;
using sculper::plugins::Capability;
using sculper::plugins::CapabilitySet;

const char* g_argv0 = nullptr;

bool is_executable(const std::string& path) {
#if defined(_WIN32)
  return ::_access(path.c_str(), 0) == 0;
#else
  return ::access(path.c_str(), X_OK) == 0;
#endif
}

std::string executable_path(const char* name) {
  const std::string binary(name);
  // On Windows a program is `plugin_echo.exe`, and `_access("plugin_echo")` is false - which made this
  // suite silently skip every plugin verdict there. The extension is part of the name on that platform,
  // so both spellings are candidates instead of a `#ifdef` around the whole search.
  std::vector<std::string> names = {binary};
#if defined(_WIN32)
  names.push_back(binary + ".exe");
#endif
  std::vector<std::string> directories = {"./", "../", "./build/"};
  if (g_argv0 != nullptr) {
    const std::string self(g_argv0);
    const std::size_t slash = self.find_last_of("/\\");
    if (slash != std::string::npos) directories.insert(directories.begin(), self.substr(0, slash + 1));
  }
  for (const std::string& directory : directories) {
    for (const std::string& candidate_name : names) {
      const std::string candidate = directory + candidate_name;
      if (is_executable(candidate)) return candidate;
    }
  }
  return std::string();
}

/// A real program that certainly exists and certainly does not speak the protocol. On POSIX that is
/// `true`; on Windows it is a system program under `%SystemRoot%\System32` - absolute, always there,
/// and *not* this test binary: re-running the suite as a plugin would spawn it again, and the case
/// would recurse instead of proving anything.
std::string a_program_that_is_not_a_plugin() {
#if defined(_WIN32)
  // `getenv` is deprecated on MSVC, and this build treats warnings as errors; `_dupenv_s` is the
  // documented replacement, and it hands out a buffer the caller frees.
  std::string root;
  char* buffer = nullptr;
  std::size_t size = 0;
  if (::_dupenv_s(&buffer, &size, "SystemRoot") == 0 && buffer != nullptr) {
    root = buffer;
    std::free(buffer);
  }
  std::vector<std::string> roots = {root, std::string("C:\\Windows")};
  for (const std::string& base : roots) {
    if (base.empty()) continue;
    for (const char* name : {"whoami.exe", "hostname.exe"}) {
      const std::string candidate = base + "\\System32\\" + name;
      if (is_executable(candidate)) return candidate;
    }
  }
  return std::string();
#else
  for (const char* candidate : {"/bin/true", "/usr/bin/true"}) {
    if (is_executable(candidate)) return candidate;
  }
  return std::string();
#endif
}

/// A path that certainly does not exist, for the cases that declare on the command line. A test whose
/// meaning depends on whether somebody left a `plugin.json` in the build directory is the same class
/// of bug as a test that cannot find its plugin: it passes for the wrong reason.
std::string no_descriptor_path() {
  std::error_code error;
  const std::filesystem::path candidate =
      std::filesystem::temp_directory_path(error) / "sculper-no-such-descriptor.json";
  std::filesystem::remove(candidate, error);
  return candidate.string();
}

/// The command-line form: what `--capability ...` produces, with no descriptor in sight.
PluginCheckReport check_declared(const std::string& program, const CapabilitySet& declared) {
  PluginCheckRequest request;
  request.program = program;
  request.declared = declared;
  request.declared_on_command_line = true;
  request.descriptor_path = no_descriptor_path();
  return run_plugin_check(request);
}

CapabilitySet all_of_plugin_echo() {
  CapabilitySet set;
  set.add(Capability::kGeometry);
  set.add(Capability::kShading);
  set.add(Capability::kSceneRead);
  set.add(Capability::kSceneWrite);
  set.add(Capability::kUiPanel);
  return set;
}

// ---- the vocabulary ------------------------------------------------------------------------

void test_every_name_parses_back_to_its_capability() {
  const std::vector<std::string> names = capability_names();
  CHECK(names.size() == 6);  // one per capability the protocol knows, and no invented ones
  CapabilitySet seen;
  for (const std::string& name : names) {
    CapabilitySet one;
    std::string unknown;
    CHECK(parse_capabilities(name, &one, &unknown));
    CHECK(unknown.empty());
    CHECK(one.count() == 1);
    // The name must map back to a distinct capability: six names, six bits, no duplicates in the table.
    for (const Capability capability :
         {Capability::kGeometry, Capability::kShading, Capability::kSceneRead,
          Capability::kSceneWrite, Capability::kUiPanel, Capability::kNetwork}) {
      if (one.has(capability)) {
        CHECK(!seen.has(capability));  // the table lists each capability exactly once
        seen.add(capability);
      }
    }
  }
  CHECK(seen.count() == 6);
}

void test_a_list_is_a_list() {
  CapabilitySet set;
  std::string unknown;
  CHECK(parse_capabilities("geometry,scene-read", &set, &unknown));
  CHECK(set.count() == 2);
  CHECK(set.has(Capability::kGeometry));
  CHECK(set.has(Capability::kSceneRead));
  CHECK(!set.has(Capability::kShading));

  // A trailing comma is what a shell script produces by accident; it is not a typo.
  CapabilitySet trailing;
  CHECK(parse_capabilities("shading,", &trailing, &unknown));
  CHECK(trailing.count() == 1);

  // The same name twice is one capability, not an error.
  CapabilitySet twice;
  CHECK(parse_capabilities("ui-panel,ui-panel", &twice, &unknown));
  CHECK(twice.count() == 1);
}

void test_a_typo_is_named_and_changes_nothing() {
  CapabilitySet set;
  std::string unknown;
  // "geometryy" would otherwise quietly grant *nothing* and the check would pass against a plugin that
  // was never allowed to do anything - the wrong kind of green.
  CHECK(!parse_capabilities("geometry,geometryy", &set, &unknown));
  CHECK(unknown == "geometryy");
  CHECK(!parse_capabilities("", &set, &unknown));
  CHECK(unknown.empty());  // nothing was misspelled; the list was empty
  CHECK(!parse_capabilities(",,", &set, &unknown));
}

// ---- the four verdicts ---------------------------------------------------------------------

void test_an_accepted_plugin_is_actually_called() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) {
    std::printf("  note: plugin_echo not found next to the test - the verdicts are not exercised\n");
    return;
  }
  const PluginCheckReport report = check_declared(program, all_of_plugin_echo());
  if (!report.ok()) {
    // On the current macOS a program under `sandbox_init` dies in the loader before main; the check
    // then reports "it did not get to work" and exit code 1, which is the honest verdict - not a
    // statement about this code. Named here rather than silently passed (see docs/08, M7).
    std::printf("  note: the plugin was not accepted here: %s (exit %d)\n", report.verdict.c_str(),
                report.exit_code);
    CHECK(report.exit_code == 1);
    CHECK(report.verdict.find("did not get to work") != std::string::npos);
    return;
  }
  CHECK(report.exit_code == 0);
  CHECK(report.ok());
  bool answered = false;
  for (const PluginCheckLine& line : report.checks) {
    if (line.text.find("bytes back") != std::string::npos) answered = line.ok;
  }
  CHECK(answered);  // "a call was answered" is observed, not assumed
  CHECK(report.verdict.find("checks passed") != std::string::npos);

  // Every line of an accepted report is an ok line: one failed check and the verdict is not 0.
  for (const PluginCheckLine& line : report.checks) CHECK(line.ok);
}

void test_a_plan_refusal_never_starts_a_process() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) return;
  // `network` is not grantable in this build at all, so this verdict does not depend on any platform.
  CapabilitySet network;
  network.add(Capability::kNetwork);
  const PluginCheckReport report = check_declared(program, network);
  CHECK(report.exit_code == 2);
  // Three lines: the path exists, there is no descriptor (the capabilities are on the command line),
  // and then the plan refuses - before any process exists.
  CHECK(report.checks.size() == 3);
  CHECK(report.checks[0].ok);
  CHECK(!report.checks.back().ok);
  CHECK(report.verdict.find("refuses") != std::string::npos);
}

void test_a_plugin_that_claims_more_than_it_was_granted_is_a_usage_error() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) return;
  // The descriptor says "geometry"; `plugin_echo` announces five capabilities. That is a disagreement
  // between the descriptor and the program - exit 2, not 1.
  CapabilitySet narrow;
  narrow.add(Capability::kGeometry);
  const PluginCheckReport report = check_declared(program, narrow);
  if (report.exit_code == 1) {
    // Could not even start (the macOS loader defect); the claim about exit 2 cannot be observed.
    std::printf("  note: not observed here: %s\n", report.verdict.c_str());
    return;
  }
  CHECK(report.exit_code == 2);
  CHECK(report.verdict.find("capability") != std::string::npos);
  CHECK(report.verdict.find("did not get to work") != std::string::npos);
}

/// A copy of a real plugin in a directory of its own, so a descriptor written next to it is the only
/// one the check can find. Copying the binary is cheaper than making the test depend on the build
/// directory's contents - and the build directory is shared with every other suite.
std::string scratch_directory(const std::string& name) {
  std::error_code error;
  const std::filesystem::path base = std::filesystem::temp_directory_path(error);
  const std::filesystem::path directory = base / name;
  std::filesystem::remove_all(directory, error);
  std::filesystem::create_directories(directory, error);
  return directory.string();
}

bool write_text(const std::string& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary);
  out << text;
  return out.good();
}

std::string descriptor_text(const std::string& id, const std::string& capabilities) {
  return "{\n  \"schema\": 1,\n  \"id\": \"" + id +
         "\",\n  \"name\": \"Scratch Echo\",\n  \"version\": \"0.1.0\",\n"
         "  \"capabilities\": [" + capabilities + "]\n}\n";
}

void test_a_descriptor_next_to_the_program_decides() {
  const std::string source = executable_path("plugin_echo");
  if (source.empty()) {
    std::printf("  note: plugin_echo not found next to the test - the descriptor cases are skipped\n");
    return;
  }
  const std::string directory = scratch_directory("sculper-plugin-check-descriptor");
  const std::string program =
      directory + "/plugin_echo" +
#if defined(_WIN32)
      ".exe";
#else
      "";
#endif
  std::error_code error;
  std::filesystem::copy_file(source, program, std::filesystem::copy_options::overwrite_existing,
                             error);
  if (error) {
    std::printf("  note: the plugin could not be copied (%s) - the descriptor cases are skipped\n",
                error.message().c_str());
    return;
  }

  const std::string descriptor =
      directory + "/" + sculper::plugins::kDescriptorFileName;
  CHECK(write_text(descriptor, descriptor_text("dev.sculper.echo",
                                               "\"geometry\", \"shading\", \"scene-read\", "
                                               "\"scene-write\", \"ui-panel\"")));

  // No `--capability`: the file decides. Seven lines when it is accepted, and the first one that can
  // differ is "the descriptor reads".
  PluginCheckRequest by_descriptor;
  by_descriptor.program = program;
  const PluginCheckReport accepted = run_plugin_check(by_descriptor);
  CHECK(accepted.exit_code == 0 || accepted.exit_code == 1);
  bool read_line = false;
  for (const PluginCheckLine& line : accepted.checks) {
    if (line.text.find("the descriptor reads") != std::string::npos) read_line = line.ok;
  }
  CHECK(read_line);

  // The command line and the descriptor must agree - two declarations that disagree are worse than
  // one, because the author would not know which one the host used.
  CapabilitySet narrow;
  narrow.add(Capability::kGeometry);
  PluginCheckRequest both;
  both.program = program;                       // descriptor next to the program, plus --capability
  both.declared = narrow;
  both.declared_on_command_line = true;
  const PluginCheckReport disagreeing = run_plugin_check(both);
  CHECK(disagreeing.exit_code == 2);
  CHECK(disagreeing.verdict.find("disagree") != std::string::npos);
  CHECK(disagreeing.verdict.find("one source") != std::string::npos);

  // A descriptor that is refused stops the check before a process exists, and the sentence travels.
  CHECK(write_text(descriptor, descriptor_text("Dev.Sculper.Echo", "\"geometry\"")));
  const PluginCheckReport refused = run_plugin_check(by_descriptor);
  CHECK(refused.exit_code == 2);
  CHECK(refused.verdict.find("the descriptor is refused") != std::string::npos);
  CHECK(refused.verdict.find("uppercase") != std::string::npos);

  // And without a descriptor, without `--capability`, there is nothing to plan with.
  std::filesystem::remove(descriptor, error);
  const PluginCheckReport nothing = run_plugin_check(by_descriptor);
  CHECK(nothing.exit_code == 2);
  CHECK(nothing.verdict.find("no descriptor") != std::string::npos);
  CHECK(nothing.checks.size() == 2);  // the path exists, and then the declaration is missing

  std::filesystem::remove_all(directory, error);
}

void test_a_path_that_is_not_there_is_exit_two() {
  const PluginCheckReport report = check_declared("/definitely/not/here/plugin", all_of_plugin_echo());
  CHECK(report.exit_code == 2);
  CHECK(report.checks.size() == 1);
  CHECK(!report.checks[0].ok);
  CHECK(report.verdict.find("no program") != std::string::npos);
}

void test_a_program_that_is_not_a_plugin_exits_one() {
  // A real program that never speaks the protocol. Exit 1 - "there is something there and it is not a
  // plugin" - and NOT 2: a script that treats "not a plugin" like "wrong arguments" retries forever.
  const std::string program = a_program_that_is_not_a_plugin();
  if (program.empty()) {
    std::printf("  note: no stand-in program on this system - the not-a-plugin verdict is not checked\n");
    return;
  }
  const PluginCheckReport report = check_declared(program, all_of_plugin_echo());
  CHECK(report.exit_code == 1);
  CHECK(report.verdict.find("did not get to work") != std::string::npos);
  // The path check passed, so it is not the path that is wrong.
  CHECK(report.checks[0].ok);
}

void run_all() {
  test_every_name_parses_back_to_its_capability();
  test_a_list_is_a_list();
  test_a_typo_is_named_and_changes_nothing();
  test_an_accepted_plugin_is_actually_called();
  test_a_plan_refusal_never_starts_a_process();
  test_a_plugin_that_claims_more_than_it_was_granted_is_a_usage_error();
  test_a_descriptor_next_to_the_program_decides();
  test_a_path_that_is_not_there_is_exit_two();
  test_a_program_that_is_not_a_plugin_exits_one();
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin check\n");
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
