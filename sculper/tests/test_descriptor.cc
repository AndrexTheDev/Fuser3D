// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The descriptor format: what a plugin author writes, and every way the reader refuses it.
//
// The claims this suite defends:
//
//  * **The accepted grammar is exactly what the header documents.** Every construct outside it is
//    refused with a sentence that names the line - not with "parse error", which tells an author
//    nothing and makes them guess.
//  * **A typo is named, not ignored.** `"capabilties"` must not mean "no capabilities": that is a
//    plugin that starts with no rights and fails at the first call. The same for a misspelled
//    capability, which would silently narrow what the author asked for.
//  * **A declaration is not a grant.** `network` is a legal entry in the file and the plan still
//    refuses it. A descriptor that lied about that would be the one place where the two layers could
//    disagree.
//  * **The wire id is derived, never invented.** `plugin_id_from_name` is stable, never zero, and the
//    manifest the descriptor produces carries the descriptor's capabilities unchanged.
//
// Run: make -C sculper/tests test

#include "../plugins/descriptor.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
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

using namespace sculper::plugins;

/// A descriptor that the reader must accept, so each case can change exactly one thing.
std::string good_descriptor() {
  return R"({
  "schema": 1,
  "id": "com.example.echo",
  "name": "Echo",
  "version": "0.1.0",
  "capabilities": ["geometry", "scene-read"]
})";
}

/// Asserts that `text` is refused, and that the refusal says `fragment`. A refusal nobody can read is
/// a refusal that will be reported as a bug in the host.
void refused(const std::string& text, const std::string& fragment, int line) {
  const DescriptorReport report = parse_descriptor(text);
  check(!report.ok, "the descriptor is refused", line);
  check(report.reason.find(fragment) != std::string::npos,
        "the refusal says \"" + fragment + "\", got: " + report.reason, line);
}

#define REFUSED(text, fragment) refused((text), (fragment), __LINE__)

/// The same descriptor with one line replaced, so a case reads as "this file, with this difference".
std::string with_line(const std::string& from, const std::string& to) {
  std::string text = good_descriptor();
  const std::size_t position = text.find(from);
  if (position == std::string::npos) return text;
  text.replace(position, from.size(), to);
  return text;
}

// ---- the accepted file -----------------------------------------------------------------------

void test_a_good_descriptor_is_read_completely() {
  const DescriptorReport report = parse_descriptor(good_descriptor());
  CHECK(report.ok);
  CHECK(report.reason.empty());
  CHECK(report.descriptor.id == "com.example.echo");
  CHECK(report.descriptor.name == "Echo");
  CHECK(report.descriptor.version == "0.1.0");
  CHECK(report.descriptor.capabilities.count() == 2);
  CHECK(report.descriptor.capabilities.has(Capability::kGeometry));
  CHECK(report.descriptor.capabilities.has(Capability::kSceneRead));
  CHECK(!report.descriptor.capabilities.has(Capability::kShading));
}

void test_the_manifest_carries_the_declaration_unchanged() {
  const DescriptorReport report = parse_descriptor(good_descriptor());
  CHECK(report.ok);
  if (!report.ok) return;
  const PluginManifest wire = report.descriptor.manifest();
  CHECK(wire.capabilities == report.descriptor.capabilities);
  CHECK(wire.plugin_id == plugin_id_from_name("com.example.echo"));
  CHECK(wire.plugin_id != 0);  // 0 is "no plugin" on the wire, and the decoder refuses it
  CHECK(wire.version.major == 1);
  CHECK(wire.version.minor == 0);

  // The id is derived, so two runs and two hosts agree without a registry: same name, same number.
  CHECK(plugin_id_from_name("com.example.echo") == plugin_id_from_name("com.example.echo"));
  CHECK(plugin_id_from_name("com.example.echo") != plugin_id_from_name("com.example.other"));
}

void test_the_order_of_keys_does_not_matter() {
  const std::string reordered = R"({
  "capabilities": ["shading"],
  "version": "2.10.3",
  "name": "Shades",
  "id": "org.example.shades",
  "schema": 1
})";
  const DescriptorReport report = parse_descriptor(reordered);
  CHECK(report.ok);
  CHECK(report.descriptor.capabilities.has(Capability::kShading));
  CHECK(report.descriptor.version == "2.10.3");
}

void test_escapes_are_decoded_and_nothing_else() {
  const std::string escaped = with_line(R"("name": "Echo",)", R"("name": "Ech\u00f6 \"quoted\"",)");
  const DescriptorReport report = parse_descriptor(escaped);
  CHECK(report.ok);
  // \u00f6 is two UTF-8 bytes; the escape is decoded, not passed through as six characters.
  CHECK(report.descriptor.name == "Ech\xC3\xB6 \"quoted\"");
}

void test_network_is_a_declaration_and_the_plan_is_the_grant() {
  // The descriptor may say it; this build has no socket broker, so `plan_launch` refuses it later.
  // Two layers, two decisions - and the reader must not collapse them.
  const std::string text = with_line(R"(["geometry", "scene-read"])", R"(["network"])");
  const DescriptorReport report = parse_descriptor(text);
  CHECK(report.ok);
  CHECK(report.descriptor.capabilities.has(Capability::kNetwork));
}

