// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RendererMtl: the draws' textures and samplers, parallel recording, test captures, and the temporal
// scene. As vk/renderer_vk_frame.cpp's second half.
#include "renderer_mtl_internal.h"

#include "galaxy/host_extension.h"  // vram_budget_bytes
#include "galaxy/render/screenshot.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/idle_clock.h"
#include "render/core/frame_core.h"
#include "render/core/sampler_renewal.h"

#include <nebula_frame_list.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace galaxy::render {

using namespace mtl_detail;

namespace {

constexpr SamplerKey kDefaultSamplerKey{1u | (1u << 2u) | (1u << 4u) | (5u << 5u), 0.0f, 32.0f, 0.0f};

// The upscaler setting's values the Metal renderer runs as a temporal scene (render_config.cpp's names).
constexpr unsigned kUpscalerSgsr2 = 5u;
constexpr unsigned kUpscalerMetalFx = 6u;

// MTLSamplerDescriptor.lodBias: macOS 26 and iOS 26 (Apple's reference), declared from those SDKs on.
#if defined(__MAC_26_0) || defined(__IPHONE_26_0)
#define NEBULA_MTL_SAMPLER_LOD_BIAS 1
#else
#define NEBULA_MTL_SAMPLER_LOD_BIAS 0
#endif

#if NEBULA_MTL_SAMPLER_LOD_BIAS
// Whether the device applies a sampler's lodBias: one pixel drawn at level 0 of a texture whose level 2 is white, through
// a sampler biased by 2. macOS 26.6 on an M1 Max takes the property and ignores it (the level drawn stays 0), so the
// system version alone does not say.
API_AVAILABLE(macos(26.0), ios(26.0))
bool device_applies_lod_bias() {
    static const char* const kSource =
        "#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "struct V { float4 pos [[position]]; float2 uv; };\n"
        "vertex V probe_vs(uint id [[vertex_id]]) {\n"
        "    const float2 p = float2((id << 1) & 2, id & 2);\n"
        "    V o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); o.uv = p; return o;\n"
        "}\n"
        "fragment float4 probe_fs(V i [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {\n"
        "    return t.sample(s, i.uv, bias(0.0));\n"
        "}\n";
    @autoreleasepool {
        id<MTLDevice> const device = metal_device();
        NSError* error = nil;
        id<MTLLibrary> const library = [device newLibraryWithSource:@(kSource) options:nil error:&error];
        if (library == nil) {
            return false;
        }
        MTLRenderPipelineDescriptor* const pipeline = [MTLRenderPipelineDescriptor new];
        pipeline.vertexFunction = [library newFunctionWithName:@"probe_vs"];
        pipeline.fragmentFunction = [library newFunctionWithName:@"probe_fs"];
        pipeline.colorAttachments[0].pixelFormat = MTLPixelFormatR8Unorm;
        id<MTLRenderPipelineState> const state = [device newRenderPipelineStateWithDescriptor:pipeline error:&error];
        constexpr unsigned kSize = 16u;
        MTLTextureDescriptor* const levels =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:kSize height:kSize mipmapped:YES];
        id<MTLTexture> const texture = [device newTextureWithDescriptor:levels];
        MTLTextureDescriptor* const one =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:kSize height:kSize mipmapped:NO];
        one.usage = MTLTextureUsageRenderTarget;
        one.storageMode = MTLStorageModeShared;
        id<MTLTexture> const target = [device newTextureWithDescriptor:one];
        MTLSamplerDescriptor* const biased = [MTLSamplerDescriptor new];
        biased.minFilter = biased.magFilter = MTLSamplerMinMagFilterNearest;
        biased.mipFilter = MTLSamplerMipFilterNearest;
        biased.lodBias = 2.0f;
        id<MTLSamplerState> const sampler = [device newSamplerStateWithDescriptor:biased];
        id<MTLCommandQueue> const queue = [device newCommandQueue];
        if (state == nil || texture == nil || target == nil || sampler == nil || queue == nil) {
            return false;
        }
        for (NSUInteger level = 0; level < texture.mipmapLevelCount; ++level) {
            const unsigned side = std::max(1u, kSize >> level);
            const std::vector<std::uint8_t> texels(std::size_t{side} * side, level == 2u ? 255u : 0u);
            [texture replaceRegion:MTLRegionMake2D(0, 0, side, side) mipmapLevel:level withBytes:texels.data() bytesPerRow:side];
        }
        MTLRenderPassDescriptor* const pass = [MTLRenderPassDescriptor new];
        pass.colorAttachments[0].texture = target;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> const commands = [queue commandBuffer];
        id<MTLRenderCommandEncoder> const encoder = [commands renderCommandEncoderWithDescriptor:pass];
        [encoder setRenderPipelineState:state];
        [encoder setFragmentTexture:texture atIndex:0];
        [encoder setFragmentSamplerState:sampler atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        if (commands.status != MTLCommandBufferStatusCompleted) {
            return false;
        }
        std::uint8_t texel = 0u;
        [target getBytes:&texel bytesPerRow:kSize fromRegion:MTLRegionMake2D(kSize / 2u, kSize / 2u, 1, 1) mipmapLevel:0];
        return texel > 127u;
    }
}
#endif

// Whether the samplers take a level bias. Otherwise the settings' bias goes to the programs (program_mip_bias), and a
// texture's own bias (the game's, a replacement's) is folded into the sampler's level range (sampler_for).
bool sampler_takes_lod_bias() noexcept {
#if NEBULA_MTL_SAMPLER_LOD_BIAS
    if (@available(macOS 26.0, iOS 26.0, *)) {
        static const bool applied = device_applies_lod_bias();
        return applied;
    }
#endif
    return false;
}

float settings_lod_bias(const RenderConfig& cfg) noexcept {
    return static_cast<float>(std::clamp(cfg.texture_lod_bias, 0u, 8u)) * 0.5f;
}

// A map's own level bias as a sampler would add it (sampler_for: lodBias within [-16, 15.984375]), for the programs to add
// (program.hlsli TABLE_BIAS); none for a sampler without levels, which draws the first level whatever the bias.
float table_lod_bias(const SamplerKey& key) noexcept {
    const std::uint32_t minf = (key.filter >> 5u) & 7u;
    if ((minf & 3u) == 0u) {
        return 0.0f;
    }
    return std::clamp(key.lod_bias, -16.0f, 15.984375f);
}

void note_lod_bias_form(bool sampler) {
    static bool noted = false;
    if (!noted) {
        noted = true;
        std::fprintf(stderr, "[samplers] lod bias: %s\n", sampler ? "sampler" : "program");
    }
}

}  // namespace

float RendererMtl::program_mip_bias() const {
    return sampler_takes_lod_bias() ? 0.0f : settings_lod_bias(get_render_config());
}

// ---- textures and samplers of the draws ----

void RendererMtl::attach_texture_uploads(TextureStore& cache) {
    mirrored_store_ = &cache;
    cache.backend().set_upload_list(frame_->upload_blit);
}

std::uint32_t RendererMtl::texture_slot(const TextureHandle& handle) const noexcept {
    if (handle.resource != nullptr) {
        return handle.srv_index;
    }
    // The array's last slot reads the null texture.
    const std::uint32_t slots = mirrored_store_ != nullptr ? mirrored_store_->backend().array_slots() : 0u;
    return slots != 0u ? slots - 1u : 0u;
}

std::uint32_t RendererMtl::sampler_generation() const noexcept {
    return sampler_generation_ + (mirrored_store_ != nullptr ? mirrored_store_->backend().array_generation() : 0u);
}

