// SPDX-License-Identifier: GPL-3.0-only
// The stand-in back end (rt_backend_fake.h) and the contract it holds the tracer's callers to, the SHaRC cache's binds in
// particular (rt_backend.h PassBinds t30, t31, u10, u11): a pass that uses no cache binds none, a buffer read is in read use
// and a buffer written in write use, one buffer is never both in a pass, and what is not there is a fault. The shader table
// answers empty in a build that holds no tracer shaders, and shaders_load says so without a crash.
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "render/rt/rt_backend_fake.h"

#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::rt;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

// A pass binds no cache unless it names one.
bool a_pass_binds_no_cache_by_default() {
    const PassBinds binds;
    bool ok = expect(binds.sharc_hash_read == kNoBuffer && binds.sharc_data_read == kNoBuffer, "t30 and t31 start empty");
    ok &= expect(binds.sharc_hash_write == kNoBuffer && binds.sharc_data_write == kNoBuffer, "u10 and u11 start empty");
    const fake::ScopedRtOn on;
    Backend backend;
    ok &= expect(backend.start(nullptr), "the stand-in starts");
    ok &= expect(backend.dispatch(RtShader::Surface, binds, 1u, 1u), "a pass with no cache is recorded");
    ok &= expect(fake::log().sharc_reads == 0u && fake::log().sharc_writes == 0u && fake::log().faults == 0u,
                 "and counts no cache bind, no fault");
    return ok;
}

// The cache's two buffers: written by an update pass (u10, u11), put in read use, read by the lookups (t30, t31), put back
// in write use for the next update.
bool the_cache_is_written_then_read() {
    const fake::ScopedRtOn on;
    Backend backend;
    bool ok = expect(backend.start(nullptr), "the stand-in starts");
    const std::uint32_t hash = backend.make_buffer(kSharcHashBytes, "hash"), data = backend.make_buffer(kSharcDataBytes, "data");
    ok &= expect(hash != kNoBuffer && data != kNoBuffer && hash != data, "two buffers of the cache's size");
    PassBinds update;
    update.sharc_hash_write = hash;
    update.sharc_data_write = data;
    ok &= expect(backend.dispatch(RtShader::SharcUpdate, update, 16u, 16u), "the update pass is recorded");
    backend.buffer_for(hash, true);
    backend.buffer_for(data, true);
    PassBinds look;
    look.sharc_hash_read = hash;
    look.sharc_data_read = data;
    ok &= expect(backend.dispatch(RtShader::Indirect, look, 16u, 16u), "a lookup pass is recorded");
    backend.buffer_for(hash, false);
    backend.buffer_for(data, false);
    ok &= expect(backend.dispatch(RtShader::SharcResolve, update, 16u, 16u), "and the next frame's resolve");
    ok &= expect(fake::log().sharc_writes == 4u && fake::log().sharc_reads == 2u, "four writes and two reads were counted");
    ok &= expect(fake::log().faults == 0u, "a right sequence of uses is no fault");
    return ok;
}

// What the real back ends would refuse or get wrong, each a fault the stand-in counts.
bool wrong_uses_are_faults() {
    bool ok = true;
    const fake::ScopedRtOn on;
    Backend backend;
    ok &= expect(backend.start(nullptr), "the stand-in starts");
    const std::uint32_t hash = backend.make_buffer(kSharcHashBytes, "hash"), data = backend.make_buffer(kSharcDataBytes, "data");
    {
        PassBinds read_in_write_use;  // t30 on a buffer still in write use
        read_in_write_use.sharc_hash_read = hash;
        (void)backend.dispatch(RtShader::Indirect, read_in_write_use, 1u, 1u);
        ok &= expect(fake::log().faults == 1u, "a read of a buffer in write use is a fault");
    }
    backend.buffer_for(data, true);
    {
        PassBinds write_in_read_use;  // u11 on a buffer in read use
        write_in_read_use.sharc_data_write = data;
        (void)backend.dispatch(RtShader::SharcUpdate, write_in_read_use, 1u, 1u);
        ok &= expect(fake::log().faults == 2u, "a write of a buffer in read use is a fault");
    }
    backend.buffer_for(hash, true);
    {
        PassBinds both;  // one buffer as t31 and u11
        both.sharc_data_read = data;
        both.sharc_data_write = data;
        (void)backend.dispatch(RtShader::SharcResolve, both, 1u, 1u);
        ok &= expect(fake::log().faults >= 3u, "one buffer read and written in one pass is a fault");
    }
    const unsigned before = fake::log().faults;
    {
        PassBinds missing;  // a buffer that was never made
        missing.sharc_hash_read = 77u;
        (void)backend.dispatch(RtShader::Indirect, missing, 1u, 1u);
        ok &= expect(fake::log().faults == before + 1u, "a buffer that is not there is a fault");
    }
    return ok;
}

