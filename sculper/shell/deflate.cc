// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The two calls miniz is vendored for, and the translation of its C-level answers into sentences.

#include "deflate.h"

#include <cstddef>

// The vendored headers come in as system headers (`-isystem`): they are somebody else's code and
// their warnings are not ours to fix, exactly as a system <stdio.h> would be.
#include <miniz.h>

namespace sculper::shell {
namespace {

std::string sentence(const char* what) { return std::string(what); }

}  // namespace

bool zlib_compress(std::string_view bytes, std::string* out, std::string* error) {
  if (out == nullptr) {
    if (error != nullptr) *error = sentence("there is nowhere to put the stream");
    return false;
  }
  out->clear();
  if (bytes.empty()) {
    if (error != nullptr) *error = sentence("there are no bytes to compress");
    return false;
  }
  // Level, a 32 KiB window and default strategy: the same three numbers zlib's `deflateInit` takes,
  // and the reason two runs produce the same bytes. The helper answers with an `mz_uint` and the
  // compressor wants an `int`; the three numbers above are small, so the cast cannot lose a bit -
  // clang's `-Wsign-conversion` is right to ask, and this is the answer.
  const int flags =
      static_cast<int>(tdefl_create_comp_flags_from_zip_params(kDeflateLevel, 15, 0));
  std::size_t compressed_size = 0;
  void* heap = tdefl_compress_mem_to_heap(bytes.data(), bytes.size(), &compressed_size, flags);
  if (heap == nullptr) {
    if (error != nullptr) *error = sentence("the compressor ran out of memory");
    return false;
  }
  out->assign(static_cast<const char*>(heap), compressed_size);
  mz_free(heap);
  return true;
}

bool zlib_decompress(std::string_view stream, std::string* out, std::string* error) {
  if (out == nullptr) {
    if (error != nullptr) *error = sentence("there is nowhere to put the bytes");
    return false;
  }
  out->clear();
  if (stream.size() < 2) {
    if (error != nullptr) *error = sentence("the stream is too short to be a zlib stream");
    return false;
  }
  std::size_t inflated_size = 0;
  void* heap = tinfl_decompress_mem_to_heap(stream.data(), stream.size(), &inflated_size,
                                            TINFL_FLAG_PARSE_ZLIB_HEADER);
  if (heap == nullptr) {
    if (error != nullptr) {
      *error = sentence("the stream is not a complete zlib stream");
    }
    return false;
  }
  out->assign(static_cast<const char*>(heap), inflated_size);
  mz_free(heap);
  return true;
}

}  // namespace sculper::shell