// The sampler a key describes (layout: make_sampler_key in render_core.cpp; the other renderers' sampler_for).
mtl::Object RendererMtl::sampler_for(const SamplerKey& key, const RenderConfig& cfg) {
    const SamplerCacheKey cache_key{key, sampler_config_key(cfg)};
    if (const auto it = samplers_.find(cache_key); it != samplers_.end()) {
        return it->second;
    }
    const auto wrap = [](std::uint32_t mode) {
        switch (mode) {
        case 0: return MTLSamplerAddressModeClampToEdge;
        case 2: return MTLSamplerAddressModeMirrorRepeat;
        default: return MTLSamplerAddressModeRepeat;
        }
    };
    const bool sampler_bias = sampler_takes_lod_bias();
    note_lod_bias_form(sampler_bias);
    const float cfg_bias = settings_lod_bias(cfg);
    const unsigned anisotropy = std::clamp(cfg.anisotropic_filtering, 1u, 16u);
    const bool mag_linear = (key.filter & 16u) != 0u;
    const std::uint32_t minf = (key.filter >> 5u) & 7u;
    // The minified filter (texture_sampler.h min_filter_code): 4 linear, plus 1 the nearest level or 2 between levels.
    const bool min_linear = minf >= 4u;
    // 3: linear without anisotropy (make_sampler_key's arbitrary levels). Levels drawn by hand take neither anisotropy
    // nor the settings' bias (kSamplerAuthoredLevels).
    const bool authored = (key.filter & kSamplerAuthoredLevels) != 0u;
    const bool no_anisotropy = (minf & 3u) == 3u || authored;
    const unsigned mip_mode = (minf & 3u) == 3u ? 2u : minf & 3u;
    const bool use_anisotropic = anisotropy > 1u && mip_mode != 0u && min_linear && mag_linear && !no_anisotropy;
    @autoreleasepool {
        MTLSamplerDescriptor* const descriptor = [MTLSamplerDescriptor new];
        descriptor.magFilter = mag_linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        descriptor.minFilter = min_linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        descriptor.sAddressMode = wrap(key.filter & 3u);
        descriptor.tAddressMode = wrap((key.filter >> 2u) & 3u);
        descriptor.rAddressMode = MTLSamplerAddressModeClampToEdge;
        // An anisotropic filter blends between levels, as Direct3D's does.
        descriptor.mipFilter = mip_mode == 0u ? MTLSamplerMipFilterNotMipmapped
                               : mip_mode == 2u || use_anisotropic ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
        descriptor.maxAnisotropy = use_anisotropic ? anisotropy : 1u;
        if (mip_mode != 0u) {
            float min_lod = key.min_lod;
            float max_lod = key.max_lod > key.min_lod ? key.max_lod : key.min_lod;
            if (!sampler_bias && bindless_ && key.lod_bias != 0.0f) {
                // The array form, whose programs take no bias of the sampler's own (the bound tables carry it to them,
                // TABLE_BIAS): the texture's own bias moves the end of the level range it points past, so the level
                // drawn at the range's start is the one the bias picks there. Close, not exact: a level the bias would
                // pick only further in is cut off (Beach Bowl's shallows draw as opaque as the deep sea).
                if (key.lod_bias > 0.0f) {
                    min_lod = std::min(max_lod, min_lod + key.lod_bias);
                } else {
                    max_lod = std::max(min_lod, max_lod + key.lod_bias);
                }
            }
            descriptor.lodMinClamp = min_lod;
            descriptor.lodMaxClamp = max_lod;
        }
        // The level bias, in the sampler where Metal takes one (lodBias, S4.6 within [-16, 15.999]); before macOS 26 and
        // iOS 26 the programs add the settings' part (program_mip_bias, the scene-kind maps' frame bias).
#if NEBULA_MTL_SAMPLER_LOD_BIAS
        if (sampler_bias) {
            if (@available(macOS 26.0, iOS 26.0, *)) {
                const float bias = std::clamp(key.lod_bias + (authored ? 0.0f : cfg_bias), -16.0f, 15.984375f);
                descriptor.lodBias = bias;
            }
        }
#endif
        if (!sampler_bias && key.lod_bias != 0.0f) {
            static bool noted = false;
            if (!noted) {
                noted = true;
                std::fprintf(stderr, "[samplers] a texture's own lod bias (%.2f) %s: the sampler takes none\n",
                             static_cast<double>(key.lod_bias),
                             bindless_ ? "moves its level range" : "goes to the programs with the draw's table");
            }
        }
        descriptor.supportArgumentBuffers = bindless_ ? YES : NO;
        id<MTLSamplerState> const made = [metal_device() newSamplerStateWithDescriptor:descriptor];
        if (made == nil) {
            throw std::runtime_error("device lost: [samplers] a sampler could not be made");
        }
        const mtl::Object sampler = own(made);
        samplers_.emplace(cache_key, sampler);
        return sampler;
    }
}

void RendererMtl::write_sampler(unsigned slot, mtl::Object sampler) {
    if (@available(macOS 13.0, iOS 16.0, *)) {
        const MTLResourceID resource = [(__bridge id<MTLSamplerState>)sampler gpuResourceID];
        std::memcpy(sampler_array_->mapped + std::size_t{slot} * 8u, &resource, 8u);
    }
}

// Every slot of the sampler array holds `sampler`: a slot no draw named yet reads the default sampler.
void RendererMtl::fill_sampler_array(mtl::Object sampler) {
    for (std::uint32_t slot = 0; slot < sampler_array_slots_; ++slot) {
        write_sampler(slot, sampler);
    }
}

std::uint32_t RendererMtl::sampler_slot(const SamplerKey& key) {
    const RenderConfig cfg = get_render_config();
    const auto allocation = sampler_slots_.get_within(make_sampler_slot_key(key, cfg), sampler_array_slots_);
    if (allocation.stand_in && sampler_slots_.nears() == 1u) {
        std::fprintf(stderr, "[samplers] the array is full inside a frame: new samplers draw with near ones until the next frame\n");
    }
    if (allocation.created) {
        write_sampler(allocation.index, sampler_for(key, cfg));
    }
    return allocation.index;
}

bool RendererMtl::make_texture_list_chunk(std::uint32_t pairs, std::uint32_t*& mapped, gpu::Address& address) {
    std::shared_ptr<mtl::Buffer> buffer =
        mtl::Context::get().create_buffer(std::uint64_t{pairs} * 8u, mtl::Storage::Shared, "texture lists");
    if (!buffer) {
        return false;
    }
    mapped = reinterpret_cast<std::uint32_t*>(buffer->mapped);
    address = buffer->address;
    texture_list_chunks_.push_back(std::move(buffer));
    return true;
}

gpu::TextureArrays RendererMtl::draw_texture_arrays(gpu::Address lists) {
    gpu::TextureArrays arrays;
    // The draws read the array only in its form (bindless_); where they bind tables it is the tracer's alone.
    arrays.textures = gpu::Table{reinterpret_cast<std::uint64_t>(
        bindless_ && mirrored_store_ != nullptr ? mirrored_store_->backend().texture_array() : nullptr)};
    arrays.samplers = gpu::Table{reinterpret_cast<std::uint64_t>(sampler_array_ ? sampler_array_->buffer : nullptr)};
    arrays.lists = lists;
    return arrays;
}

void RendererMtl::bind_draw_textures(gpu::Address lists) {
    const gpu::TextureArrays arrays = draw_texture_arrays(lists);
    encoder_.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
}

// Without arrays: a draw's table, as many maps as mtl::kBoundTableSlots, the rest the null texture.
void RendererMtl::write_table(mtl::BoundTextures& table, const TextureHandle* handles, unsigned count,
                              const TextureStore& cache) {
    const TextureBackend& backend = cache.backend();
    for (unsigned m = 0; m < mtl::kBoundTableSlots; ++m) {
        const bool bound = m < count && handles[m].resource != nullptr;
        table.textures[m] = bound ? backend.texture_at(handles[m].srv_index) : backend.null_texture();
    }
}

gpu::Table RendererMtl::texture_table_for(const TextureHandle* handles, unsigned count, const TextureStore& cache) {
    Frame& frame = *frame_;
    if (frame.tables_used == frame.tables.size()) {
        frame.tables.emplace_back();
    }
    mtl::BoundTextures& table = frame.tables[frame.tables_used++];
    write_table(table, handles, count, cache);
    return gpu::Table{reinterpret_cast<std::uint64_t>(&table)};
}

gpu::Table RendererMtl::persistent_texture_table(const TextureHandle* handles, unsigned count, const TextureStore& cache,
                                                 gpu::Table old) {
    if (old.ptr != 0u) {
        retire_texture_table(old);
    }
    mtl::BoundTextures* table = nullptr;
    if (!free_tables_.empty()) {
        table = free_tables_.back();
        free_tables_.pop_back();
    } else {
        persistent_tables_.push_back(std::make_unique<mtl::BoundTextures>());
        table = persistent_tables_.back().get();
    }
    write_table(*table, handles, count, cache);
    return gpu::Table{reinterpret_cast<std::uint64_t>(table)};
}