// A build with no tracer shaders (the shader lane's rule has not run): the table is empty, shaders_load refuses and logs.
bool no_shaders_no_crash() {
    bool ok = true;
    const RtShaderBytes none = rt_shader(RtShader::Probe);
    if (!rt_shaders_present()) {
        ok &= expect(none.size == 0u && none.data == nullptr, "no shaders: every entry is empty");
        for (unsigned i = 0; i < static_cast<unsigned>(RtShader::Count); ++i) {
            ok &= expect(rt_shader(static_cast<RtShader>(i)).size == 0u, "no shaders: no entry holds bytes");
        }
    }
    ok &= expect(rt_shader(RtShader::Count).size == 0u, "a number past the table is empty");
    // The SHaRC passes are in the table's numbering.
    ok &= expect(static_cast<unsigned>(RtShader::SharcClear) < static_cast<unsigned>(RtShader::Count) &&
                     static_cast<unsigned>(RtShader::SharcUpdate) < static_cast<unsigned>(RtShader::Count) &&
                     static_cast<unsigned>(RtShader::SharcResolve) < static_cast<unsigned>(RtShader::Count),
                 "the SHaRC passes are listed");
    return ok;
}

// The cache's size is the spec's: 2^20 cells, 8 MB of keys, 16 MB of data.
bool the_cache_has_the_specs_size() {
    return expect(kSharcCells == (1u << 20) && kSharcHashBytes == 8u * 1024u * 1024u && kSharcDataBytes == 16u * 1024u * 1024u,
                  "2^20 cells: 8 MB of uint2 keys, 16 MB of uint4 cells");
}

}  // namespace

// A buffer filled from the CPU (Backend::make_filled_buffer, the cooked micromaps' upload): made only while the frame's
// commands are recorded, of the bytes given, a tracer buffer in write use like make_buffer's; refused empty or outside a
// begin (a fault: a copy needs the commands); freed once, a second free a fault.
bool a_filled_buffer_holds_its_bytes() {
    const fake::ScopedRtOn on;
    Backend backend;
    bool ok = expect(backend.start(nullptr), "the stand-in starts");
    const std::vector<std::uint8_t> bytes = {1u, 2u, 3u, 250u, 7u};
    ok &= expect(backend.make_filled_buffer(bytes, "outside") == kNoBuffer && fake::log().faults == 1u,
                 "outside a begin: refused, a fault");
    backend.begin(nullptr, 0u, nullptr);
    ok &= expect(backend.make_filled_buffer({}, "empty") == kNoBuffer && fake::log().filled_buffers == 0u, "no bytes: none");
    const std::uint32_t buffer = backend.make_filled_buffer(bytes, "filled");
    backend.end();
    ok &= expect(buffer != kNoBuffer && fake::log().filled_buffers == 1u && fake::log().filled_bytes == bytes.size() &&
                     fake::log().last_filled == bytes && fake::log().buffers == 1u,
                 "inside one: a tracer buffer of those bytes");
    ok &= expect(backend.buffer_address(buffer) != 0u, "with an address like any of the tracer's");
    backend.free_buffer(buffer);
    ok &= expect(fake::log().freed_buffers == 1u && fake::log().faults == 1u, "freed once");
    backend.free_buffer(buffer);
    ok &= expect(fake::log().faults == 2u, "a second free is a fault");
    return ok;
}

int main() {
    bool ok = a_pass_binds_no_cache_by_default();
    ok &= a_filled_buffer_holds_its_bytes();
    ok &= the_cache_is_written_then_read();
    ok &= wrong_uses_are_faults();
    ok &= no_shaders_no_crash();
    ok &= the_cache_has_the_specs_size();
    if (ok) {
        std::cout << "rt backend fake tests passed\n";
    }
    return ok ? 0 : 1;
}
