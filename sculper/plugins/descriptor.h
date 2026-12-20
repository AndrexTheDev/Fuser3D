// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A plugin's descriptor: the file that says, in the author's words, what the plugin is and what it
// wants. Until now the descriptor existed only as a `PluginManifest` a host built in memory, which
// meant there was no answer to "how does a plugin author tell us what it needs?" - the answer was a
// C++ test. This is the file format, and it is deliberately the smallest one that carries the four
// facts the host needs: schema, id, name, version, capabilities.
//
// **One format, not a JSON library.** The file is JSON, but this reader accepts exactly the grammar
// below and refuses everything else with a sentence. That is a deliberate choice, not a limitation to
// be apologised for: a plugin descriptor is read once, before anything is started, and a parser that
// quietly accepts a superset is a parser that will one day accept a file whose author meant something
// else. Everything that is refused is refused by name, because "parse error" tells a plugin author
// nothing.
//
//     value       := object
//     object      := '{' ( pair ( ',' pair )* )? '}'
//     pair        := string ':' ( string | integer | array )
//     array       := '[' ( string ( ',' string )* )? ']'
//     string      := '"' ( any byte except '"' '\\' and control | escape )* '"'
//     integer     := '0' | [1-9][0-9]*
//     escape      := '\\' ( '"' | '\\' | '/' | 'b' | 'f' | 'n' | 'r' | 't' | 'u' 4 hex )
//
// Not accepted, each with its own sentence: nested objects, arrays of anything but strings, floating
// point and exponent numbers, `true` / `false` / `null`, comments, trailing commas, single quotes,
// duplicate keys, raw control characters in strings, and `\u` escapes outside the BMP. A file that
// trips any of those is a file whose author expected a different reader.
//
// **Unknown keys are refused, with a suggestion.** `"capabilties"` must not mean "no capabilities" -
// that is a plugin that starts with no rights and fails mysteriously at the first call. The reader
// measures the edit distance and says which key was probably meant.
//
// **What the file does not decide.** The capabilities in the file are a *declaration*, not a grant:
// the plan still refuses what this build cannot grant (`network`), and the handshake still refuses a
// plugin that announces more than it was granted. The descriptor only removes the guesswork about
// what the author meant.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "host.h"

namespace sculper::plugins {

/// The schema version this build reads. A file declaring another one is refused, not guessed at.
inline constexpr std::uint32_t kDescriptorSchema = 1;

/// Where a descriptor is expected: next to the plugin binary, because that is the one path a plugin
/// author does not have to configure and a host does not have to be told.
inline constexpr const char* kDescriptorFileName = "plugin.json";

/// The largest descriptor this reader accepts. Sixteen times the size of the format's own example -
/// anything larger is a file that has been generated, and a generated descriptor is a mistake here.
inline constexpr std::size_t kDescriptorMaxBytes = 64 * 1024;

struct PluginDescriptor {
  std::string id;      ///< `com.example.echo`: lowercase, digits, '.', '-', '_'
  std::string name;    ///< what a UI shows: printable, trimmed, 1 .. 64 bytes
  std::string version; ///< `1.2.3`: three groups of digits
  CapabilitySet capabilities;

  /// The wire form of the same thing. The protocol carries a number, the descriptor carries a name;
  /// the number is derived from the name so that a host can compare a plugin's announcement against
  /// its descriptor. A collision means two plugins with the same number, never the same permission.
  PluginManifest manifest() const;
};

/// FNV-1a over the id. Never 0: on the wire 0 is "no plugin", which the manifest decoder refuses.
std::uint32_t plugin_id_from_name(const std::string& id);

struct DescriptorReport {
  bool ok = false;
  /// One sentence when `ok` is false, empty when it is true. `read_descriptor` prefixes the path;
  /// `parse_descriptor` starts with `line N:` wherever the file has a line to point at.
  std::string reason;
  PluginDescriptor descriptor;
};

/// Parses a descriptor from bytes already in memory. The grammar above, nothing else.
DescriptorReport parse_descriptor(std::string_view text);

/// Reads and parses `<path>`. A file that cannot be read is a refusal with the operating system's own
/// sentence, because "could not read the descriptor" is not something an author can act on.
DescriptorReport read_descriptor(const std::string& path);

/// Suggests the key or capability name a typo probably meant, or an empty string when nothing is
/// close enough. Exposed because the typos worth testing are exactly the ones this gets right.
std::string suggest_from(const std::string& typo, const std::vector<std::string>& candidates);

}  // namespace sculper::plugins