void RendererMtl::retire_texture_table(gpu::Table table) {
    retire_ring_.retire(frame_slot_, [this, bound = reinterpret_cast<mtl::BoundTextures*>(table.ptr)] { free_tables_.push_back(bound); });
}

// A bound table's samplers (without arrays); the maps past `count` read the default sampler.
gpu::Table RendererMtl::sampler_table_for(const SamplerKey* keys, unsigned count) {
    if (count == 0u) {
        return default_sampler_table_;
    }
    const RenderConfig cfg = get_render_config();
    SamplerTableKey table_key = make_sampler_table_key(keys, count, cfg);
    if (const auto it = sampler_tables_.find(table_key); it != sampler_tables_.end()) {
        return gpu::Table{reinterpret_cast<std::uint64_t>(it->second.get())};
    }
    auto table = std::make_unique<mtl::BoundSamplers>();
    // Where the samplers add no bias, each map's own goes to the programs with the table (program.hlsli TABLE_BIAS).
    const bool program_bias = !sampler_takes_lod_bias();
    for (unsigned i = 0; i < mtl::kBoundTableSlots; ++i) {
        const SamplerKey& key = i < count ? keys[i] : kDefaultSamplerKey;
        table->samplers[i] = sampler_for(key, cfg);
        table->lod_bias[i] = program_bias ? table_lod_bias(key) : 0.0f;
        table->biased = table->biased || table->lod_bias[i] != 0.0f;
    }
    const gpu::Table made{reinterpret_cast<std::uint64_t>(table.get())};
    sampler_tables_.emplace(std::move(table_key), std::move(table));
    return made;
}

// Between frames, with nothing recorded (core::renew_samplers): the samplers start again beside the old ones when the
// settings change, the array is nearly full, or half the samplers the array may hold are made (without arrays, the
// array's length of the other renderers: the caches stay bounded by the game's own states). A new sampler array, or a
// new default table, every slot the default sampler (wrap, linear, mip point, every level); what the frames in flight
// read goes to the retire ring, and the walker writes its lists or tables again (sampler_generation).
void RendererMtl::reset_sampler_frame() {
    const RenderConfig cfg = get_render_config();
    const unsigned used = sampler_slots_.used();
    struct Samplers {
        RendererMtl& renderer;
        const RenderConfig& cfg;
        [[nodiscard]] std::size_t samplers_made() const noexcept { return renderer.samplers_.size(); }
        void make_samplers(core::RetireRing& ring, unsigned slot, std::uint32_t config, bool all) {
            renderer.replace_samplers(ring, slot, cfg, config, all);
        }
    } samplers{*this, cfg};
    const std::size_t crowd = bindless_ ? std::max<std::size_t>(sampler_array_slots_ / 2u, 1u) : kSamplerHeapSlots;
    bool restarted = false;
    if (core::renew_samplers(samplers, retire_ring_, frame_slot_,
                             {bindless_ ? &sampler_slots_ : nullptr, sampler_config_, sampler_slots_ready_, sampler_generation_},
                             sampler_config_key(cfg), sampler_array_slots_, sampler_frame_room(sampler_array_slots_), crowd,
                             &restarted) &&
        restarted) {
        std::fprintf(stderr, "[samplers] %u of %u slots, %zu samplers made: new ones beside the old\n", used,
                     sampler_array_slots_, samplers_.size());
    }
}

std::shared_ptr<mtl::Buffer> RendererMtl::make_sampler_array() const {
    std::shared_ptr<mtl::Buffer> array = mtl::Context::get().create_buffer(std::uint64_t{sampler_array_slots_} * 8u,
                                                                           mtl::Storage::Shared, "sampler array");
    if (!array) {
        throw std::runtime_error("device lost: the sampler array could not be made");
    }
    return array;
}

// The old array (or the old tables) and the samplers of other settings (every one when `all`) go to the retire ring:
// released once this slot's fence has passed.
void RendererMtl::replace_samplers(core::RetireRing& ring, unsigned slot, const RenderConfig& cfg, std::uint32_t config,
                                   bool all) {
    std::vector<mtl::Object> gone;
    std::erase_if(samplers_, [&](auto& entry) {
        if (!all && entry.first.config == config) {
            return false;
        }
        gone.push_back(entry.second);
        return true;
    });
    if (!gone.empty()) {
        ring.retire(slot, [gone = std::move(gone)]() mutable {
            for (mtl::Object& sampler : gone) {
                mtl::release(sampler);
            }
        });
    }
    if (bindless_) {
        // The first array is the one made at the start; a start again makes its own.
        if (sampler_slots_ready_ && sampler_array_) {
            ring.retire(slot, std::move(sampler_array_));
            sampler_array_ = make_sampler_array();
        }
        fill_sampler_array(sampler_for(kDefaultSamplerKey, cfg));
        return;
    }
    std::vector<std::unique_ptr<mtl::BoundSamplers>> tables;
    tables.reserve(sampler_tables_.size());
    for (auto& [key, table] : sampler_tables_) {
        tables.push_back(std::move(table));
    }
    sampler_tables_.clear();
    if (!tables.empty()) {
        ring.retire(slot, std::move(tables));
    }
    std::array<SamplerKey, mtl::kBoundTableSlots> keys{};
    keys.fill(kDefaultSamplerKey);
    default_sampler_table_ = sampler_table_for(keys.data(), mtl::kBoundTableSlots);
}

gpu::Address RendererMtl::zero_stream(std::uint32_t bytes) {
    if (bytes > zero_stream_bytes_) {
        // Frames in flight read the old one: it goes with them.
        if (zero_vertices_) {
            retire_ring_.retire(frame_slot_, std::move(zero_vertices_));  // upload memory: not in the textures' count
        }
        zero_stream_bytes_ = std::max(bytes, 1u << 16u);
        UploadBuffer memory = gpu::create_upload_memory(device(), zero_stream_bytes_, "zero stream");
        if (!memory) {
            throw std::runtime_error("device lost: the zero stream could not be made");
        }
        std::memset(memory.cpu, 0, zero_stream_bytes_);
        zero_vertices_ = std::move(memory.buffer);
        zero_stream_address_ = memory.gpu;
    }
    return zero_stream_address_;
}

// ---- parallel recording ----

// A chunk of a recorded pass replayed inline, as the walker would have drawn it.
void RendererMtl::replay_draws(std::uint8_t aux, const gpu::DrawOp* ops, std::size_t count) {
    set_draw_aux(aux);
    gpu::replay_ops(encoder_, ops, count, [this](const gpu::TextureArrays& arrays) {
        encoder_.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
    });
}

bool RendererMtl::parallel_record_begin(const std::uint8_t* chunk_aux, unsigned chunk_count) {
    constexpr unsigned kMaxRecordPasses = 64u;
    if (chunk_count == 0u || record_passes_ >= kMaxRecordPasses) {
        return false;
    }
    // A tile-based GPU stores the targets at a pass's end and loads them at the next one's start: there every scene pass
    // is a parallel one from now on, and chunks of the pass's own targets run inside it.
    parallel_scene_pass_ = mtl::Context::get().caps().apple_gpu;
    if (parallel_scene_pass_ && parallel_record_in_pass(chunk_aux, chunk_count)) {
        return true;
    }
    // The pass the walk had open ran its draws before; the chunks run in passes of their own.
    end_scene_pass("parallel recording");
    record_aux_.assign(chunk_aux, chunk_aux + chunk_count);
    record_encoders_.assign(chunk_count, nullptr);
    record_runs_.clear();
    record_width_ = live_->color->width;
    record_height_ = live_->color->height;
    @autoreleasepool {
        for (std::size_t first = 0; first < record_aux_.size();) {
            const unsigned aux = effective_draw_aux(record_aux_[first]);
            std::size_t next = first;
            while (next < record_aux_.size() && effective_draw_aux(record_aux_[next]) == aux) {
                ++next;
            }
            // A run of chunks with the same targets: one parallel pass, in a command buffer of its own (a command
            // buffer has one encoder open at a time).
            next_command_buffer(GpuPass::Scene);
            scene_pass_aux_ = aux;
            MTLRenderPassDescriptor* const descriptor =
                (__bridge_transfer MTLRenderPassDescriptor*)scene_pass_descriptor(aux, nullptr, false, 0u);
            id<MTLParallelRenderCommandEncoder> const parallel =
                [commands_of(commands_) parallelRenderCommandEncoderWithDescriptor:descriptor];
            if (parallel == nil) {
                throw std::runtime_error("device lost: a parallel pass could not begin");
            }
            parallel.label = @"parallel recording";
            for (std::size_t chunk = first; chunk < next; ++chunk) {
                // The chunks run in the order their encoders were made.
                record_encoders_[chunk] = own([parallel renderCommandEncoder]);
            }
            record_runs_.push_back(RecordRun{commands_, own(parallel)});
            ++gpu_window_.passes;
            ++record_passes_;
            first = next;
        }
    }
    // What the frame records after the chunks.
    next_command_buffer(current_pass_);
    return true;
}

