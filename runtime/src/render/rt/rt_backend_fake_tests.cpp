// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The stand-in back end (rt_backend_fake.h) and the contract it holds the tracer's callers to, the SHaRC cache's binds in
// particular (rt_backend.h PassBinds t30, t31, u10, u11): a pass that uses no cache binds none, a buffer read is in read use
// and a buffer written in write use, one buffer is never both in a pass, and what is not there is a fault; the async queue's commands signal what the
// graphics queue waits for. The shader table
// answers empty in a build that holds no tracer shaders, and shaders_load says so without a crash.
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "render/rt/rt_backend_fake.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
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

// The cache's size: 2^19 cells, 4 MB of keys, 16 MB of data (each cell's light and, beside it, its direct light).
bool the_cache_has_the_specs_size() {
    return expect(kSharcCells == (1u << 19) && kSharcHashBytes == 4u * 1024u * 1024u && kSharcDataBytes == 16u * 1024u * 1024u,
                  "2^19 cells: 4 MB of uint2 keys, 16 MB of uint4 cells, two a slot");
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

// Programs of their own layout: the layout and image checks every back end makes before asking its API (each planted
// fault refused), and a dispatch's references checked against its layout (rt_program.cpp program_check).
bool program_layouts_and_images_are_checked() {
    using B = ProgramBinding;
    const B good[] = {
        {ProgramBind::Constants, 0u, 0u, 1u},
        {ProgramBind::Texture, 0u, 0u, 1u, ProgramDim::Tex2DArray},
        {ProgramBind::Buffer, 1u, 0u, 1u, ProgramDim::None, ProgramSampler::None, 32u},
        {ProgramBind::Buffer, 0u, 1u, 1u, ProgramDim::None, ProgramSampler::None, 16u},  // t0 again, in space 1
        {ProgramBind::RwTexture, 0u, 0u, 8u, ProgramDim::Tex2DArray},
        {ProgramBind::RwBuffer, 19u, 0u, 1u},
        {ProgramBind::Sampler, 0u, 0u, 1u, ProgramDim::None, ProgramSampler::Wrap},
    };
    bool ok = expect(program_layout_fault(good).empty(), "a sound layout is taken");
    const auto refused = [&](std::size_t at, B bad, const char* what) {
        B layout[std::size(good)];
        std::copy(std::begin(good), std::end(good), layout);
        layout[at] = bad;
        return expect(!program_layout_fault(layout).empty(), what);
    };
    ok &= refused(3, {ProgramBind::Buffer, 1u, 0u, 1u, ProgramDim::None, ProgramSampler::None, 16u}, "planted: a register taken twice is refused");
    ok &= refused(4, {ProgramBind::RwTexture, 0u, 0u, 8u, ProgramDim::None}, "planted: a texture without its dimension is refused");
    ok &= refused(2, {ProgramBind::Buffer, 1u, 0u, 2u, ProgramDim::None, ProgramSampler::None, 32u}, "planted: an array of buffers is refused");
    ok &= refused(6, {ProgramBind::Sampler, 0u, 0u, 1u}, "planted: a sampler without its filter is refused");
    ok &= refused(3, {ProgramBind::Buffer, 0u, 2u, 1u}, "planted: a space past the programs' is refused");
    ok &= refused(2, {ProgramBind::Buffer, 1u, 0u, 1u, ProgramDim::None, ProgramSampler::None, 6u}, "planted: an element of part words is refused");
    ok &= refused(4, {ProgramBind::RwTexture, 0u, 0u, 1u, ProgramDim::Cube}, "planted: a cube written is refused");
    {
        B layout[std::size(good)];
        std::copy(std::begin(good), std::end(good), layout);
        layout[5] = {ProgramBind::RwBuffer, 99u, 0u, 1u};
        ok &= expect(program_layout_fault(layout).empty(), "a register of 99 is taken");
    }
    ok &= refused(5, {ProgramBind::RwBuffer, 100u, 0u, 1u}, "planted: a register past 99 (the next class's Vulkan shift) is refused");

    ok &= expect(program_image_fault({ImageFormat::Rgba16f, ProgramDim::Tex2DArray, 256u, 256u, 3u, 1u, 9u}).empty(),
                 "an array of 3 with its 9 mips is taken");
    ok &= expect(!program_image_fault({ImageFormat::Rgba16f, ProgramDim::Tex2DArray, 256u, 256u, 3u, 1u, 10u}).empty(),
                 "planted: a mip past the size's chain is refused");
    ok &= expect(!program_image_fault({ImageFormat::Rgba16f, ProgramDim::Cube, 64u, 32u, 6u, 1u, 1u}).empty(),
                 "planted: a cube of layers that are not square is refused");
    ok &= expect(!program_image_fault({ImageFormat::Rgba16f, ProgramDim::Tex2D, 64u, 64u, 2u, 1u, 1u}).empty(),
                 "planted: a 2D image with layers is refused");
    ok &= expect(!program_image_fault({ImageFormat::Rgba16f, ProgramDim::Tex3D, 64u, 64u, 1u, 0u, 1u}).empty(),
                 "planted: a volume without slices is refused");
    ok &= expect(program_image_bytes({ImageFormat::R16ui, ProgramDim::Tex2DArray, 4u, 2u, 3u, 1u, 1u}) == 4u * 2u * 2u * 3u &&
                     program_image_bytes({ImageFormat::Rg32f, ProgramDim::Tex3D, 4u, 2u, 1u, 5u, 1u}) == 4u * 2u * 8u * 5u,
                 "an image's filled bytes count every layer (slice) of mip 0");

    // The dispatch check over images and buffers a test names.
    struct World {
        std::vector<ProgramImageDesc> images;
        std::uint32_t buffers = 0u;
    } world;
    world.images.push_back({ImageFormat::Rgba16f, ProgramDim::Tex2DArray, 256u, 256u, 3u, 1u, 9u});  // 0: a cascade chain
    world.images.push_back({ImageFormat::Rgba16f, ProgramDim::Tex2D, 64u, 64u, 1u, 1u, 1u});         // 1: a plain 2D
    world.buffers = 2u;
    const ProgramImageOf image_of = [](const void* c, std::uint32_t h) -> const ProgramImageDesc* {
        const World& w = *static_cast<const World*>(c);
        return h < w.images.size() ? &w.images[h] : nullptr;
    };
    const ProgramBufferIs buffer_is = [](const void* c, std::uint32_t h) { return h < static_cast<const World*>(c)->buffers; };
    ProgramBinds mips;
    mips.refs[1] = {ProgramRef::Kind::Image, 0u, 0u};  // read mip 0
    mips.refs[4] = {ProgramRef::Kind::Image, 0u, 1u};  // write mips 1-8
    mips.refs[5] = {ProgramRef::Kind::Buffer, 1u};
    const ProgramCheck c = program_check(good, mips, &world, image_of, buffer_is);
    ok &= expect(c.ok && c.written[4] == 0x1FEu && c.read_end[1] == 1u, "the mip chain: mip 0 read alone, mips 1-8 written");
    const auto refuses = [&](ProgramBinds binds, const char* what) {
        return expect(!program_check(good, binds, &world, image_of, buffer_is).ok, what);
    };
    ProgramBinds b = mips;
    b.refs[4].mip = 0u;
    ok &= refuses(b, "planted: a mip both read and written is refused");
    b = mips;
    b.refs[1].handle = 1u;
    ok &= refuses(b, "planted: an image of another dimension than its binding's is refused");
    b = mips;
    b.refs[5] = {ProgramRef::Kind::Image, 0u};
    ok &= refuses(b, "planted: an image where the binding takes a buffer is refused");
    b = mips;
    b.refs[5].handle = 7u;
    ok &= refuses(b, "planted: a buffer that is not there is refused");
    b = mips;
    b.refs[0] = {ProgramRef::Kind::Buffer, 0u};
    ok &= refuses(b, "planted: a reference on the constants' binding is refused (they come in binds.constants)");
    b = mips;
    b.refs[1].layer = 1u;
    ok &= refuses(b, "planted: a layer named on a read binding is refused");
    b = mips;
    b.refs[1].mip = 9u;
    ok &= refuses(b, "planted: a mip past the image's is refused");
    {
        // A read-write binding given a view of the renderer's (its target): whole, mip 0, a binding of one.
        const B screen[] = {{ProgramBind::RwTexture, 0u, 0u, 1u, ProgramDim::Tex2D}};
        int target = 0;
        ProgramBinds v;
        v.refs[0].kind = ProgramRef::Kind::View;
        v.refs[0].view.texture = &target;
        const ProgramCheck vc = program_check(screen, v, &world, image_of, buffer_is);
        ok &= expect(vc.ok && vc.written[0] == 0u, "a renderer's view written whole is taken, no mip of the back end's tracked");
        ProgramBinds bad = v;
        bad.refs[0].mip = 1u;
        ok &= expect(!program_check(screen, bad, &world, image_of, buffer_is).ok, "planted: a mip of a renderer's written view is refused");
        bad = v;
        bad.refs[0].view.texture = nullptr;
        const ProgramCheck empty = program_check(screen, bad, &world, image_of, buffer_is);
        ok &= expect(!empty.ok && empty.why != nullptr && empty.binding == 0u, "planted: an empty written view is refused, and says why and where");
    }
    return ok;
}

// The async compute queue: none on a device without one; with one, its commands signal a value the graphics queue waits
// for, and a wait for a value never submitted is a fault.
bool the_async_queue_waits_for_its_value() {
    const fake::ScopedRtOn on;
    Backend backend;
    bool ok = expect(backend.start(nullptr), "the stand-in starts");
    ok &= expect(!backend.async_compute() && backend.begin_async(0u) == nullptr, "no async queue: no async commands");
    fake::log().async_queue = true;
    ok &= expect(backend.async_compute() && backend.begin_async(0u) != nullptr, "an async queue: its commands");
    const std::uint64_t value = backend.end_async();
    ok &= expect(value == 1u && fake::log().async_submits == 1u, "submitted, it signals value 1");
    backend.wait_async(nullptr, value);
    ok &= expect(fake::log().async_wait == 1u && fake::log().faults == 0u, "the graphics queue waits for it");
    backend.wait_async(nullptr, value + 1u);
    ok &= expect(fake::log().faults == 1u, "a wait for a value not submitted is a fault");
    return ok;
}

// The walk's own passes on that queue (kAsyncWalk): what one queue writes is not the other's before the commands are sent and waited for, and
// their images come to them in no use of the raster's (change). Each planted fault is counted.
bool the_queues_never_race() {
    const fake::ScopedRtOn on;
    bool ok = true;
    enum class Plant { None, NotSent, NotWaited, WritesARead, RasterUse };
    static int first = 0, second = 0, third = 0, descriptors = 0;
    for (const Plant plant : {Plant::None, Plant::NotSent, Plant::NotWaited, Plant::WritesARead, Plant::RasterUse}) {
        Backend backend;
        ok &= expect(backend.start(nullptr), "the stand-in starts");
        fake::log().async_queue = true;
        const std::uint32_t read = backend.make_image(ImageFormat::Rgba16f, 8u, 8u, "read"), made = backend.make_image(ImageFormat::Rgba16f, 8u, 8u, "made");
        const auto pass = [&](std::uint32_t in, std::uint32_t out) {
            PassBinds binds;
            binds.reads[0] = in;
            binds.writes[0] = out;
            ok &= expect(backend.dispatch(RtShader::Scatter, binds, 1u, 1u), "a pass is recorded");
        };
        backend.frame(0u);
        backend.begin(&first, 0u, &descriptors);
        pass(kNoImage, read);
        (void)backend.image_to_read(read);  // the raster's
        if (plant != Plant::RasterUse) {
            const ImageUse uses[] = {{read, false}, {made, true}};
            backend.change(uses);
        }
        backend.end();
        if (plant != Plant::NotSent) {
            backend.begin(&second, 0u, &descriptors);  // the renderer's next commands: those before were sent
            backend.end();
        }
        void* const async = backend.begin_async(0u, kAsyncWalk);
        backend.begin(async, 0u, &descriptors);
        backend.async_follows(nullptr);
        pass(read, made);
        backend.end();
        const std::uint64_t value = backend.end_async();
        backend.begin(&third, 0u, &descriptors);
        pass(read, plant == Plant::WritesARead ? read : kNoImage);  // both may read it
        if (plant != Plant::NotWaited) {
            backend.wait_async(nullptr, value);
        }
        pass(made, read);
        backend.end();
        const std::uint32_t found = fake::log().async_races + fake::log().async_raster_uses;
        ok &= expect(fake::log().async_walks == 1u && fake::log().async_passes == 1u, "one submission of the walk's, one pass in it");
        ok &= expect((found == 0u) == (plant == Plant::None) && fake::log().faults == found,
                     plant == Plant::None ? "sent, waited for and handed over: no race" : "planted: a race between the queues, or a use the other cannot name, is a fault");
    }
    return ok;
}

int main() {
    bool ok = a_pass_binds_no_cache_by_default();
    ok &= a_filled_buffer_holds_its_bytes();
    ok &= the_cache_is_written_then_read();
    ok &= wrong_uses_are_faults();
    ok &= no_shaders_no_crash();
    ok &= the_cache_has_the_specs_size();
    ok &= program_layouts_and_images_are_checked();
    ok &= the_async_queue_waits_for_its_value();
    ok &= the_queues_never_race();
    if (ok) {
        std::cout << "rt backend fake tests passed\n";
    }
    return ok ? 0 : 1;
}
