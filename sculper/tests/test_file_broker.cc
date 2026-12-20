// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the file broker: the one door in a plugin's allowlist.
//
// The claims: a request that names a path is refused before anything is looked at (and the dialog is
// never called), a cancel is a refusal and not an empty path, a grant is one file with a use budget
// that a refusal does not consume, the stored path is the real one so a retargeted symlink cannot
// redirect it, the plugin never learns the path, and revoking takes the grant out of the policy.
//
// Run: make -C sculper/tests test

#include "../plugins/file_broker.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

using sculper::plugins::BrokerRefusal;
using sculper::plugins::FileAccess;
using sculper::plugins::FileAnswer;
using sculper::plugins::FileBroker;
using sculper::plugins::FileKind;
using sculper::plugins::FileRequest;
using sculper::plugins::refusal_name;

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

namespace fs = std::filesystem;

/// A scratch directory that lives exactly as long as the object. A test that leaves directories
/// behind in `/tmp` eventually makes somebody else's test fail, which is a bad way to be remembered.
struct Scratch {
  fs::path directory;

  Scratch() {
    std::error_code error;
    directory = fs::temp_directory_path(error) / ("sculper-broker-" + std::to_string(counter()));
    fs::create_directories(directory, error);
  }
  ~Scratch() {
    std::error_code error;
    fs::remove_all(directory, error);
  }

  static int counter() {
    static int value = 0;
    return ++value;
  }

  std::string file(const std::string& name, const std::string& content = "x") const {
    const fs::path path = directory / name;
    std::ofstream out(path);
    out << content;
    return path.string();
  }
};

FileRequest read_request(const std::string& purpose = "Select a texture") {
  FileRequest request;
  request.access = FileAccess::kRead;
  request.purpose = purpose;
  request.suggested_name = "image.png";
  return request;
}

// ---- the rule the file exists for ----------------------------------------------------------

void test_a_request_that_names_a_path_is_refused_unread() {
  Scratch scratch;
  const std::string existing = scratch.file("secret.txt");
  int dialog_calls = 0;
  FileBroker broker([&](const FileRequest&) {
    ++dialog_calls;
    return existing;
  });

  FileRequest request = read_request();
  request.path = existing;  // a plugin that "helpfully" fills it in
  const FileAnswer answer = broker.request(request);
  CHECK(answer.refusal == BrokerRefusal::kPathInRequest);
  CHECK(answer.handle == 0);
  CHECK(!answer.reason.empty());
  // Never shown to the user, never resolved, never stat'ed: the refusal happens before the dialog.
  CHECK(dialog_calls == 0);
  CHECK(broker.grants().empty());
  CHECK(broker.stats().refused == 1);

  // And the same for a path that does not exist - the answer must not depend on whether the file is
  // there, or the refusal would itself be an existence oracle.
  request.path = (scratch.directory / "does-not-exist").string();
  CHECK(broker.request(request).refusal == BrokerRefusal::kPathInRequest);
  CHECK(dialog_calls == 0);
}

void test_a_request_without_a_sentence_is_refused() {
  Scratch scratch;
  int dialog_calls = 0;
  FileBroker broker([&](const FileRequest&) {
    ++dialog_calls;
    return scratch.file("image.png");
  });
  const FileAnswer answer = broker.request(read_request(""));
  CHECK(answer.refusal == BrokerRefusal::kNoPurpose);
  CHECK(dialog_calls == 0);
}

// ---- granting ------------------------------------------------------------------------------

void test_a_cancel_grants_nothing_and_says_so() {
  Scratch scratch;
  FileBroker broker([](const FileRequest&) { return std::string(); });
  const FileAnswer answer = broker.request(read_request());
  CHECK(answer.refusal == BrokerRefusal::kCancelled);
  CHECK(answer.handle == 0);
  CHECK(!answer.reason.empty());
  CHECK(broker.grants().empty());
  CHECK(broker.stats().cancelled == 1);
  CHECK(broker.readable_paths().empty());
}