// ---- the grammar that is refused ---------------------------------------------------------------

void test_the_grammar_is_exactly_what_the_header_says() {
  REFUSED("", "the file is empty");
  REFUSED("[]", "expected an object");
  REFUSED("\"text\"", "expected an object");
  REFUSED("{}", "no \"schema\"");
  REFUSED(good_descriptor() + "\n{}", "text after the object");
  REFUSED("{", "expected a key in double quotes");
  REFUSED("{\"schema\" 1}", "expected ':' after the key");
  REFUSED("{\"schema\": 1 \"id\": \"a\"}", "expected ',' or '}'");
  REFUSED("{\"schema\": 1,}", "expected a key in double quotes");
  REFUSED("{\"schema\": 1.0}", "fractional number");
  REFUSED("{\"schema\": 01}", "leading zero");
  REFUSED("{\"schema\": true}", "literal");
  REFUSED("{\"schema\": null}", "literal");
  REFUSED("{\"schema\": {\"a\": 1}}", "nested object");
  REFUSED("{\"capabilities\": [1]}", "holds strings");
  REFUSED("{\"capabilities\": [[\"a\"]]}", "array inside an array");
  REFUSED("{\"name\": 'Echo'}", "single quotes");
  REFUSED("{\"name\": \"Echo}", "the string is not closed");
  REFUSED("// a comment\n{}", "expected an object");
  REFUSED("{\"name\": \"a\\qb\"}", "unknown escape");
  REFUSED("{\"name\": \"a\\ud800b\"}", "outside the BMP");
  REFUSED("{\"name\": \"a\tb\"}", "control character");
  REFUSED("\xEF\xBB\xBF" "{\"schema\": 1}", "byte-order mark");
  REFUSED(std::string(kDescriptorMaxBytes + 1, ' '), "more than the");
}

void test_a_key_that_is_not_there_is_not_a_key() {
  // The typo that would otherwise mean "no capabilities" and produce a plugin with no rights.
  REFUSED(with_line(R"("capabilities":)", R"("capabilties":)"), "unknown key \"capabilties\"");
  REFUSED(with_line(R"("capabilities":)", R"("capabilties":)"), "did you mean \"capabilities\"");
  REFUSED(with_line(R"("version":)", R"("versoin":)"), "did you mean \"version\"");
  // A key that is not close to anything gets no guess rather than a wrong one.
  REFUSED(with_line(R"("version": "0.1.0",)", R"("version": "0.1.0", "author": "x",)"),
         "unknown key \"author\"");
}

void test_a_key_twice_is_a_refusal_not_last_one_wins() {
  const std::string doubled = with_line(R"("name": "Echo",)",
                                        R"("name": "Echo", "name": "Other",)");
  REFUSED(doubled, "appears twice");
}

// ---- the values ---------------------------------------------------------------------------------

void test_the_schema_is_a_number_and_this_build_reads_one() {
  REFUSED(with_line("\"schema\": 1", "\"schema\": 2"), "is not a schema this build reads");
  REFUSED(with_line("\"schema\": 1", "\"schema\": \"1\""), "schema must be an integer");
  const DescriptorReport report = parse_descriptor(with_line("\"schema\": 1", "\"schema\": 1"));
  CHECK(report.ok);
}

void test_the_id_rules_each_have_their_own_sentence() {
  REFUSED(with_line(R"("id": "com.example.echo")", R"("id": "Com.Example.Echo")"),
          "uppercase letter");
  REFUSED(with_line(R"("id": "com.example.echo")", R"("id": "com/example")"),
          "is not one of a-z");
  REFUSED(with_line(R"("id": "com.example.echo")", R"("id": ".echo")"),
          "starts with");
  REFUSED(with_line(R"("id": "com.example.echo")", R"("id": "")"), "it is empty");
  REFUSED(with_line(R"("id": "com.example.echo")", R"("id": ")" + std::string(129, 'a') + "\""),
          "longer than 128");
  const DescriptorReport report = parse_descriptor(with_line(
      R"("id": "com.example.echo")", R"("id": "com.example.echo_2-beta")"));
  CHECK(report.ok);
}

void test_the_name_is_for_a_human_and_has_limits() {
  REFUSED(with_line(R"("name": "Echo")", R"("name": "")"), "1 to 64 bytes");
  REFUSED(with_line(R"("name": "Echo")", R"("name": " Echo")"), "1 to 64 bytes");
  REFUSED(with_line(R"("name": "Echo")", R"("name": ")" + std::string(65, 'x') + "\""),
          "1 to 64 bytes");
  const DescriptorReport report = parse_descriptor(with_line(
      R"("name": "Echo")", R"("name": "Echo \/ Echo 2")"));
  CHECK(report.ok);
  CHECK(report.descriptor.name == "Echo / Echo 2");
}