bool RendererMtl::parallel_record_in_pass(const std::uint8_t* chunk_aux, unsigned chunk_count) {
    const unsigned aux = effective_draw_aux(chunk_aux[0]);
    for (unsigned chunk = 1; chunk < chunk_count; ++chunk) {
        if (effective_draw_aux(chunk_aux[chunk]) != aux) {
            return false;
        }
    }
    // A pass opened before parallel_scene_pass_ is a plain one: it ends here. begin_scene_pass_with keeps an open pass
    // of these targets.
    if (scene_pass_open_ && scene_parallel_ == nullptr) {
        end_scene_pass("parallel recording");
    }
    begin_scene_pass_with(aux, nullptr, false, "parallel recording");
    if (scene_parallel_ == nullptr) {
        return false;
    }
    record_aux_.assign(chunk_aux, chunk_aux + chunk_count);
    record_encoders_.assign(chunk_count, nullptr);
    record_runs_.clear();
    record_width_ = live_->color->width;
    record_height_ = live_->color->height;
    // The encoders run in the order they are made: the draws before, the chunks, then pass_ again for those after.
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_open_pass(nullptr);
    }
    [pass_of(pass_) endEncoding];
    drop(pass_);
    @autoreleasepool {
        id<MTLParallelRenderCommandEncoder> const parallel = (__bridge id<MTLParallelRenderCommandEncoder>)scene_parallel_;
        for (mtl::Object& encoder : record_encoders_) {
            encoder = own([parallel renderCommandEncoder]);
        }
        pass_ = own([parallel renderCommandEncoder]);
    }
    if (pass_ == nullptr) {
        throw std::runtime_error("device lost: the scene pass could not go on after its chunks");
    }
    attach_scene_encoder();
    return true;
}

void RendererMtl::parallel_record_chunk(unsigned chunk, const gpu::DrawOp* ops, std::size_t count) {
    @autoreleasepool {
        const mtl::Object pass = record_encoders_[chunk];
        if (bindless_ && mirrored_store_ != nullptr) {
            const mtl::Object targets[] = {live_->color->texture,
                                           live_->depth->texture,
                                           live_->ms_color ? live_->ms_color->texture : nullptr,
                                           live_->ms_depth ? live_->ms_depth->texture : nullptr,
                                           motion_.motion ? motion_.motion->texture : nullptr,
                                           motion_.reactive ? motion_.reactive->texture : nullptr,
                                           motion_.layer_color ? motion_.layer_color->texture : nullptr,
                                           motion_.layer_trans ? motion_.layer_trans->texture : nullptr};
            mirrored_store_->backend().use_textures(pass, targets, std::size(targets));
        }
        gpu::Encoder encoder;
        encoder.configure(encoding_layout_);
        encoder.attach(pass, record_width_, record_height_);
        gpu::replay_ops(encoder, ops, count, [&encoder](const gpu::TextureArrays& arrays) {
            encoder.set_texture_arrays(arrays.textures, arrays.samplers, arrays.lists);
        });
        [pass_of(pass) endEncoding];
        mtl::release(pass);
        record_encoders_[chunk] = nullptr;
    }
}

void RendererMtl::parallel_record_end() {
    // A chunk that was never replayed still ends its encoder: a parallel pass ends after all of its own.
    for (mtl::Object& pass : record_encoders_) {
        if (pass != nullptr) {
            [pass_of(pass) endEncoding];
            drop(pass);
        }
    }
    if (!record_runs_.empty()) {
        scene_pass_closed_by_ = "parallel recording";
    }
    for (RecordRun& run : record_runs_) {
        [(__bridge id<MTLParallelRenderCommandEncoder>)run.parallel endEncoding];
        drop(run.parallel);
    }
    record_runs_.clear();
    reset_draw_bindings();
}

// ---- test captures ----

void RendererMtl::finish_pictures() {
    wait_for_gpu_idle();
    debug_log_backbuffer_readback();
    wait_picture_files();
}

void RendererMtl::set_debug_capture_paths(std::string backbuffer_ppm_path) {
    backbuffer_capture_path_ = std::move(backbuffer_ppm_path);
}

namespace {

// `width` x `height` pixels of `texture` (four bytes each) into `buffer`, by a blit of `commands`.
void copy_texture_out(id<MTLCommandBuffer> commands, id<MTLTexture> texture, id<MTLBuffer> buffer, unsigned width,
                      unsigned height) {
    id<MTLBlitCommandEncoder> const blit = [commands blitCommandEncoder];
    blit.label = @"capture";
    [blit copyFromTexture:texture
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(width, height, 1)
                        toBuffer:buffer
               destinationOffset:0
          destinationBytesPerRow:NSUInteger{width} * 4u
        destinationBytesPerImage:NSUInteger{width} * height * 4u];
    [blit endEncoding];
}

}  // namespace

std::shared_ptr<mtl::Buffer> RendererMtl::capture_buffer(std::uint64_t bytes, const char* name) {
    std::shared_ptr<mtl::Buffer> readback =
        captures_.spare([bytes](const std::shared_ptr<mtl::Buffer>& kept) { return kept->size >= bytes; });
    if (!readback) {
        readback = mtl::Context::get().create_buffer(bytes, mtl::Storage::Shared, name);
    }
    if (!readback) {
        std::cerr << "[capture] no readback for the " << name << " (" << bytes << " bytes): the picture is not written\n";
    }
    return readback;
}

bool RendererMtl::debug_copy_selected_display_to_readback(const DisplayTexture& source) {
    if (backbuffer_capture_path_.empty() || !source.texture || source.width == 0u || source.height == 0u) {
        return false;
    }
    const mtl::Texture& texture = *source.texture;
    const bool ten_bit = texture.format == mtl::Format::Rgb10a2;
    // The picture's rows (a handed-over scene target is taller); the formats the display pictures have.
    if ((!ten_bit && texture.format != mtl::Format::Rgba8) || texture.width < source.width || texture.height < source.height) {
        return false;
    }
    std::shared_ptr<mtl::Buffer> readback =
        capture_buffer(static_cast<std::uint64_t>(source.width) * source.height * 4u, "display picture capture");
    if (!readback) {
        return false;
    }
    @autoreleasepool {
        copy_texture_out(commands_of(commands_), texture_of(texture), buffer_of(readback), source.width, source.height);
    }
    captures_.recorded({std::move(readback), 0u, backbuffer_capture_path_ + ".display.ppm", source.width, source.height,
                        source.width * 4u, ten_bit ? Captures::Form::TenBit : Captures::Form::Rgba8});
    return true;
}

void RendererMtl::debug_log_backbuffer_readback() {
    captures_.finished(completed_fence_value(), [](Captures::Capture& capture) {
        if (capture.screenshot) {
            screenshot::deliver(capture.width, capture.height, reinterpret_cast<const std::uint8_t*>(capture.readback->mapped),
                                capture.pitch);
            return;
        }
        write_capture_rows(std::move(capture.path), reinterpret_cast<const std::uint8_t*>(capture.readback->mapped),
                           capture.width, capture.height, capture.pitch, capture.form);
    });
}

// ---- the temporal scene ----

bool RendererMtl::temporal_mode() const {
    if (display_ != nullptr) {
        return false;  // a display's picture has no history (svc.display)
    }
    const unsigned upscaler = get_render_config().upscaler;
    return (upscaler == kUpscalerSgsr2 && sgsr2_available()) ||
           (upscaler == kUpscalerMetalFx && mtl::Context::get().caps().metalfx_temporal);
}