void test_a_broker_without_a_dialog_grants_nothing() {
  // "No UI available" must not become "grant something plausible": a file the user never chose is
  // exactly the class of bug this file is written against.
  FileBroker broker(nullptr);
  const FileAnswer answer = broker.request(read_request());
  CHECK(answer.refusal == BrokerRefusal::kCancelled);
  CHECK(broker.grants().empty());
}

void test_a_grant_names_the_real_file_and_not_the_link() {
  Scratch scratch;
  const std::string target = scratch.file("real.png", "pixels");
  const std::string link = (scratch.directory / "link.png").string();
  std::error_code error;
  fs::create_symlink(target, link, error);
  if (error) {
    std::printf("  note: symlinks are not permitted here - the retarget check is skipped\n");
    return;
  }

  FileBroker broker([&](const FileRequest&) { return link; });
  const FileAnswer answer = broker.request(read_request());
  CHECK(answer.refusal == BrokerRefusal::kNone);
  CHECK(answer.handle != 0);

  const auto* grant = broker.find(answer.handle);
  CHECK(grant != nullptr);
  if (grant != nullptr) {
    CHECK(grant->canonical_path == fs::canonical(target).string());
    CHECK(grant->canonical_path != link);
    CHECK(grant->remaining == 1);
    CHECK(grant->access == FileAccess::kRead);
    CHECK(grant->kind == FileKind::kFile);
  }

  // The plugin gets a name, not a place: no separator in what it is told.
  CHECK(!answer.display_name.empty());
  CHECK(answer.display_name.find('/') == std::string::npos);
  CHECK(answer.display_name.find('\\') == std::string::npos);

  // Retarget the link after the click. The grant still names the file the user saw - this is the
  // reason the path is resolved at grant time and not at open time.
  const std::string other = scratch.file("other.png", "different pixels");
  fs::remove(link, error);
  fs::create_symlink(other, link, error);
  if (!error) {
    const auto* after = broker.find(answer.handle);
    CHECK(after != nullptr);
    if (after != nullptr) {
      CHECK(after->canonical_path == fs::canonical(target).string());
      CHECK(after->canonical_path != fs::canonical(other).string());
    }
    const std::vector<std::string> paths = broker.readable_paths();
    CHECK(paths.size() == 1);
    if (paths.size() == 1) CHECK(paths.front() == fs::canonical(target).string());
  }
}

void test_a_path_that_does_not_resolve_is_not_a_grant() {
  Scratch scratch;
  const std::string missing = (scratch.directory / "not-there.bin").string();
  FileBroker broker([&](const FileRequest&) { return missing; });
  const FileAnswer answer = broker.request(read_request());
  CHECK(answer.refusal == BrokerRefusal::kUnusablePath);
  CHECK(answer.handle == 0);
  CHECK(broker.grants().empty());
}

void test_a_directory_grant_is_a_directory() {
  Scratch scratch;
  const std::string directory = scratch.directory.string();
  FileBroker broker([&](const FileRequest&) { return directory; });
  FileRequest request = read_request("Select a texture folder");
  request.kind = FileKind::kDirectory;
  const FileAnswer answer = broker.request(request);
  CHECK(answer.refusal == BrokerRefusal::kNone);
  const auto* grant = broker.find(answer.handle);
  CHECK(grant != nullptr);
  if (grant != nullptr) CHECK(grant->kind == FileKind::kDirectory);
  CHECK(!answer.display_name.empty());
}

// ---- the budget ----------------------------------------------------------------------------

void test_a_grant_is_spent_after_its_uses() {
  Scratch scratch;
  const std::string file = scratch.file("mesh.obj");
  FileBroker broker([&](const FileRequest&) { return file; });
  const FileAnswer answer = broker.request(read_request("Select a mesh"));
  CHECK(answer.refusal == BrokerRefusal::kNone);

  CHECK(broker.open(answer.handle, FileAccess::kRead));
  CHECK(!broker.open(answer.handle, FileAccess::kRead));
  CHECK(broker.stats().spent == 1);
  CHECK(broker.open(answer.handle, FileAccess::kRead) == false);
  // A spent grant extends no policy: the path is gone from what the host would pass on.
  CHECK(broker.readable_paths().empty());
}

