// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One read's compressed bytes through zlib's inflate, every buffer of output handed on (vendor_download.cpp's ZIP
// entries). A user that wants zlib's names prefixed (Z_PREFIX) defines it before it includes this.
#pragma once

#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace galaxy {

// Inflates `in` (all of it) into `out` again and again, handing each buffer's bytes to `sink(data, size)`, and adds
// them to `produced`. True with `status` Z_OK (more input to come) or Z_STREAM_END. False on a zlib error (`status`
// says which) or past `limit` bytes in all. A call that finds nothing to do once the last one filled `out` exactly
// and took the last input gives Z_BUF_ERROR: no error, the end of this read (P-287).
template <typename Sink>
bool inflate_chunk(z_stream& stream, unsigned char* in, std::size_t size, std::span<unsigned char> out, std::uint64_t limit,
                   std::uint64_t& produced, int& status, Sink&& sink) {
    stream.next_in = in;
    stream.avail_in = static_cast<uInt>(size);
    do {
        stream.next_out = out.data();
        stream.avail_out = static_cast<uInt>(out.size());
        const int result = inflate(&stream, Z_NO_FLUSH);
        if (result == Z_BUF_ERROR && stream.avail_in == 0u && stream.avail_out == out.size()) {
            return true;
        }
        status = result;
        if (result != Z_OK && result != Z_STREAM_END) {
            return false;
        }
        const std::size_t made = out.size() - stream.avail_out;
        produced += made;
        if (produced > limit) {
            return false;
        }
        if (made != 0u) {
            sink(out.data(), made);
        }
    } while (stream.avail_out == 0u);
    return true;
}

}  // namespace galaxy