// SGSR 2 reads no reactive mask, nor MetalFX before macOS 14.4 and iOS 17.4 (reads_reactive): the scene writes none.
bool RendererMtl::motion_pass_only() const {
    const unsigned upscaler = get_render_config().upscaler;
    if (upscaler == kUpscalerSgsr2) {
        return true;
    }
    return upscaler == kUpscalerMetalFx && temporal_ && temporal_kind_ == kUpscalerMetalFx && !temporal_->reads_reactive();
}

bool RendererMtl::denoiser_takes_light() const { return rt::rt_active() && rt_denoiser_ahead(); }

bool RendererMtl::rt_denoiser_ahead() const {
    const RenderConfig cfg = get_render_config();
    rt::DenoiserCaps caps;
    caps.api = rt::DenoiserApi::Metal;
    caps.metalfx_denoised = rt::metalfx_denoised_scaler_available() && !denoised_refused_;
    caps.player_chose_metalfx = cfg.upscaler == kUpscalerMetalFx;
    caps.choice = static_cast<std::uint8_t>(cfg.ray_tracing_denoiser);
    return rt::select_denoiser_tier(rt_caps(), caps) == rt::DenoiserTier::MetalFxDenoised;
}

const char* RendererMtl::rt_denoiser_refusal() const {
    const RenderConfig cfg = get_render_config();
    if (!rt::rt_active() || cfg.upscaler != kUpscalerMetalFx || !cfg.ray_tracing_denoiser_allows_rr()) {
        return nullptr;
    }
    if (!rt::metalfx_denoised_scaler_available()) {
        return "this system or this GPU has none (macOS 26, iOS 26)";
    }
    if (denoised_refused_) {
        return "it takes no picture of these sizes";
    }
    if (temporal_pending_.valid()) {
        return "it is being made";
    }
    return temporal_ && temporal_->denoiser() != nullptr ? nullptr : "MetalFX upscaling is not running yet";
}

void RendererMtl::prepare_temporal_upscaler() {
    const auto made_by_now = [](const std::future<std::unique_ptr<mtl::TemporalUpscaler>>& made) {
        return made.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    };
    std::erase_if(temporal_dropped_, made_by_now);
    const auto drop_pending = [this] {
        if (temporal_pending_.valid()) {
            temporal_dropped_.push_back(std::move(temporal_pending_));
        }
    };
    // The scaler's largest render size: the scene targets' (dynamic resolution's steps are within it).
    const FrameMap render_map = scene_extent_;
    const FrameMap output_map = upscale_output_;
    if (!temporal_mode() || output_map.empty() || render_map.width > output_map.width) {
        // Frames in flight may still read the old upscaler: it goes with this frame's slot.
        if (temporal_) {
            retire_ring_.retire(frame_slot_, std::move(temporal_));
        }
        drop_pending();
        temporal_denoises_ = false;
        temporal_render_w_ = temporal_render_h_ = 0u;
        temporal_output_w_ = temporal_output_h_ = 0u;
        temporal_history_valid_ = false;
        return;
    }
    const unsigned rw = render_map.width;
    const unsigned rh = render_map.height;
    const unsigned ow = output_map.width;
    const unsigned oh = output_map.height;
    const RenderConfig cfg = get_render_config();
    const unsigned kind = cfg.upscaler;
    const unsigned quality = std::min(cfg.temporal_quality, 5u);
    // A failed creation is not retried until its sizes or mode change.
    const bool same_sizes = rw == temporal_render_w_ && rh == temporal_render_h_ && ow == temporal_output_w_ && oh == temporal_output_h_;
    if (!same_sizes) {
        denoised_refused_ = false;
    }
    const bool denoises = denoiser_takes_light();
    // The scene's own format: a denoiser that takes light has it in half floats (apply_window_size, before this).
    const mtl::Format color = light_scene_ ? draw_layout_.wide_color : draw_layout_.scene_color;
    if (same_sizes && kind == temporal_kind_ && denoises == temporal_denoises_ && color == temporal_color_) {
        if (temporal_pending_.valid() && made_by_now(temporal_pending_)) {
            std::unique_ptr<mtl::TemporalUpscaler> made = temporal_pending_.get();
            denoised_refused_ = made == nullptr;  // the next frame's denoiser_takes_light: the plain scaler goes on alone
            if (made) {
                made->take_plain(std::move(temporal_));
                temporal_ = std::move(made);
                std::cout << "[Renderer] " << temporal_->name() << " " << rw << "x" << rh << " -> " << ow << "x" << oh << "\n";
            }
        }
        return;
    }
    drop_pending();
    if (temporal_) {
        retire_ring_.retire(frame_slot_, std::move(temporal_));
    }
    temporal_history_valid_ = false;
    temporal_render_w_ = rw;
    temporal_render_h_ = rh;
    temporal_output_w_ = ow;
    temporal_output_h_ = oh;
    temporal_kind_ = kind;
    temporal_quality_ = quality;
    temporal_denoises_ = denoises;
    temporal_color_ = color;
    temporal_ = kind == kUpscalerSgsr2
        ? mtl::create_sgsr2_upscaler(rw, rh, ow, oh, draw_layout_.scene_color)
        : mtl::create_metalfx_upscaler(rw, rh, ow, oh, color, draw_layout_.scene_color);
    if (temporal_) {
        std::cout << "[Renderer] " << temporal_->name() << " " << rw << "x" << rh << " -> " << ow << "x" << oh
                  << " reactive=" << (temporal_->reads_reactive() ? 1 : 0) << "\n";
    }
    if (denoises) {
        temporal_pending_ = std::async(std::launch::async, [rw, rh, ow, oh] { return mtl::create_metalfx_denoised_upscaler(rw, rh, ow, oh); });
    }
}

void RendererMtl::report_upscaler() {
    const RenderConfig cfg = get_render_config();
    const bool sized = !upscale_output_.empty();
    upscaler_report_.frame(cfg.upscaler, temporal_mode() ? cfg.upscaler : 0u, temporal_ != nullptr, false || !sized,
                           !sized || scene_extent_.width <= upscale_output_.width);
    if (!rt::rt_active()) {
        scene_denoised_ = false;
        upscaler_report_.denoiser(TracedDenoiser::None, TracedDenoiser::None, UpscalerReason::None);
        return;
    }
    const bool refused = rt_denoiser_refusal() != nullptr;
    const TracedDenoiser wanted = refused || denoiser_takes_light() ? TracedDenoiser::MetalFx : TracedDenoiser::Own;
    const bool seen = upscaler_status().state == UpscalerState::Running;
    const TracedDenoiser ran = !seen && !refused ? TracedDenoiser::None : scene_denoised_ ? TracedDenoiser::MetalFx : TracedDenoiser::Own;
    upscaler_report_.denoiser(ran, wanted, temporal_pending_.valid() ? UpscalerReason::BeingMade
                                           : denoised_refused_       ? UpscalerReason::NotMade
                                           : refused                 ? UpscalerReason::NotHere
                                                                     : UpscalerReason::None);
}

bool RendererMtl::scene_temporal_begin(float& jitter_x, float& jitter_y) {
    jitter_x = 0.0f;
    jitter_y = 0.0f;
    scene_temporal_ = false;
    scene_motion_ = false;
    const unsigned rw = live_map_->width;
    const unsigned ow = temporal_output_w_;
    // The upscaler is replaced only by begin_frame (prepare_temporal_upscaler).
    if (!temporal_ || !temporal_mode() || output_scene_active_ || target_pass_active_ ||
        live_extent_->width != temporal_render_w_ || live_extent_->height != temporal_render_h_ || rw > temporal_render_w_ ||
        live_map_->height > temporal_render_h_) {
        temporal_history_valid_ = false;
        return false;
    }
    const unsigned phases = std::max(temporal_->jitter_phase_count(rw, ow), 1u);
    temporal_->jitter_offset(temporal_frame_ % phases, phases, jitter_x, jitter_y);
    scene_jitter_index_ = static_cast<unsigned>(temporal_frame_ % phases);
    scene_jitter_phases_ = phases;
    ++temporal_frame_;
    scene_jitter_[0] = jitter_x;
    scene_jitter_[1] = jitter_y;
    scene_temporal_ = true;
    scene_motion_ = true;
    return true;
}