void test_the_version_is_three_groups_of_digits() {
  REFUSED(with_line(R"("version": "0.1.0")", R"("version": "1.2")"), "three groups of digits");
  REFUSED(with_line(R"("version": "0.1.0")", R"("version": "1.2.3.4")"), "three groups of digits");
  REFUSED(with_line(R"("version": "0.1.0")", R"("version": "1..3")"), "three groups of digits");
  REFUSED(with_line(R"("version": "0.1.0")", R"("version": "1.2.123456")"), "three groups of digits");
  // A fractional number never reaches the version rules: the grammar has integers only, and saying so
  // is more useful than "version must be a string" for a file that also put a float there.
  REFUSED(with_line(R"("version": "0.1.0")", R"("version": 1.2)"), "fractional number");
  REFUSED(with_line(R"("version": "0.1.0")", R"("version": 1)"), "version must be a string");
  const DescriptorReport report = parse_descriptor(with_line(
      R"("version": "0.1.0")", R"("version": "12.0.15")"));
  CHECK(report.ok);
  CHECK(report.descriptor.version == "12.0.15");
}

void test_capabilities_are_named_not_guessed() {
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"([])"), "capabilities is empty");
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"("geometry")"), "must be an array");
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"(["geometri"])"), "unknown capability");
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"(["geometri"])"),
          "did you mean \"geometry\"");
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"(["scene_read"])"),
          "did you mean \"scene-read\"");
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"(["geometry", "geometry"])"), "listed twice");
  // A name that is not close to any capability gets no guess.
  REFUSED(with_line(R"(["geometry", "scene-read"])", R"(["filesystem"])"), "unknown capability");
}

void test_a_missing_key_says_what_it_is_for() {
  const std::string without_capabilities = R"({
  "schema": 1,
  "id": "com.example.echo",
  "name": "Echo",
  "version": "0.1.0"
})";
  REFUSED(without_capabilities, "no \"capabilities\"");
  REFUSED(with_line(R"("id": "com.example.echo",)", ""), "no \"id\"");
  REFUSED(with_line(R"("name": "Echo",)", ""), "no \"name\"");
  REFUSED(with_line(R"("version": "0.1.0",)", ""), "no \"version\"");
}

// ---- the suggestion helper, and the file --------------------------------------------------------

void test_a_suggestion_has_to_be_close() {
  CHECK(suggest_from("capabilties", {"capabilities", "schema"}) == "capabilities");
  CHECK(suggest_from("versoin", {"version", "name"}) == "version");
  CHECK(suggest_from("filesystem", {"geometry", "shading", "network"}).empty());
  CHECK(suggest_from("", std::vector<std::string>{"schema"}).empty());  // nothing is close to nothing
}

std::string scratch_file(const std::string& name) {
  std::error_code error;
  const std::filesystem::path base = std::filesystem::temp_directory_path(error);
  return (base / name).string();
}

void test_a_file_on_disk_is_read_and_a_missing_one_is_said_out_loud() {
  const std::string path = scratch_file("sculper-descriptor-test.json");
  {
    std::ofstream out(path, std::ios::binary);
    out << good_descriptor();
  }
  const DescriptorReport read = read_descriptor(path);
  CHECK(read.ok);
  CHECK(read.descriptor.id == "com.example.echo");

  // A descriptor with one mistake: the path is part of the sentence, because "line 4" alone does not
  // say which file the author has to open.
  {
    std::ofstream out(path, std::ios::binary);
    out << with_line(R"("capabilities":)", R"("capabilties":)");
  }
  const DescriptorReport broken = read_descriptor(path);
  CHECK(!broken.ok);
  CHECK(broken.reason.find(path) != std::string::npos);
  CHECK(broken.reason.find("line 6") != std::string::npos);
  CHECK(broken.reason.find("capabilties") != std::string::npos);

  const DescriptorReport missing = read_descriptor(scratch_file("sculper-no-such-descriptor.json"));
  CHECK(!missing.ok);
  CHECK(!missing.reason.empty());

  std::error_code error;
  std::filesystem::remove(path, error);

  // A directory is not a descriptor, and the reason says so instead of reading nothing.
  const DescriptorReport directory = read_descriptor(std::filesystem::temp_directory_path().string());
  CHECK(!directory.ok);
}

void run_all() {
  test_a_good_descriptor_is_read_completely();
  test_the_manifest_carries_the_declaration_unchanged();
  test_the_order_of_keys_does_not_matter();
  test_escapes_are_decoded_and_nothing_else();
  test_network_is_a_declaration_and_the_plan_is_the_grant();
  test_the_grammar_is_exactly_what_the_header_says();
  test_a_key_that_is_not_there_is_not_a_key();
  test_a_key_twice_is_a_refusal_not_last_one_wins();
  test_the_schema_is_a_number_and_this_build_reads_one();
  test_the_id_rules_each_have_their_own_sentence();
  test_the_name_is_for_a_human_and_has_limits();
  test_the_version_is_three_groups_of_digits();
  test_capabilities_are_named_not_guessed();
  test_a_missing_key_says_what_it_is_for();
  test_a_suggestion_has_to_be_close();
  test_a_file_on_disk_is_read_and_a_missing_one_is_said_out_loud();
}

}  // namespace

int main() {
  std::printf("plugin descriptor\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
