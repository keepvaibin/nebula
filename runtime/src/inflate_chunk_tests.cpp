// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// galaxy/inflate_chunk.h (P-287): a read whose bytes fill the output buffer exactly, with the stream not yet at its
// end, goes on to the next read; the whole entry comes out once, in order. A loop that takes zlib's "nothing to do"
// after an exact fill as a failure refuses the entry here. Raw deflate stored blocks: no compressor needed.
#define Z_PREFIX
#include "galaxy/inflate_chunk.h"

#include <cstdio>
#include <vector>

namespace {

int sFailures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++sFailures;
    }
}

// A stored block: its header bits (final or not, type 0) in a byte of their own, the length, its complement, the bytes.
void stored(std::vector<unsigned char>& out, bool final, const std::vector<unsigned char>& bytes) {
    const auto length = static_cast<unsigned>(bytes.size());
    out.push_back(final ? 0x01u : 0x00u);
    out.push_back(static_cast<unsigned char>(length));
    out.push_back(static_cast<unsigned char>(length >> 8));
    out.push_back(static_cast<unsigned char>(~length));
    out.push_back(static_cast<unsigned char>(~length >> 8));
    out.insert(out.end(), bytes.begin(), bytes.end());
}

}  // namespace

int main() {
    constexpr std::size_t kOut = 16u;
    std::vector<unsigned char> first_bytes(kOut);
    for (std::size_t i = 0; i < kOut; ++i) first_bytes[i] = static_cast<unsigned char>(i + 1u);
    const std::vector<unsigned char> last_bytes{0xA0u, 0xA1u, 0xA2u, 0xA3u};
    std::vector<unsigned char> first;
    std::vector<unsigned char> last;
    stored(first, false, first_bytes);  // exactly one output buffer, the stream not at its end
    stored(last, true, last_bytes);

    z_stream stream{};
    check(inflateInit2(&stream, -15) == Z_OK, "inflate starts");
    std::vector<unsigned char> out(kOut);
    std::vector<unsigned char> whole;
    const auto sink = [&whole](const unsigned char* data, std::size_t size) { whole.insert(whole.end(), data, data + size); };
    std::uint64_t produced = 0u;
    int status = Z_OK;
    check(galaxy::inflate_chunk(stream, first.data(), first.size(), out, 1024u, produced, status, sink) && status == Z_OK,
          "a read that fills the buffer exactly goes on");
    check(galaxy::inflate_chunk(stream, last.data(), last.size(), out, 1024u, produced, status, sink) && status == Z_STREAM_END,
          "the next read ends the entry");
    std::vector<unsigned char> expected = first_bytes;
    expected.insert(expected.end(), last_bytes.begin(), last_bytes.end());
    check(whole == expected && produced == expected.size(), "the entry comes out whole, once, in order");
    inflateEnd(&stream);

    // The limit still holds, and a damaged stream is still refused.
    z_stream limited{};
    inflateInit2(&limited, -15);
    produced = 0u;
    whole.clear();
    check(!galaxy::inflate_chunk(limited, first.data(), first.size(), out, kOut - 1u, produced, status, sink),
          "an entry past its limit is refused");
    inflateEnd(&limited);
    z_stream damaged{};
    inflateInit2(&damaged, -15);
    std::vector<unsigned char> bad = first;
    bad[3] = 0x00u;  // the length's complement wrong
    produced = 0u;
    check(!galaxy::inflate_chunk(damaged, bad.data(), bad.size(), out, 1024u, produced, status, sink) && status == Z_DATA_ERROR,
          "a damaged stream is refused");
    inflateEnd(&damaged);

    if (sFailures != 0) return 1;
    std::printf("inflate chunk: all passed\n");
    return 0;
}