// Once a frame, after the slot's retired textures are freed: the temporal, output and wide targets are handed back
// after kIdleSteps game steps unused (idle_clock.h), behind the fence of the slot's frame.
void RendererMtl::trim_idle_effect_targets() {
    if (capture_target_ && idle_since(capture_used_step_)) {
        retire(std::move(capture_target_));
    }
    if (upscaled_ && idle_since(upscaled_used_step_)) {
        retire(std::move(upscaled_));
    }
    if (motion_.motion && !layer_window_ && idle_since(motion_used_step_)) {
        retire(std::move(motion_.motion));
        retire(std::move(motion_.reactive));
        retire(std::move(motion_.layer_color));
        retire(std::move(motion_.layer_trans));
        reactive_scene_ = false;
        motion_.map = FrameMap{};
        retire_vis_targets();
    }
    // The tracer stopped: its visibility targets go (a scene draws none until it runs again).
    if (motion_.vis && !rt::rt_active() && !rt::rt_warming() && !vis_scene_) {
        retire_vis_targets();
    }
    // The output set and the wide set are the live scene target while a swap holds them; between scenes they are idle
    // sets of their own.
    if (alt_scene_.color && !output_scene_active_ && !live_->wide && idle_since(output_scene_used_step_)) {
        destroy_scene_set(alt_scene_);
        alt_scene_map_ = alt_scene_extent_ = FrameMap{};
    }
    if (wide_scene_.color && !live_->wide && !output_scene_active_ && !target_pass_active_ &&
        idle_since(wide_scene_used_step_)) {
        destroy_scene_set(wide_scene_);
    }
}

bool RendererMtl::ensure_motion_targets() {
    motion_used_step_ = idle_clock();
    const bool traced = rt::rt_active();  // the tracer's pass adds to the reactive mask (rt_reactive_begin)
    if (motion_.motion && motion_.map == *live_extent_ && (!traced || (motion_.reactive->use & mtl::kUseWrite) != 0u)) {
        return true;
    }
    retire(std::move(motion_.motion));
    retire(std::move(motion_.reactive));
    retire(std::move(motion_.layer_color));
    retire(std::move(motion_.layer_trans));
    layer_window_ = false;
    reactive_scene_ = false;
    motion_.map = FrameMap{};
    mtl::Context& context = mtl::Context::get();
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    const std::uint32_t use = mtl::kUseTarget | mtl::kUseSample;
    gpu::TextureRef motion = context.create_texture(width, height, 1u, draw_layout_.motion, use, mtl::Storage::Private, "motion vectors");
    gpu::TextureRef reactive = context.create_texture(width, height, 1u, draw_layout_.reactive, use | (traced ? mtl::kUseWrite : 0u),
                                                      mtl::Storage::Private, "reactive mask");
    if (!motion || !reactive) {
        std::cerr << "[Renderer] motion targets " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    // The effects layer's two targets, at the scene target's size; without them the scene runs as before
    // (begin_layer_window does nothing).
    gpu::TextureRef layer_color, layer_trans;
    if (draw_layout_.layer_targets) {
        layer_color = context.create_texture(width, height, 1u, draw_layout_.layer, use, mtl::Storage::Private, "effects layer colour");
        layer_trans = context.create_texture(width, height, 1u, draw_layout_.layer, use, mtl::Storage::Private,
                                             "effects layer transmittance");
        if (!layer_color || !layer_trans) {
            std::cerr << "[Renderer] effects layer targets " << width << 'x' << height << " allocation failed\n";
            layer_color.reset();
            layer_trans.reset();
        }
    }
    motion_.motion = std::move(motion);
    motion_.reactive = std::move(reactive);
    motion_.layer_color = std::move(layer_color);
    motion_.layer_trans = std::move(layer_trans);
    motion_.map = *live_extent_;
    // The layer targets start as an empty layer (nothing added, everything let through), as clear_layer_targets leaves
    // them, so a read before the first layer window sees that; the others start at zero.
    end_scene_pass("ensure_motion_targets");
    {
        const mtl::Texture* const targets[2] = {motion_.motion.get(), motion_.reactive.get()};
        const float zero[2][4] = {};
        clear_textures(targets, zero, 2u);
    }
    if (motion_.layer_color) {
        clear_layer_targets();
    }
    return true;
}

bool RendererMtl::begin_motion_scene() {
    const bool cleared = std::exchange(motion_cleared_, false);
    reactive_scene_ = false;
    layer_window_ = false;
    vis_scene_ = false;
    water_vis_drawn_ = false;
    // The tracer reads the raster's visibility buffer, drawn in the motion pass: while it runs the scene has one, with a
    // temporal upscaler or without (the motion target then drawn for the tracer alone).
    const bool vis = rt::rt_active() && live_->samples <= 1u;
    if (rt::rt_warming() && live_->samples <= 1u) {
        // The tracer starts soon: what its first frame draws into is made in the frames before, one part a frame.
        const bool motion_made = motion_.motion && motion_.map == *live_extent_;
        if (ensure_motion_targets() && motion_made) {
            (void)ensure_vis_targets();
        }
    }
    if ((!scene_motion_ && !vis) || !ensure_motion_targets()) {
        return false;
    }
    if (!cleared) {
        clear_motion_targets();
    }
    reactive_scene_ = !motion_pass_only();
    if (vis && ensure_vis_targets()) {
        end_scene_pass("begin_motion_scene");
        clear_vis_word(*motion_.vis);
        vis_scene_ = true;
    }
    return true;
}

bool RendererMtl::ensure_vis_targets() {
    if (motion_.vis && motion_.water_vis && motion_.water_depth && motion_.vis_map == *live_extent_) {
        return true;
    }
    retire_vis_targets();
    mtl::Context& context = mtl::Context::get();
    const std::uint32_t width = live_->color->width;
    const std::uint32_t height = live_->color->height;
    const std::uint32_t use = mtl::kUseTarget | mtl::kUseSample;
    gpu::TextureRef vis = context.create_texture(width, height, 1u, draw_layout_.vis, use, mtl::Storage::Private, "visibility buffer");
    gpu::TextureRef water_vis = context.create_texture(width, height, 1u, draw_layout_.vis, use, mtl::Storage::Private,
                                                       "visibility buffer: the clear layer's first interface");
    gpu::TextureRef water_depth = context.create_texture(width, height, 1u, draw_layout_.water_depth, mtl::kUseTarget,
                                                         mtl::Storage::Private, "visibility buffer: the first interface's depth");
    if (!vis || !water_vis || !water_depth) {
        std::cerr << "[Renderer] visibility targets " << width << 'x' << height << " allocation failed\n";
        return false;
    }
    motion_.vis = std::move(vis);
    motion_.water_vis = std::move(water_vis);
    motion_.water_depth = std::move(water_depth);
    motion_.vis_map = *live_extent_;
    return true;
}

void RendererMtl::retire_vis_targets() {
    retire(std::move(motion_.vis));
    retire(std::move(motion_.water_vis));
    retire(std::move(motion_.water_depth));
    motion_.vis_map = FrameMap{};
    vis_scene_ = false;
    water_vis_drawn_ = false;
}

// (0, kVisNoPrimitive): an integer target's clear colour is its value (a double holds 2^32 - 1 exactly).
void RendererMtl::clear_vis_word(const mtl::Texture& target) {
    @autoreleasepool {
        MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        descriptor.colorAttachments[0].texture = texture_of(target);
        descriptor.colorAttachments[0].loadAction = MTLLoadActionClear;
        descriptor.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 4294967295.0, 0.0, 0.0);
        descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> const pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        pass.label = @"visibility clear";
        [pass endEncoding];
    }
}

bool RendererMtl::rt_water_vis_begin() {
    if (!vis_scene_ || !motion_.water_vis || !motion_.water_depth) {
        return false;
    }
    end_scene_pass("rt_water_vis_begin");
    clear_vis_word(*motion_.water_vis);
    // Reversed depth: 0 the farthest.
    @autoreleasepool {
        MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
        descriptor.depthAttachment.texture = texture_of(*motion_.water_depth);
        descriptor.depthAttachment.loadAction = MTLLoadActionClear;
        descriptor.depthAttachment.clearDepth = 0.0;
        descriptor.depthAttachment.storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> const pass = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
        pass.label = @"visibility first interface depth clear";
        [pass endEncoding];
    }
    water_vis_drawn_ = true;
    return true;
}