void test_a_wrong_scope_does_not_consume_the_budget() {
  Scratch scratch;
  const std::string file = scratch.file("export.obj");
  FileBroker broker([&](const FileRequest&) { return file; }, 8, 3);
  FileRequest request = read_request("Select where to export");
  request.access = FileAccess::kWrite;
  const FileAnswer answer = broker.request(request);
  CHECK(answer.refusal == BrokerRefusal::kNone);

  // Read through a write grant is refused, and refused without spending anything: a plugin that
  // probes the wrong mode first must still have its uses left.
  CHECK(!broker.open(answer.handle, FileAccess::kRead));
  CHECK(broker.open(answer.handle, FileAccess::kWrite));
  CHECK(broker.open(answer.handle, FileAccess::kWrite));
  CHECK(broker.open(answer.handle, FileAccess::kWrite));
  CHECK(!broker.open(answer.handle, FileAccess::kWrite));
  CHECK(broker.stats().opens == 3);
}

void test_a_write_grant_extends_the_writable_side_only() {
  Scratch scratch;
  const std::string file = scratch.file("out.png");
  FileBroker broker([&](const FileRequest&) { return file; });
  FileRequest request = read_request("Where to save");
  request.access = FileAccess::kWrite;
  const FileAnswer answer = broker.request(request);
  CHECK(answer.refusal == BrokerRefusal::kNone);
  CHECK(broker.writable_paths().size() == 1);
  // The read list carries it too - a file you may write you may obviously read; the writable list is
  // the one the policy uses to *add* a write permission, and it must not grow for a read grant.
  FileBroker reader([&](const FileRequest&) { return file; });
  const FileAnswer read = reader.request(read_request());
  CHECK(read.refusal == BrokerRefusal::kNone);
  CHECK(reader.writable_paths().empty());
  CHECK(reader.readable_paths().size() == 1);
}

// ---- housekeeping --------------------------------------------------------------------------

void test_a_plugin_cannot_ask_for_more_files_than_it_can_show() {
  Scratch scratch;
  const std::string file = scratch.file("one.png");
  int dialog_calls = 0;
  FileBroker broker([&](const FileRequest&) {
    ++dialog_calls;
    return file;
  }, 2, 1);
  CHECK(broker.request(read_request()).refusal == BrokerRefusal::kNone);
  CHECK(broker.request(read_request()).refusal == BrokerRefusal::kNone);
  const FileAnswer third = broker.request(read_request());
  CHECK(third.refusal == BrokerRefusal::kTooManyGrants);
  // The user is not asked a third time: a dialog that opens and refuses is worse than one that does
  // not open.
  CHECK(dialog_calls == 2);

  broker.revoke(broker.grants().front().handle);
  CHECK(broker.request(read_request()).refusal == BrokerRefusal::kNone);
}

void test_a_handle_is_never_reused() {
  Scratch scratch;
  const std::string file = scratch.file("thing.png");
  FileBroker broker([&](const FileRequest&) { return file; });
  const FileAnswer first = broker.request(read_request());
  broker.revoke(first.handle);
  const FileAnswer second = broker.request(read_request());
  CHECK(second.handle != first.handle);
  // A handle that belonged to a revoked grant answers nothing - it does not land on the new grant
  // because the counter never goes back.
  CHECK(!broker.open(first.handle, FileAccess::kRead));
  CHECK(broker.find(first.handle) == nullptr);
}

void test_revoking_leaves_nothing_in_the_policy() {
  Scratch scratch;
  const std::string a = scratch.file("a.png");
  const std::string b = scratch.file("b.png");
  int call = 0;
  FileBroker broker([&](const FileRequest&) { return call++ == 0 ? a : b; });
  CHECK(broker.request(read_request()).refusal == BrokerRefusal::kNone);
  CHECK(broker.request(read_request()).refusal == BrokerRefusal::kNone);
  CHECK(broker.readable_paths().size() == 2);
  broker.revoke_all();
  CHECK(broker.grants().empty());
  CHECK(broker.readable_paths().empty());
  CHECK(broker.writable_paths().empty());
  CHECK(broker.stats().revoked == 2);

  // `revoke` on an unknown handle is a no-op and not a counter: a support log that counts phantom
  // revocations is a log that lies.
  broker.revoke(12345);
  CHECK(broker.stats().revoked == 2);
}

