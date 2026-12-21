// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer on a real Metal device (rt_mtl_backend.mm), as rt_vk_context_tests.cpp is on Vulkan: the device's record as
// the Metal renderer makes it (renderer_mtl_rt.mm rt_record_caps); start() makes nothing while the setting is off; with it
// on, the build holds every shader of the table as MSL and the device makes every pass and every water program, none
// refused (a refusal, or a build without the tracer's MSL, fails the test on a device that can trace); a water program
// dispatched on the GPU does its work (fft_rows over a still sea writes zeros where ones were); the GPU's clock is sampled around
// it (time_mark), so the stretch has a time and the queues' spans a graphics side. A machine without a Metal device that
// can trace prints SKIPPED and exits 77, which ctest counts as skipped.
#import <Metal/Metal.h>

#include "galaxy/render/mtl/mtl_context.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/rt/rt_water_device.h"
#include "galaxy/render/water/water_compute.h"
#include "galaxy/render/water/water_gpu_pass.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

namespace {

namespace rt = galaxy::render::rt;
namespace mtl = galaxy::render::mtl;
namespace water = galaxy::render::water;
using galaxy::render::RtCaps;
using galaxy::render::RtShader;

int failures = 0;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAILED: %s\n", message);
        ++failures;
    }
    return condition;
}

// The record the Metal renderer stores (renderer_mtl_rt.mm rt_record_caps, as patches/w4b-metal-rt-texture-table.patch
// makes it: the texture array is the tracer's wherever the GPU has argument buffers of tier 2, whatever the draws bind),
// from the same device.
RtCaps record_of(id<MTLDevice> device) {
    RtCaps caps{};
    bool traces = false;
    if (@available(macOS 14.0, iOS 17.0, *)) {
        traces = device != nil && device.supportsRaytracing;
    }
    caps.ray_queries = traces;
    caps.acceleration_structures = traces;
    caps.bindless = mtl::Context::get().caps().texture_arrays || (device != nil && device.argumentBuffersSupport == MTLArgumentBuffersTier2);
    caps.shaders = galaxy::render::rt_shaders_present();
    caps.unified_memory = device != nil && device.hasUnifiedMemory;
    caps.enabled = true;
    return caps;
}

std::uint32_t table_shaders_held() {
    std::uint32_t held = 0u;
    for (unsigned index = 0; index < static_cast<unsigned>(RtShader::Count); ++index) {
        held += galaxy::render::rt_shader(static_cast<RtShader>(index)).size != 0u ? 1u : 0u;
    }
    return held;
}

void start_makes_nothing_while_the_setting_is_off() {
    rt::set_rt_wanted(false);
    rt::Backend backend;
    expect(!backend.start(nullptr, nullptr), "start refuses with the setting off");
    expect(!backend.started() && !rt::rt_active(), "and nothing runs");
    expect(backend.make_every_pass() == static_cast<std::uint32_t>(RtShader::Count) - 2u, "a tracer not started has no pass");
}

// Upload memory for a frame's constants, as the renderer's ring gives it: one shared buffer, carved front to back.
struct Uploads {
    std::shared_ptr<mtl::Buffer> buffer;
    std::uint64_t used = 0u;
    rt::RtWaterUpload take(std::size_t bytes, std::size_t alignment) {
        const std::uint64_t at = (used + alignment - 1u) / alignment * alignment;
        if (buffer == nullptr || at + bytes > buffer->size) {
            return {};
        }
        used = at + bytes;
        return {buffer->mapped + at, buffer->address + at};
    }
};

// A buffer of the tracer's has an address in the context's space that resolves to it (the instances pass writes the scene's
// instances there and build_scene builds from it), given back when the buffer goes; the instances are Metal's indirect
// descriptors, 72 bytes each.
void a_tracer_buffer_has_an_address_the_builds_resolve(rt::Backend& backend) {
    expect(backend.instance_form() == rt::InstanceForm::MetalIndirect && rt::instance_bytes(backend.instance_form()) == 72u,
           "the instances are Metal's indirect descriptors, 72 bytes each");
    const std::uint32_t buffer = backend.make_buffer(4096u, "Nebula RT test instances");
    expect(buffer != rt::kNoBuffer, "a buffer of the tracer's for the test");
    if (buffer == rt::kNoBuffer) {
        return;
    }
    const std::uint64_t address = backend.buffer_address(buffer);
    const mtl::Context::BufferOffset place = mtl::Context::get().resolve(address + 72u);
    expect(address != 0u && place.buffer != nullptr && place.offset == 72u, "its address resolves to it, byte for byte");
    backend.free_buffer(buffer);
    expect(mtl::Context::get().resolve(address).buffer == nullptr, "and resolves to nothing once it is let go");
}