void RendererMtl::rt_water_vis_end() {
    end_scene_pass("rt_water_vis_end");  // the scene's pass begins again at the next draw
}

bool RendererMtl::rt_vis_begin(rt::TextureView& vis, rt::TextureView& water_vis) {
    vis = {};
    water_vis = {};
    if (!vis_scene_ || !motion_.vis) {
        return false;
    }
    end_scene_pass("rt_vis_begin");
    vis = {motion_.vis->texture, 0u};
    if (water_vis_drawn_) {
        water_vis = {motion_.water_vis->texture, 0u};
    }
    return true;
}

// The layer opens when a scene writes the reactive mask and both targets exist: it is cleared (nothing added,
// everything let through) and the scene's blended draws that never read the scene write it too until the next scene.
void RendererMtl::begin_layer_window() {
    if (!reactive_scene_ || layer_window_ || !motion_.layer_color || !motion_.layer_trans || !draw_layout_.layer_targets) {
        return;
    }
    clear_layer_targets();
    layer_window_ = true;
}

void RendererMtl::clear_layer_targets() {
    end_scene_pass("clear_layer_targets");
    const mtl::Texture* const targets[2] = {motion_.layer_color.get(), motion_.layer_trans.get()};
    const float values[2][4] = {{0.0f, 0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}};
    clear_textures(targets, values, 2u);
}

bool RendererMtl::begin_cleared_motion_scene(std::uint32_t clear_rgba) {
    // scene_temporal_begin's conditions, which the scene's begin tests next.
    if (scene_pass_open_ || target_pass_active_ || output_scene_active_ || !temporal_ || !temporal_mode() ||
        live_extent_->width != temporal_render_w_ || live_extent_->height != temporal_render_h_ ||
        live_map_->width > temporal_render_w_ || live_map_->height > temporal_render_h_ || live_->samples != 1u ||
        !ensure_motion_targets()) {
        return false;
    }
    if (!motion_pass_only()) {
        clear_motion_targets(false);  // the reactive mask, while no pass is open
    }
    const SceneClearValues clear = make_scene_clear_values(clear_rgba);
    begin_scene_pass_with(1u, &clear, false, "begin_cleared_motion_scene");
    motion_cleared_ = true;
    return true;
}

void RendererMtl::clear_motion_targets(bool motion) {
    end_scene_pass();
    // Nothing reads the reactive mask when the scene is one pass (motion_pass_only), and nothing writes it.
    const bool reactive = !motion_pass_only();
    const mtl::Texture* targets[2]{};
    const float zero[2][4] = {};
    unsigned count = 0u;
    if (motion) {
        targets[count++] = motion_.motion.get();
    }
    if (reactive) {
        targets[count++] = motion_.reactive.get();
    }
    if (count != 0u) {
        clear_textures(targets, zero, count);
    }
}

bool RendererMtl::ensure_output_set(const FrameMap& output, bool storage) {
    output_scene_used_step_ = idle_clock();
    if (alt_scene_.color && alt_scene_map_ == output && (alt_scene_storage_ || !storage)) {
        return true;
    }
    if (alt_scene_.color) {
        destroy_scene_set(alt_scene_);
    }
    scene_set_storage_ = storage;
    const bool made = create_scene_set(alt_scene_, output);
    scene_set_storage_ = false;
    if (!made) {
        alt_scene_map_ = alt_scene_extent_ = FrameMap{};
        return false;
    }
    alt_scene_map_ = alt_scene_extent_ = output;
    alt_scene_storage_ = storage;
    return true;
}

bool RendererMtl::ensure_upscaled(const FrameMap& map, bool storage) {
    upscaled_used_step_ = idle_clock();
    const std::uint32_t use = mtl::kUseTarget | mtl::kUseSample | (storage ? mtl::kUseWrite : 0u);
    if (upscaled_ && upscaled_->width == map.width && upscaled_->height == map.height && (upscaled_->use & use) == use) {
        return true;
    }
    retire(std::move(upscaled_));  // frames in flight may still read it
    upscaled_ = mtl::Context::get().create_texture(map.width, map.height, 1u, draw_layout_.scene_color, use, mtl::Storage::Private,
                                                   "upscaled scene");
    return upscaled_ != nullptr;
}

bool RendererMtl::record_temporal_upscale(const mtl::Texture& picture, const FrameMap& output) {
    const rt::LightBack light_back = std::exchange(rt_light_back_, nullptr);
    end_scene_pass();
    const GpuPassScope scope{*this, GpuPass::Upscale};
    // The scene's rectangle within the scaler's render size (dynamic resolution's step: the upscale names the size it
    // reads).
    if (!temporal_ || !motion_.motion || !live_->color || live_extent_->width != temporal_render_w_ ||
        live_extent_->height != temporal_render_h_ || live_map_->width > temporal_render_w_ ||
        live_map_->height > temporal_render_h_ || live_map_->empty() || output.width != temporal_output_w_ ||
        output.height != temporal_output_h_ || live_->wide) {
        temporal_history_valid_ = false;
        return false;
    }
    mtl::TemporalUpscaleInputs in{};
    in.commands = commands_;
    in.color = live_->color.get();
    in.depth = live_->depth.get();
    in.motion = motion_.motion.get();
    in.reactive = motion_.reactive.get();
    in.output = &picture;
    in.camera_near = scene_lens_[0];
    in.camera_far = scene_lens_[1];
    in.fov_y = scene_lens_[2];
    in.view = scene_view_;
    in.view_known = scene_view_known_;
    in.render_width = live_map_->width;
    in.render_height = live_map_->height;
    in.output_width = output.width;
    in.output_height = output.height;
    in.jitter_x = scene_jitter_[0];
    in.jitter_y = scene_jitter_[1];
    // The time since the last upscale, as measured.
    const std::int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    in.frame_ms = temporal_last_upscale_us_ != 0 ? static_cast<float>(now_us - temporal_last_upscale_us_) * 0.001f : 0.0f;
    temporal_last_upscale_us_ = now_us;
    in.reset = !temporal_history_valid_;
    bool recorded = temporal_->evaluate(in);
    if (recorded && light_back) {
        // The denoiser gave light: shown in the upscaler's picture, where the rest of the frame goes on.
        rt::ScenePicture scene{};
        scene.picture = {picture.texture, 0u};
        scene.width = scene.image_width = scene.output_width = output.width;
        scene.height = scene.image_height = scene.output_height = output.height;
        const RtCommands commands = rt_commands_begin();
        recorded = light_back(commands.commands, commands.descriptors, scene);
    }
    reset_draw_bindings();
    temporal_history_valid_ = recorded;
    scene_denoised_ = recorded && light_back;
    upscaler_report_.scene(recorded, in.render_height, in.output_height);
    return recorded;
}

void RendererMtl::begin_screenshot_frame() {
    if (!output_scene_active_) {
        use_shot_set(false);
    }
    shot_output_ = {};
    shot_due_ = screenshot::frame_begins();
    if (!shot_due_) {
        return;
    }
    const screenshot::Size size = screenshot::compose_size({content_output_.width, content_output_.height},
                                                           {upscale_output_.width, upscale_output_.height});
    if (content_output_.empty() || size.width == 0u) {
        return;
    }
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (mtl::Context::get().device_memory_budget(usage, budget) && budget != 0u) {
        if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
            budget = asked;
        }
        if (usage + std::uint64_t{size.width} * size.height * screenshot::kBytesPerPixel > budget) {
            std::cerr << "[screenshot] no video memory for " << size.width << "x" << size.height << ": the window's size\n";
            return;
        }
    }
    shot_output_ = FrameMap(size.width, size.height);
}

void RendererMtl::use_shot_set(bool use) {
    if (use == shot_set_in_) {
        return;
    }
    std::swap(alt_scene_, shot_scene_);
    std::swap(alt_scene_map_, shot_scene_map_);
    std::swap(alt_scene_extent_, shot_scene_extent_);
    std::swap(alt_scene_storage_, shot_scene_storage_);
    shot_set_in_ = use;
    if (!use && shot_scene_.color) {
        destroy_scene_set(shot_scene_);
        shot_scene_map_ = shot_scene_extent_ = FrameMap{};
    }
}