void test_every_refusal_names_itself() {
  const BrokerRefusal values[] = {
      BrokerRefusal::kNone,        BrokerRefusal::kPathInRequest, BrokerRefusal::kNoPurpose,
      BrokerRefusal::kCancelled,   BrokerRefusal::kUnusablePath,  BrokerRefusal::kTooManyGrants,
      BrokerRefusal::kUnknownHandle, BrokerRefusal::kSpent,      BrokerRefusal::kScopeMismatch,
  };
  std::vector<std::string> names;
  for (const BrokerRefusal value : values) {
    const std::string name = refusal_name(value);
    CHECK(!name.empty());
    names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  CHECK(std::unique(names.begin(), names.end()) == names.end());
  CHECK(names.size() == 9);
}

void test_the_same_sequence_gives_the_same_answers() {
  Scratch scratch;
  const std::string file = scratch.file("same.png");
  auto run = [&]() {
    FileBroker broker([&](const FileRequest&) { return file; });
    std::vector<std::uint64_t> handles;
    handles.push_back(broker.request(read_request()).handle);
    handles.push_back(broker.request(read_request()).handle);
    (void)broker.open(handles[0], FileAccess::kRead);
    return handles;
  };
  const std::vector<std::uint64_t> first = run();
  const std::vector<std::uint64_t> second = run();
  CHECK(first == second);
  CHECK(first.size() == 2);
  if (first.size() == 2) CHECK(first[0] != first[1]);
}


// ---- the bytes, and why the plugin does not need a path --------------------------------------

std::vector<std::uint8_t> bytes_of(const std::string& text) {
  return {text.begin(), text.end()};
}

std::string text_of(const std::vector<std::uint8_t>& bytes) {
  return {bytes.begin(), bytes.end()};
}

void test_a_read_stream_returns_the_bytes_at_the_offset() {
  Scratch scratch;
  const std::string file = scratch.file("data.bin", "0123456789");
  FileBroker broker([&](const FileRequest&) { return file; });
  const FileAnswer answer = broker.request(read_request("Select a data file"));

  BrokerRefusal refusal = BrokerRefusal::kNone;
  const std::uint64_t stream = broker.open_stream(answer.handle, FileAccess::kRead, &refusal);
  CHECK(stream != 0);
  CHECK(refusal == BrokerRefusal::kNone);

  std::vector<std::uint8_t> buffer(4);
  std::size_t read = 0;
  CHECK(broker.read_stream(stream, 0, buffer.data(), buffer.size(), &read));
  CHECK(read == 4);
  CHECK(text_of(buffer) == "0123");

  CHECK(broker.read_stream(stream, 6, buffer.data(), buffer.size(), &read));
  CHECK(read == 4);
  CHECK(text_of(buffer) == "6789");

  // Past the end is a short read, not an error and not a crash: the plugin asked "what is here" and
  // the answer is "less than you asked for".
  CHECK(broker.read_stream(stream, 8, buffer.data(), buffer.size(), &read));
  CHECK(read == 2);
  CHECK(broker.read_stream(stream, 1000, buffer.data(), buffer.size(), &read));
  CHECK(read == 0);

  CHECK(broker.close_stream(stream));
  CHECK(broker.stream_count() == 0);
  CHECK(broker.stats().bytes_read >= 10);
}

void test_a_stream_consumes_the_grant_it_was_opened_on() {
  Scratch scratch;
  const std::string file = scratch.file("once.bin", "x");
  FileBroker broker([&](const FileRequest&) { return file; }, 8, 1);
  const FileAnswer answer = broker.request(read_request("Select once"));
  CHECK(broker.open_stream(answer.handle, FileAccess::kRead) != 0);

  BrokerRefusal refusal = BrokerRefusal::kNone;
  CHECK(broker.open_stream(answer.handle, FileAccess::kRead, &refusal) == 0);
  CHECK(refusal == BrokerRefusal::kSpent);
  CHECK(broker.stream_count() == 1);
}

void test_a_stream_of_the_wrong_scope_is_refused_without_cost() {
  Scratch scratch;
  const std::string file = scratch.file("scope.bin", "x");
  FileBroker broker([&](const FileRequest&) { return file; }, 8, 1);
  const FileAnswer answer = broker.request(read_request("Select"));
  BrokerRefusal refusal = BrokerRefusal::kNone;
  CHECK(broker.open_stream(answer.handle, FileAccess::kWrite, &refusal) == 0);
  CHECK(refusal == BrokerRefusal::kScopeMismatch);
  // The budget is untouched, so the read stream still works.
  CHECK(broker.open_stream(answer.handle, FileAccess::kRead) != 0);
}

void test_a_directory_grant_has_no_stream() {
  Scratch scratch;
  const std::string directory = scratch.directory.string();
  FileBroker broker([&](const FileRequest&) { return directory; });
  FileRequest request = read_request("Select a folder");
  request.kind = FileKind::kDirectory;
  const FileAnswer answer = broker.request(request);
  BrokerRefusal refusal = BrokerRefusal::kNone;
  CHECK(broker.open_stream(answer.handle, FileAccess::kRead, &refusal) == 0);
  CHECK(refusal == BrokerRefusal::kNotAFile);
}

void test_revoking_a_grant_closes_its_streams() {
  Scratch scratch;
  const std::string file = scratch.file("live.bin", "alive");
  FileBroker broker([&](const FileRequest&) { return file; });
  const FileAnswer answer = broker.request(read_request("Select"));
  const std::uint64_t stream = broker.open_stream(answer.handle, FileAccess::kRead);
  CHECK(stream != 0);
  CHECK(broker.stream_count() == 1);

  broker.revoke(answer.handle);
  // A stream that outlived its grant would be a handle on a file the policy no longer covers.
  CHECK(broker.stream_count() == 0);
  BrokerRefusal refusal = BrokerRefusal::kNone;
  std::uint8_t byte = 0;
  CHECK(!broker.read_stream(stream, 0, &byte, 1, nullptr, &refusal));
  CHECK(refusal == BrokerRefusal::kUnknownStream);
  CHECK(broker.stats().streams_closed == 1);
}

void test_a_write_stream_writes_and_extends() {
  Scratch scratch;
  const std::string file = scratch.file("out.bin", "");
  FileBroker broker([&](const FileRequest&) { return file; });
  FileRequest request = read_request("Where to save");
  request.access = FileAccess::kWrite;
  const FileAnswer answer = broker.request(request);

  const std::uint64_t stream = broker.open_stream(answer.handle, FileAccess::kWrite);
  CHECK(stream != 0);
  const std::vector<std::uint8_t> first = bytes_of("hello");
  const std::vector<std::uint8_t> second = bytes_of(" world");
  CHECK(broker.write_stream(stream, 0, first.data(), first.size()));
  CHECK(broker.stream_size(stream) == first.size());
  CHECK(broker.write_stream(stream, first.size(), second.data(), second.size()));
  CHECK(broker.stream_size(stream) == first.size() + second.size());
  CHECK(broker.stats().bytes_written == first.size() + second.size());

  // The bytes are on disk, in the file, in order - read back through a *second* grant, because the
  // write grant has no read scope and that is the point.
  CHECK(broker.close_stream(stream));
  FileBroker reader([&](const FileRequest&) { return file; });
  const FileAnswer read = reader.request(read_request("Read it back"));
  const std::uint64_t in = reader.open_stream(read.handle, FileAccess::kRead);
  CHECK(in != 0);
  std::vector<std::uint8_t> buffer(11);
  std::size_t got = 0;
  CHECK(reader.read_stream(in, 0, buffer.data(), buffer.size(), &got));
  CHECK(got == 11);
  CHECK(text_of(buffer) == "hello world");
}

void test_a_write_stream_cannot_fill_the_disk() {
  Scratch scratch;
  const std::string file = scratch.file("capped.bin", "");
  FileBroker broker([&](const FileRequest&) { return file; }, 8, 1, 16);  // 16-byte cap
  FileRequest request = read_request("Where to save");
  request.access = FileAccess::kWrite;
  const FileAnswer answer = broker.request(request);
  const std::uint64_t stream = broker.open_stream(answer.handle, FileAccess::kWrite);
  const std::vector<std::uint8_t> block = bytes_of("0123456789");
  CHECK(broker.write_stream(stream, 0, block.data(), block.size()));
  CHECK(broker.write_stream(stream, 10, block.data(), 6));

  BrokerRefusal refusal = BrokerRefusal::kNone;
  CHECK(!broker.write_stream(stream, 0, block.data(), block.size(), &refusal));
  CHECK(refusal == BrokerRefusal::kStreamBudget);
  // The cap counts what the stream wrote, not where it wrote it: rewriting offset 0 is not free.
  CHECK(broker.stream_size(stream) <= 16);
}

void test_stream_tokens_are_never_reused() {
  Scratch scratch;
  const std::string file = scratch.file("tokens.bin", "abc");
  FileBroker broker([&](const FileRequest&) { return file; }, 8, 4);
  const FileAnswer answer = broker.request(read_request("Select"));
  const std::uint64_t first = broker.open_stream(answer.handle, FileAccess::kRead);
  CHECK(broker.close_stream(first));
  const std::uint64_t second = broker.open_stream(answer.handle, FileAccess::kRead);
  CHECK(second != 0);
  CHECK(second != first);
  std::uint8_t byte = 0;
  BrokerRefusal refusal = BrokerRefusal::kNone;
  CHECK(!broker.read_stream(first, 0, &byte, 1, nullptr, &refusal));
  CHECK(refusal == BrokerRefusal::kUnknownStream);
  CHECK(!broker.close_stream(first));
  broker.close_stream(second);
}

void test_there_is_a_limit_on_open_streams() {
  Scratch scratch;
  const std::string file = scratch.file("limit.bin", "x");
  FileBroker broker([&](const FileRequest&) { return file; }, 1, 4);  // one grant, one stream
  const FileAnswer answer = broker.request(read_request("Select"));
  CHECK(broker.open_stream(answer.handle, FileAccess::kRead) != 0);
  BrokerRefusal refusal = BrokerRefusal::kNone;
  CHECK(broker.open_stream(answer.handle, FileAccess::kRead, &refusal) == 0);
  CHECK(refusal == BrokerRefusal::kTooManyStreams);
}

void run_all() {
  test_a_request_that_names_a_path_is_refused_unread();
  test_a_request_without_a_sentence_is_refused();
  test_a_cancel_grants_nothing_and_says_so();
  test_a_broker_without_a_dialog_grants_nothing();
  test_a_grant_names_the_real_file_and_not_the_link();
  test_a_path_that_does_not_resolve_is_not_a_grant();
  test_a_directory_grant_is_a_directory();
  test_a_grant_is_spent_after_its_uses();
  test_a_wrong_scope_does_not_consume_the_budget();
  test_a_write_grant_extends_the_writable_side_only();
  test_a_plugin_cannot_ask_for_more_files_than_it_can_show();
  test_a_handle_is_never_reused();
  test_revoking_leaves_nothing_in_the_policy();
  test_every_refusal_names_itself();
  test_the_same_sequence_gives_the_same_answers();
  test_a_read_stream_returns_the_bytes_at_the_offset();
  test_a_stream_consumes_the_grant_it_was_opened_on();
  test_a_stream_of_the_wrong_scope_is_refused_without_cost();
  test_a_directory_grant_has_no_stream();
  test_revoking_a_grant_closes_its_streams();
  test_a_write_stream_writes_and_extends();
  test_a_write_stream_cannot_fill_the_disk();
  test_stream_tokens_are_never_reused();
  test_there_is_a_limit_on_open_streams();
}

}  // namespace

int main() {
  std::printf("file broker\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