// The instances pass (rt_instances.hlsl) run on the GPU in the back end's form: what it writes, read through Apple's
// MTLIndirectAccelerationStructureInstanceDescriptor, is each instance's matrix by columns, its options from the flags and
// the turn its matrix gives its faces, its mask (0 for the game's mirror copy and for a matrix that is not finite, which
// keeps the identity), no intersection function, its item as userID and its structure's resource id.
void the_instances_pass_writes_metal_descriptors(rt::Backend& backend, id<MTLDevice> device) {
    if (@available(macOS 14.0, iOS 17.0, *)) {
        using Metal = MTLIndirectAccelerationStructureInstanceDescriptor;
        id<MTLCommandQueue> queue = [device newCommandQueue];
        Uploads uploads;
        uploads.buffer = mtl::Context::get().create_buffer(1u << 16, mtl::Storage::Shared, "rt test instance rows");
        constexpr std::uint32_t kCount = 4u;
        const std::uint32_t out = backend.make_buffer(kCount * sizeof(Metal), "rt test instances");
        id<MTLBuffer> back = [device newBufferWithLength:kCount * sizeof(Metal) options:MTLResourceStorageModeShared];
        expect(queue != nil && uploads.buffer != nullptr && out != rt::kNoBuffer && back != nil, "a queue, upload memory and a tracer buffer for the test");
        if (queue == nil || uploads.buffer == nullptr || out == rt::kNoBuffer || back == nil) {
            backend.free_buffer(out);
            return;
        }
        constexpr std::uint32_t kNoCull = 1u, kFlip = 2u, kNotOpaque = 8u;  // rt_scene.h's instance flags
        constexpr std::uint32_t kMirrorView = 1u;                           // rt_scene.h kPlacedMirrorView
        const float nan = std::numeric_limits<float>::quiet_NaN();
        // Rows of three float4s an instance: a scale with a translation (it keeps its triangles' turn), a mirror, (the
        // view's, unused), a matrix with a NaN.
        const float rows[kCount][3][4] = {
            {{2.0f, 0.0f, 0.0f, 10.0f}, {0.0f, 3.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 4.0f, 30.0f}},
            {{-1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 2.0f}, {0.0f, 0.0f, 1.0f, 3.0f}},
            {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
            {{nan, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}},
        };
        const float view[3][4] = {{0.0f, 1.0f, 0.0f, 5.0f}, {-1.0f, 0.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 1.0f, 7.0f}};
        // rt_scene.h PlacedInstance: rows' byte, id and mask, flags (high byte), faces (0 both, 1 front, 2 back);
        // structure (two words), from (0 the rows, 1 the view), marks.
        const std::uint32_t placed[kCount][8] = {
            {0u, 0x5A123456u, (kNoCull | kNotOpaque) << 24u, 0u, 0x11111111u, 0x01020304u, 0u, 0u},
            {48u, 0x01000007u, kNoCull << 24u, 1u, 0x22222222u, 0x05060708u, 0u, 0u},
            {96u, 0xFF0000ABu, kNotOpaque << 24u, 2u, 0x33333333u, 0x090A0B0Cu, 1u, kMirrorView},
            {144u, 0x80000042u, 0u, 0u, 0x44444444u, 0x0D0E0F10u, 0u, 0u},
        };
        const rt::RtWaterUpload row_memory = uploads.take(sizeof(rows), 256u);
        const rt::RtWaterUpload placed_memory = uploads.take(sizeof(placed), 256u);
        const rt::RtWaterUpload constant_memory = uploads.take(256u, 256u);
        std::memcpy(row_memory.cpu, rows, sizeof(rows));
        std::memcpy(placed_memory.cpu, placed, sizeof(placed));
        rt::PassBinds binds;
        std::uint32_t placed_at = 0u, rows_at = 0u;
        binds.buffers[0] = backend.view_of(placed_memory.gpu, sizeof(placed), placed_at);
        binds.mesh[rt::kPassMeshArenas] = backend.view_of(row_memory.gpu, sizeof(rows), rows_at);
        binds.write_buffer = out;
        // rt_walk.cpp InstanceConstants.
        struct {
            std::uint32_t count[4];
            float view[3][4];
            std::uint32_t form[4];
        } constants{};
        constants.count[0] = kCount;
        constants.count[1] = placed_at;
        constants.count[2] = rows_at;
        std::memcpy(constants.view, view, sizeof(view));
        constants.form[0] = static_cast<std::uint32_t>(backend.instance_form());
        std::memcpy(constant_memory.cpu, &constants, sizeof(constants));
        binds.constants = {constant_memory.gpu, 256u};

        id<MTLCommandBuffer> commands = [queue commandBuffer];
        backend.frame(0u);
        backend.begin((__bridge void*)commands, 0u, nullptr);
        backend.buffer_for(out, false);
        const bool ran = backend.dispatch(RtShader::Instances, binds, 1u, 1u);
        backend.buffer_for(out, true);
        backend.end();
        expect(ran, "the instances pass is recorded");
        const mtl::Context::BufferOffset written = mtl::Context::get().resolve(backend.buffer_address(out));
        if (written.buffer != nullptr) {
            id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
            [blit copyFromBuffer:(__bridge id<MTLBuffer>)written.buffer sourceOffset:written.offset toBuffer:back destinationOffset:0
                            size:back.length];
            [blit endEncoding];
        }
        [commands commit];
        [commands waitUntilCompleted];
        expect(written.buffer != nullptr && commands.status == MTLCommandBufferStatusCompleted && commands.error == nil,
               "the GPU ran the pass without an error");

        // What each should be: the matrix (the view's for the third, the identity for the fourth), and the options from
        // the flags with the turn rt_instances.hlsl gives: kFlip where the matrix's turn and the faces' (front unless
        // the draw shows its back) agree, kNoCull kept only for a draw of both faces; a matrix that is not finite takes
        // no turn.
        const float identity[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
        const float (*matrix[kCount])[4] = {rows[0], rows[1], view, identity};
        const std::uint32_t options[kCount] = {
            MTLAccelerationStructureInstanceOptionDisableTriangleCulling | MTLAccelerationStructureInstanceOptionTriangleFrontFacingWindingCounterClockwise |
                MTLAccelerationStructureInstanceOptionNonOpaque,
            MTLAccelerationStructureInstanceOptionNone,
            MTLAccelerationStructureInstanceOptionNonOpaque,
            MTLAccelerationStructureInstanceOptionNone,  // not finite: the identity, no turn taken
        };
        const std::uint32_t masks[kCount] = {0x5Au, 0x01u, 0u, 0u};
        const auto* got = static_cast<const Metal*>(back.contents);
        unsigned right = 0u;
        for (std::uint32_t i = 0; i < kCount; ++i) {
            bool same = true;
            for (unsigned column = 0; column < 4u; ++column) {
                for (unsigned row = 0; row < 3u; ++row) {
                    same = same && got[i].transformationMatrix.columns[column].elements[row] == matrix[i][row][column];
                }
            }
            std::uint64_t structure = 0u;
            static_assert(sizeof(got[i].accelerationStructureID) == sizeof(structure));
            std::memcpy(&structure, &got[i].accelerationStructureID, sizeof(structure));
            same = same && got[i].options == options[i] && got[i].mask == masks[i] && got[i].intersectionFunctionTableOffset == 0u &&
                   got[i].userID == (placed[i][1] & 0xFFFFFFu) && structure == (std::uint64_t{placed[i][5]} << 32u | placed[i][4]);
            if (!same) {
                std::printf("instance %u: options %u (want %u), mask %u (want %u), userID 0x%x, structure 0x%llx, column 3 %g %g %g\n", i,
                            static_cast<unsigned>(got[i].options), options[i], got[i].mask, masks[i], got[i].userID,
                            static_cast<unsigned long long>(structure), got[i].transformationMatrix.columns[3].elements[0],
                            got[i].transformationMatrix.columns[3].elements[1], got[i].transformationMatrix.columns[3].elements[2]);
            }
            right += same ? 1u : 0u;
        }
        std::printf("instances pass: %u of %u Metal descriptors as written\n", right, kCount);
        expect(right == kCount, "every instance the pass writes is Metal's descriptor of it, field by field");
        backend.free_buffer(out);
    }
}

// A structure is made in a range of the core's wherever that range lies: its offset is any multiple of kRangeAlign and its
// size what the back end reported (scene_sizes, placed()), whatever alignment the device's heap asks (1024 bytes on
// Apple's GPUs from the M3 on, coarser than kRangeAlign).
void a_structure_is_placed_in_any_range_of_the_core(rt::Backend& backend, id<MTLDevice> device) {
    const std::uint64_t bytes = backend.scene_sizes(4u).structure;
    expect(bytes != 0u, "a scene of four instances has a size in a placement heap");
    std::uint64_t align = 0u;
    if (@available(macOS 14.0, iOS 17.0, *)) {
        align = [device heapAccelerationStructureSizeAndAlignWithSize:bytes].align;
    }
    std::printf("structures: a scene of four instances takes %llu bytes of a range; the heap aligns them to %llu\n",
                static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(align));
    const std::uint64_t page_bytes = 16u * (bytes + 4096u);
    const std::uint32_t page = backend.make_page(page_bytes, false);
    expect(page != ~0u, "a structure page for the test");
    if (page == ~0u) {
        return;
    }
    unsigned made = 0u;
    for (std::uint64_t k = 1u; k <= 8u; ++k) {
        rt::Structure s = backend.make_structure(rt::Range{page, k * rt::kRangeAlign + (k - 1u) * (bytes + rt::kRangeAlign) / rt::kRangeAlign * rt::kRangeAlign, bytes}, true);
        made += s ? 1u : 0u;
        backend.free_structure(s);
    }
    expect(made == 8u, "a scene's structure is made in a range at every multiple of kRangeAlign, 256 to 2048 bytes in");
    backend.free_page(page);
}

// A water program run on the GPU through the device the walk uses (rt_water_device.h), between two time marks: the
// waves' row transform of a sea with no waves writes zeros over two slices that were filled with ones.
void a_water_program_runs_and_is_timed(rt::Backend& backend, id<MTLDevice> device) {
    id<MTLCommandQueue> queue = [device newCommandQueue];
    Uploads uploads;
    uploads.buffer = mtl::Context::get().create_buffer(1u << 22, mtl::Storage::Shared, "rt test uploads");
    expect(queue != nil && uploads.buffer != nullptr, "a queue and upload memory for the test");
    if (queue == nil || uploads.buffer == nullptr) {
        return;
    }
    constexpr std::uint32_t kSize = 256u, kSlices = 2u;   // a row a group, two packed pairs of fields
    constexpr std::size_t kTexel = 8u;                    // RGBA16F
    rt::RtWaterDevice water(backend);
    expect(water.make_programs(), "every water program's pipeline is made");
    id<MTLBuffer> back = [device newBufferWithLength:kTexel * kSize * kSize * kSlices options:MTLResourceStorageModeShared];
    std::memset(back.contents, 0xAB, back.length);
    for (unsigned frame = 0; frame < 2u; ++frame) {
        // Two frames on slot 0: the first's times are read when the slot comes round (frame()).
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        backend.frame(0u);
        if (frame == 1u) {
            const std::uint64_t ticks = backend.timed_ticks(rt::kTimedTracer, 0u);
            rt::QueueTimes spans{};
            const bool spanned = backend.queue_times(0u, nullptr, spans);
            std::printf("gpu times: %llu ticks, %.6f ms a tick, the transform's stretch %.4f ms\n", static_cast<unsigned long long>(ticks),
                        backend.ms_per_tick(), static_cast<double>(ticks) * backend.ms_per_tick());
            expect(backend.ms_per_tick() > 0.0, "the GPU's ticks have a length in milliseconds");
            expect(ticks > 0u, "the stretch around the transform has a time on the GPU's clock");
            expect(spanned && spans.graphics_end_ms > spans.graphics_begin_ms && !spans.async,
                   "the queues' spans have the tracer's graphics side, and no async side on Metal");
            expect(backend.timed_ticks(rt::kTimedTracer, 0u) == 0u, "reading a stretch's time clears it");
            [commands commit];
            break;
        }
        backend.begin((__bridge void*)commands, 0u, nullptr);
        water.begin_frame(rt::RtWaterFrame{(__bridge void*)commands, 0u, nullptr, nullptr, 1u,
                                           [&uploads](std::size_t bytes, std::size_t alignment) { return uploads.take(bytes, alignment); }, {}});
        water::WaterImageDesc desc;
        desc.format = water::WaterFormat::Rgba16f;
        desc.dim = water::WaterDim::Tex2DArray;
        desc.width = desc.height = kSize;
        desc.layers = kSlices;
        desc.name = "rt test rows";
        const std::vector<std::uint8_t> ones(kTexel * kSize * kSize * kSlices, 0xFFu);
        const water::WaterHandle rows = water.make_filled_image(desc, ones);
        desc.format = water::WaterFormat::Rgba32f;
        desc.layers = 1u;
        desc.name = "rt test still spectrum";
        const water::WaterHandle still = water.make_filled_image(desc, std::vector<std::uint8_t>(std::size_t{16} * kSize * kSize, 0u));
        expect(rows != water::kNoWaterHandle && still != water::kNoWaterHandle, "a filled RGBA16F array image and a still sea's spectrum are made");
        backend.time_mark(rt::kTimedTracer, false);
        water::WaterBinds binds;
        water::FftConstantsC constants{};
        constants.tile[0] = 1931.0f;
        constants.running = 1u;
        binds.constants[0].resize(sizeof(constants));
        std::memcpy(binds.constants[0].data(), &constants, sizeof(constants));
        const auto reads = water::water_binding(water::WaterProgram::FftRows, "g_h0");
        const auto writes = water::water_binding(water::WaterProgram::FftRows, "g_rows");
        expect(reads.has_value() && writes.has_value(), "fft_rows' layout names g_h0 and g_rows");
        if (reads.has_value() && writes.has_value()) {
            binds.refs[*reads] = water::WaterRef::image(still);
            binds.refs[*writes] = water::WaterRef::image(rows);
        }
        const bool ran = water.dispatch(water::WaterQueue::Graphics, water::WaterProgram::FftRows, binds, {kSize, 1u, 1u});
        expect(ran, "fft_rows is recorded on the frame's commands");
        backend.time_mark(rt::kTimedTracer, true);
        // What the program wrote, copied where the CPU reads it.
        const rt::TextureView view = backend.program_image_to_read(rows);
        backend.end();
        water.end_frame();
        if (view.texture != nullptr) {
            id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
            [blit copyFromTexture:(__bridge id<MTLTexture>)view.texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(kSize, kSize, 1) toBuffer:back destinationOffset:0
                destinationBytesPerRow:kTexel * kSize destinationBytesPerImage:kTexel * kSize * kSize];
            for (std::uint32_t slice = 1; slice < kSlices; ++slice) {
                [blit copyFromTexture:(__bridge id<MTLTexture>)view.texture sourceSlice:slice sourceLevel:0
                         sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(kSize, kSize, 1) toBuffer:back
                    destinationOffset:kTexel * kSize * kSize * slice destinationBytesPerRow:kTexel * kSize
                destinationBytesPerImage:kTexel * kSize * kSize];
            }
            [blit endEncoding];
        }
        [commands commit];
        [commands waitUntilCompleted];
        expect(commands.status == MTLCommandBufferStatusCompleted && commands.error == nil, "the GPU ran the frame without an error");
        std::uint32_t nonzero = 0u;
        const auto* halves = static_cast<const std::uint16_t*>(back.contents);
        const std::uint32_t count = kSize * kSize * kSlices * 4u;
        for (std::uint32_t i = 0; i < count; ++i) {
            nonzero += (halves[i] & 0x7FFFu) != 0u ? 1u : 0u;   // a zero of either sign
        }
        std::printf("fft_rows: %u of %u values left that are not zero\n", nonzero, count);
        expect(view.texture != nullptr && nonzero == 0u, "every value a still sea's transform writes is zero on the GPU");
        // The calibration needs its two clock samples a fifth of a second apart.
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

void start_with_the_setting_on(id<MTLDevice> device) {
    const RtCaps real = record_of(device);
    galaxy::render::set_rt_caps(real);
    rt::set_rt_wanted(true);
    if (!galaxy::render::rt_capable(real)) {
        rt::Backend backend;
        expect(!backend.start(nullptr, nullptr) && !backend.started(), "a device that cannot trace starts no tracer");
        std::printf("this device cannot trace (%s): only the refusal is checked\n", galaxy::render::rt_refusal(real));
        rt::set_rt_wanted(false);
        return;
    }
    const std::uint32_t held = table_shaders_held();
    std::printf("tracer shaders: %u of %u in this build\n", held, static_cast<unsigned>(RtShader::Count));
    expect(real.shaders && galaxy::render::rt_shaders_present(), "the build holds the tracer's MSL (platform/apple/metal.cmake makes it)");
    expect(held == static_cast<std::uint32_t>(RtShader::Count), "every shader of the table is in the build");
    {
        rt::Backend backend;
        const auto start_from = std::chrono::steady_clock::now();
        expect(backend.start(nullptr, nullptr), "the Metal back end starts on a device that traces");
        const double start_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_from).count();
        std::printf("the start held its thread %.1f ms\n", start_ms);
        expect(start_ms < 100.0, "the start makes no pass on the thread that draws the frame");
        // Off before they are made: nobody waits, and the start after it takes the same passes up.
        const auto stop_from = std::chrono::steady_clock::now();
        backend.stop();
        const double stop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stop_from).count();
        std::printf("a stop while they are made held it %.1f ms\n", stop_ms);
        expect(stop_ms < 100.0 && !backend.started() && !rt::rt_active(), "a stop does not wait for passes being made");
        expect(backend.start(nullptr, nullptr), "on again");
        backend.wait();
        expect(backend.started() && backend.poll() && backend.clear_ready() && !backend.failed(), "its passes' pipelines are all made");
        expect(rt::rt_active(), "and the gate is open");
        const std::uint32_t missing = backend.make_every_pass();
        std::printf("tracer passes: %u refused\n", missing);
        expect(missing == 0u, "the device makes every pass of the table: none refused");
        a_water_program_runs_and_is_timed(backend, device);
        a_structure_is_placed_in_any_range_of_the_core(backend, device);
        a_tracer_buffer_has_an_address_the_builds_resolve(backend);
        the_instances_pass_writes_metal_descriptors(backend, device);
        backend.stop();
        expect(!rt::rt_active(), "stopping closes it");
    }
    // The same device with the shaders taken as absent: start refuses at the gate, naming them.
    RtCaps without_shaders = real;
    without_shaders.shaders = false;
    galaxy::render::set_rt_caps(without_shaders);
    {
        rt::Backend backend;
        expect(!backend.start(nullptr, nullptr) && !rt::rt_active(), "no shaders, no tracer");
        expect(std::strstr(galaxy::render::rt_refusal(galaxy::render::rt_caps()), "shaders") != nullptr, "and the refusal names the shaders");
    }
    galaxy::render::set_rt_caps(real);
    rt::set_rt_wanted(false);
}

}  // namespace

int main() {
    @autoreleasepool {
        mtl::Context& context = mtl::Context::get();
        if (!context.initialize("")) {
            std::printf("SKIPPED: no Metal device here (%s)\n", context.failure().c_str());
            return 77;  // nothing was judged: skipped, never passed
        }
        id<MTLDevice> device = (__bridge id<MTLDevice>)context.device();
        std::printf("device: %s\n", device.name.UTF8String);
        start_makes_nothing_while_the_setting_is_off();
        start_with_the_setting_on(device);
        if (failures == 0) {
            std::printf("rt metal context tests passed\n");
            return 0;
        }
        std::printf("rt metal context tests: %d failed\n", failures);
        return 1;
    }
}