bool RendererMtl::begin_output_scene(bool resolve_msaa_only) {
    const RenderConfig cfg = get_render_config();
    // The 2D layer's size (hud_extent) in the output's place; a screenshot and Nebula's menus keep the output's own.
    const auto layer = [&](const FrameMap& full_size) {
        // A display's 2-D layer is at the display's own size (svc.display).
        if (!shot_output_.empty() || sharp_2d_requested() || display_ != nullptr) return full_size;
        const Extent made = hud_extent(cfg, {full_size.width, full_size.height},
                                       upscale_output_.empty() ? Extent{full_size.width, full_size.height}
                                                               : Extent{upscale_output_.width, upscale_output_.height});
        return FrameMap(made.first, made.second);
    };
    if (resolve_msaa_only) {
        const FrameMap output = shot_output_.empty() ? layer(output_frame_for_window()) : shot_output_;
        if (output_scene_active_ || scene_temporal_ || live_->samples <= 1u || output != *live_map_) {
            return false;
        }
        return enter_output_scene(output);
    }
    const bool temporal = scene_temporal_;
    scene_temporal_ = false;
    if (output_scene_active_) {
        return false;
    }
    FrameMap output = !shot_output_.empty() ? shot_output_
                                             : layer(content_output_.empty() ? output_frame_for_window() : content_output_);
    if (!shot_output_.empty() && (temporal || output != *live_map_ || *live_map_ != *live_extent_)) {
        use_shot_set(true);
        if (!ensure_output_set(output, false)) {
            std::cerr << "[screenshot] no target of " << output.width << "x" << output.height << ": the window's size\n";
            use_shot_set(false);
            shot_output_ = {};
            output = layer(content_output_);
        }
    }
    if (output.empty()) {
        temporal_history_valid_ = temporal_history_valid_ && !temporal;
        return false;
    }
    const FrameMap target = upscale_output_.empty() ? output : upscale_output_;
    if (temporal) {
        // The upscaler makes the internal resolution: in the output set itself where the two are one size, else in a picture
        // of its own, which is fitted to the output before the 2D layer.
        const FrameMap made(temporal_output_w_, temporal_output_h_);
        const bool storage = temporal_ && temporal_->writes_output();
        if (!made.empty() && made.width >= live_map_->width) {
            if (made == output) {  // as every frame's
                if (ensure_output_set(output, storage) && record_temporal_upscale(*alt_scene_.color, made)) {
                    swap_scene_sets();
                    bind_scene();
                    clear_scene(0u, false, true);
                    return true;
                }
            } else if (ensure_upscaled(made, storage) && record_temporal_upscale(*upscaled_, made) &&
                       enter_output_scene(output, OutputPicture::Upscaled)) {
                return true;
            }
        }
        temporal_history_valid_ = false;
    }
    // Nebula's screens with small text are drawn at the window's resolution whatever the HUD's. Dynamic resolution's
    // rectangle: the rest of the frame (post AA's result, the 2D layer, the display picture) at the output's size,
    // whatever the step (the HUD never follows it).
    const bool rectangle = *live_map_ != *live_extent_;
    const SceneExtents sizes{{target.width, target.height}, {live_map_->width, live_map_->height}};
    const bool full = temporal || rectangle || render_hud_at_output(cfg, {output.width, output.height}, sizes) || sharp_2d_requested() ||
                      ((!shot_output_.empty() || display_ != nullptr) && output != *live_map_);  // a screenshot's or a display's size
    if (!full || (!temporal && !rectangle && output == *live_map_)) {
        return false;
    }
    // A scene larger than the output is averaged down, and a spatial upscaler makes the internal resolution first.
    const bool finished = !rectangle && (output.width < live_map_->width || output.height < live_map_->height ||
                                         (cfg.upscaler != 0u && target != (shot_output_.empty() ? output : content_output_)));
    return enter_output_scene(output, finished ? OutputPicture::Finished : OutputPicture::Converted);
}

// The output scene target takes the scene target's place, its pass opening cleared (colour, depth to the far plane,
// stencil) with the whole scene target resampled into it as the first draw, with the display copy's identity settings
// (no filter, gamma 1.0, alpha kept; record_conversion_blit's shaders and constants). The resampled picture stays in
// tile memory for the 2D layer, where a copy pass of its own stored it and the scene pass loaded it.
bool RendererMtl::enter_output_scene(const FrameMap& output, OutputPicture from) {
    if (!ensure_output_set(output, false)) {
        return false;
    }
    const FramePassGeometry sampling = frame_pass_geometry(output.width, output.height, *live_map_);
    const bool display_filter = sampling.step_x == 1.0f && sampling.step_y == 1.0f;
    // The drawn part (dynamic resolution's rectangle) bounds every sample.
    const FrameMap part = scene_part();
    const SceneConversionShaderConstants constants =
        make_scene_conversion_constants(kCopyLayoutDisplay, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
                                        static_cast<float>(part.width), static_cast<float>(part.height));
    // The scene's samples end here: their resolve is sampled and the output target takes the set's place for the rest
    // of the frame. Where the list writes the colour whole first, the pass resolves them without storing them (P-006):
    // on a tiled GPU they never leave tile memory.
    samples_end_ = live_->samples > 1u && scene_color_fresh_ && !samples_kept_;
    end_scene_pass("enter_output_scene");
    samples_end_ = false;
    mtl::PostProcessor::FinishStep step{};
    const Extent shown{output.width, output.height};
    if (from == OutputPicture::Upscaled) {
        // It is the internal resolution already: nothing is left to enlarge to it.
        const Extent made{upscaled_->width, upscaled_->height};
        step = post_.prepare_finish(commands_, *upscaled_, made, made, shown);
        if (step.pipeline == nullptr) {
            return false;
        }
    } else if (from == OutputPicture::Finished) {
        step = post_.prepare_finish(commands_, *live_->color, {live_map_->width, live_map_->height},
                                    {upscale_output_.width, upscale_output_.height}, shown);
    }
    swap_scene_sets();
    bind_scene();
    const SceneClearValues clear = make_scene_clear_values(0x000000FFu);
    begin_scene_pass(&clear, "enter_output_scene");
    if (step.pipeline != nullptr) {
        post_.finish_scene(pass_, step);
    } else {
        utility_draw(pass_,
                     scene_pass_pipeline(display_filter ? mtl::UtilityShader::DisplayFilterPs : mtl::UtilityShader::SceneConversionPs,
                                         static_cast<std::uint8_t>(kWriteAll)),
                     DepthUse::None, pass_width_, pass_height_,
                     gpu::rect(0, 0, static_cast<std::int32_t>(pass_width_), static_cast<std::int32_t>(pass_height_)), &constants,
                     sizeof(constants), alt_scene_.color->texture);
    }
    reset_draw_bindings();
    bind_scene();
    return true;
}

void RendererMtl::end_output_scene() {
    if (!output_scene_active_) {
        return;
    }
    swap_scene_sets();
    use_shot_set(false);
    bind_scene();
}

bool RendererMtl::interpolation_mode() const {
    const RenderConfig cfg = get_render_config();
    const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, display_refresh_hz_);
    if (temporal_mode() && temporal_interp_hold_.held()) {
        return false;
    }
    return interpolated_frames_per_game_frame(rate) != 0u;
}

void RendererMtl::suspend_temporal_interpolation(double ms_per_frame) {
    if (temporal_interp_hold_.held()) {
        return;
    }
    temporal_interp_hold_.hold(galaxy::qpc_to_ns(galaxy::qpc_now()));
    temporal_interp_key_ = temporal_interp_key();
    std::cerr << "[interp] temporal upscaling of generated frames off: " << ms_per_frame
              << " ms GPU per presented frame; tried again in " << temporal_interp_hold_.wait_ns() / 1000000000 << " s\n";
}

RendererMtl::TemporalInterpKey RendererMtl::temporal_interp_key() const {
    const RenderConfig cfg = get_render_config();
    TemporalInterpKey key{};
    key.upscaler = cfg.upscaler;
    key.quality = cfg.temporal_quality;
    key.scene_map = scene_extent_;  // the render scene target's size (a dynamic resolution step is not a new key)
    key.output_map = upscale_output_;
    key.max_fps = presented_max_fps(cfg);
    key.vsync = cfg.vsync_interval;
    key.refresh_hz = display_refresh_hz_;
    return key;
}

}  // namespace galaxy::render
