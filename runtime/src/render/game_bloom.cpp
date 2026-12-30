// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// GameBloom: the game's bloom at the internal resolution (game_bloom.h).
#include "galaxy/render/game_bloom.h"
#include "barriers_d3d12.h"

#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/renderer_d3d12.h"
#include "render/core/utility_pipeline_d3d12.h"
#include "galaxy/render/idle_clock.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <utility>

#include "bloom_blur_cs.h"
#include "bloom_box_cs.h"
#include "bloom_composite_add_ps.h"
#include "bloom_composite_ps.h"
#include "bloom_composite_vs.h"
#include "bloom_down_cs.h"

namespace galaxy::render {
namespace {

using Constants = GameBloom::Constants;
static_assert(sizeof(Constants) == 64u);

constexpr DXGI_FORMAT kWorkFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
// The use the chain's textures are read in (its compute passes and the composite).
constexpr gpu::Use kRead = gpu::Use::ShaderRead;

D3D12_SHADER_BYTECODE code(const void* bytes, std::size_t size) {
    return {bytes, size};
}

}  // namespace

bool GameBloom::initialize(ID3D12Device* device) {
    shutdown();
    device_ = device;
    if (device_ == nullptr) {
        return false;
    }
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 3;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = 3;
    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = sizeof(Constants) / 4u;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    for (unsigned i = 1; i < 3u; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[i].DescriptorTable.NumDescriptorRanges = 1;
        params[i].DescriptorTable.pDescriptorRanges = &ranges[i - 1u];
        params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 3;
    rsd.pParameters = params;
    rsd.NumStaticSamplers = 1;
    rsd.pStaticSamplers = &sampler;
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                            IID_PPV_ARGS(&root_signature_)))) {
        std::cerr << "[bloom] root signature failed\n";
        return false;
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
    cd.pRootSignature = root_signature_.Get();
    const struct {
        Microsoft::WRL::ComPtr<ID3D12PipelineState>* pipeline;
        D3D12_SHADER_BYTECODE shader;
    } passes[] = {
        {&down_, code(g_bloom_down_cs, sizeof(g_bloom_down_cs))},
        {&box_, code(g_bloom_box_cs, sizeof(g_bloom_box_cs))},
        {&blur_, code(g_bloom_blur_cs, sizeof(g_bloom_blur_cs))},
    };
    for (const auto& pass : passes) {
        cd.CS = pass.shader;
        if (FAILED(core::utility_pipeline(device_, cd, &*pass.pipeline))) {
            std::cerr << "[bloom] compute pipeline failed\n";
            return false;
        }
    }
    ready_ = true;
    return true;
}

void GameBloom::shutdown() noexcept {
    ready_ = false;
    kept_ = false;
    glow_given_ = false;
    composite_failed_ = 0u;
    composite_add_failed_ = 0u;
    down_.Reset();
    box_.Reset();
    blur_.Reset();
    for (auto& pipeline : composite_) pipeline.Reset();
    for (auto& pipeline : composite_add_) pipeline.Reset();
    root_signature_.Reset();
    for (Target* target : {&keep_, &glow_, &lit_, &work_, &box_tmp_, &mask_, &level1_, &level2_in_, &level2_}) {
        *target = {};
    }
    for (Target& target : blur_h_) target = {};
    for (Target& target : blur2_h_) target = {};
    retired_.clear();
    device_ = nullptr;
}

// Overwrite composite (MSAA fallback) or additive composite (R8.6: adds only bloom in place, RGB mask).
ID3D12PipelineState* GameBloom::composite_pipeline(unsigned samples, bool hdr, bool additive) {
    const unsigned index =
        std::min(static_cast<unsigned>(std::countr_zero(std::max(samples, 1u))), 3u) + (hdr ? 4u : 0u);
    auto& cache = additive ? composite_add_ : composite_;
    unsigned& failed = additive ? composite_add_failed_ : composite_failed_;
    if (cache[index]) {
        return cache[index].Get();
    }
    if ((failed & (1u << index)) != 0u) {
        return nullptr;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_signature_.Get();
    pd.VS = code(g_bloom_composite_vs, sizeof(g_bloom_composite_vs));
    pd.PS = additive ? code(g_bloom_composite_add_ps, sizeof(g_bloom_composite_add_ps))
                     : code(g_bloom_composite_ps, sizeof(g_bloom_composite_ps));
    D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
    if (additive) {
        blend.BlendEnable = TRUE;
        blend.SrcBlend = D3D12_BLEND_ONE;
        blend.DestBlend = D3D12_BLEND_ONE;
        blend.BlendOp = D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
        blend.DestBlendAlpha = D3D12_BLEND_ONE;
        blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    } else {
        blend.BlendEnable = FALSE;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    }
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = hdr ? kSceneHdrColorFormat : kSceneColorFormat;
    pd.SampleDesc.Count = 1u << (index & 3u);
    if (FAILED(core::utility_pipeline(device_, pd, &cache[index]))) {
        std::cerr << "[bloom] composite" << (additive ? " add" : "") << " pipeline failed for "
                  << (1u << (index & 3u)) << " samples\n";
        failed |= 1u << index;
        return nullptr;
    }
    return cache[index].Get();
}

void GameBloom::prepare_pipelines(unsigned max_samples) {
    for (const bool additive : {false, true}) {
        for (const bool hdr : {false, true}) {
            for (unsigned samples = 1u; samples <= std::min(max_samples, 8u); samples *= 2u) {
                (void)composite_pipeline(samples, hdr, additive);  // one that fails is not tried again
            }
        }
    }
}

void GameBloom::swap_targets(Targets& other) noexcept {
    std::swap(keep_, other.keep);
    std::swap(glow_, other.glow);
    std::swap(lit_, other.lit);
    std::swap(work_, other.work);
    std::swap(box_tmp_, other.box_tmp);
    std::swap(mask_, other.mask);
    std::swap(blur_h_, other.blur_h);
    std::swap(level1_, other.level1);
    std::swap(level2_in_, other.level2_in);
    std::swap(blur2_h_, other.blur2_h);
    std::swap(level2_, other.level2);
    std::swap(kept_, other.kept);
    std::swap(glow_given_, other.glow_given);
}

bool GameBloom::ensure_target(Target& target, DXGI_FORMAT format, unsigned width, unsigned height, bool unordered,
                              std::uint64_t frame_index, unsigned frames_in_flight, const wchar_t* name) {
    if (target.resource && target.width == width && target.height == height && target.format == format) {
        target.used_step = idle_clock();
        return true;
    }
    if (target.resource) {
        retired_.push_back({std::move(target.resource), frame_index + frames_in_flight});
    }
    target = {};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = width;
    rd.Height = height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = format;
    rd.SampleDesc.Count = 1;
    rd.Flags = unordered ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    const gpu::Use use = unordered ? kRead : gpu::Use::CopyDest;
    if (FAILED(create_texture(device_, &heap, D3D12_HEAP_FLAG_NONE, &rd, use, nullptr,
                                                IID_PPV_ARGS(&target.resource)))) {
        return false;
    }
    target.resource->SetName(name);
    target.width = width;
    target.height = height;
    target.format = format;
    target.use = use;
    target.used_step = idle_clock();
    return true;
}

void GameBloom::transition(ID3D12GraphicsCommandList* list, Target& target, gpu::Use use) {
    if (target.use == use) {
        return;
    }
    BarriersD3D12 uses{list};
    uses.texture(target.resource.Get(), target.use, use);
    uses.issue();
    target.use = use;
}

// The frame's pixels of the scene target, in its own format, into `target` (the normal bloom's kept scene, the simple bloom's
// source), made at the scene target's size (the frame is the part of it drawn in).
bool GameBloom::copy_frame(ID3D12GraphicsCommandList* list, const Inputs& in, Target& target, const wchar_t* name,
                           std::uint64_t frame_index, unsigned frames_in_flight) {
    const DXGI_FORMAT format = in.hdr ? kSceneHdrColorFormat : kSceneColorFormat;
    if (!ensure_target(target, format, in.whole_width(), in.whole_height(), false, frame_index, frames_in_flight, name)) {
        return false;
    }
    // The scene and the copy change in one call each way.
    BarriersD3D12 to_copy{list};
    to_copy.texture(in.scene_target, gpu::Use::ColorWrite, gpu::Use::CopySource);
    to_copy.texture(target.resource.Get(), target.use, gpu::Use::CopyDest);
    to_copy.issue();
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = target.resource.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from = to;
    from.pResource = in.scene_target;
    const D3D12_BOX frame{0u, 0u, 0u, in.frame_width, in.frame_height, 1u};
    list->CopyTextureRegion(&to, 0u, 0u, 0u, &from, &frame);
    BarriersD3D12 back{list};
    back.texture(in.scene_target, gpu::Use::CopySource, gpu::Use::ColorWrite);
    back.texture(target.resource.Get(), gpu::Use::CopyDest, kRead);
    back.issue();
    target.use = kRead;
    return true;
}

void GameBloom::retire(std::uint64_t frame_index) {
    retired_.erase(std::remove_if(retired_.begin(), retired_.end(),
                                  [&](const Retired& r) { return frame_index > r.release_after_frame; }),
                   retired_.end());
}

Microsoft::WRL::ComPtr<ID3D12Resource> GameBloom::take_kept_image(ID3D12GraphicsCommandList* list, const Inputs& in,
                                                                   std::uint64_t frame_index,
                                                                   unsigned frames_in_flight) {
    retire(frame_index);
    frame_ = frame_index;
    const auto take = [&](Target& slot) {
        Microsoft::WRL::ComPtr<ID3D12Resource> image;
        if (slot.resource) {
            const D3D12_RESOURCE_DESC desc = slot.resource->GetDesc();
            if (slot.width == in.whole_width() && slot.height == in.whole_height() &&
                (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0) {
                transition(list, slot, gpu::Use::PixelRead);
                image = std::move(slot.resource);
            } else {
                retired_.push_back({std::move(slot.resource), frame_index + frames_in_flight});
            }
        }
        slot = {};
        return image;
    };
    Microsoft::WRL::ComPtr<ID3D12Resource> image = take(glow_);
    if (!image) {
        return take(keep_);
    }
    // keep_picture takes keep_'s place next: a picture still there may be read by a frame the card has not finished.
    if (keep_.resource) {
        retired_.push_back({std::move(keep_.resource), frame_index + frames_in_flight});
        keep_ = {};
    }
    return image;
}

void GameBloom::keep_picture(Microsoft::WRL::ComPtr<ID3D12Resource> picture, const Inputs& in) {
    keep_.resource = std::move(picture);
    keep_.width = in.whole_width();
    keep_.height = in.whole_height();
    keep_.format = in.hdr ? kSceneHdrColorFormat : kSceneColorFormat;
    keep_.use = gpu::Use::PixelRead;
    keep_.used_step = idle_clock();
    kept_ = true;
}

bool GameBloom::kept_by_trade(const Inputs& in) const {
    if (!kept_ || !keep_.resource || in.scene_target == nullptr || keep_.width != in.whole_width() ||
        keep_.height != in.whole_height()) {
        return false;
    }
    const D3D12_RESOURCE_DESC kept = keep_.resource->GetDesc();
    const D3D12_RESOURCE_DESC scene = in.scene_target->GetDesc();
    return (kept.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0 && kept.Width == scene.Width &&
           kept.Height == scene.Height && kept.Format == scene.Format && kept.Flags == scene.Flags &&
           kept.SampleDesc.Count == 1u;
}

Microsoft::WRL::ComPtr<ID3D12Resource> GameBloom::take_kept_back(ID3D12GraphicsCommandList* list) {
    kept_ = false;
    transition(list, keep_, gpu::Use::PixelRead);
    Microsoft::WRL::ComPtr<ID3D12Resource> image = std::move(keep_.resource);
    keep_ = {};
    return image;
}

void GameBloom::set_aside(Microsoft::WRL::ComPtr<ID3D12Resource> image, const Inputs& in) {
    give_glow(std::move(image), in);
    glow_given_ = false;
    kept_ = false;
}

void GameBloom::give_glow(Microsoft::WRL::ComPtr<ID3D12Resource> glow, const Inputs& in) {
    glow_.resource = std::move(glow);
    glow_.width = in.whole_width();
    glow_.height = in.whole_height();
    glow_.format = in.hdr ? kSceneHdrColorFormat : kSceneColorFormat;
    glow_.use = gpu::Use::PixelRead;
    glow_.used_step = idle_clock();
    glow_given_ = glow_.resource != nullptr;
}

void GameBloom::trim_idle(std::uint64_t frame_index, unsigned frames_in_flight) {
    retire(frame_index);
    const auto trim = [&](Target& target) {
        if (target.resource && idle_since(target.used_step)) {
            retired_.push_back({std::move(target.resource), frame_index + frames_in_flight});
            target = {};
        }
    };
    for (Target* target : {&keep_, &glow_, &lit_, &work_, &box_tmp_, &mask_, &level1_, &level2_in_, &level2_}) {
        trim(*target);
    }
    for (Target& target : blur_h_) trim(target);
    for (Target& target : blur2_h_) trim(target);
}

bool GameBloom::keep(ID3D12GraphicsCommandList* list, const Inputs& in, std::uint64_t frame_index,
                     unsigned frames_in_flight) {
    retire(frame_index);
    kept_ = ready_ && in.scene_target != nullptr && in.frame_width != 0u && in.frame_height != 0u &&
            copy_frame(list, in, keep_, L"bloom kept scene", frame_index, frames_in_flight);
    return kept_;
}

bool GameBloom::keep_resolved(ID3D12GraphicsCommandList* list, const Inputs& in, ID3D12Resource* samples_color,
                              std::uint64_t frame_index, unsigned frames_in_flight) {
    retire(frame_index);
    kept_ = false;
    if (!ready_ || samples_color == nullptr || in.frame_width == 0u || in.frame_height == 0u) {
        return false;
    }
    const D3D12_RESOURCE_DESC samples = samples_color->GetDesc();
    if (samples.Width != in.whole_width() || samples.Height != in.whole_height() ||
        samples.Format != (in.hdr ? kSceneHdrColorFormat : kSceneColorFormat) ||
        !ensure_target(keep_, samples.Format, in.whole_width(), in.whole_height(), false, frame_index, frames_in_flight,
                       L"bloom kept scene")) {
        return false;
    }
    BarriersD3D12 uses{list};
    uses.texture(samples_color, gpu::Use::ColorWrite, gpu::Use::ResolveSource);
    uses.texture(keep_.resource.Get(), keep_.use, gpu::Use::ResolveDest);
    uses.issue();
    list->ResolveSubresource(keep_.resource.Get(), 0u, samples_color, 0u, samples.Format);
    BarriersD3D12 back{list};
    back.texture(samples_color, gpu::Use::ResolveSource, gpu::Use::ColorWrite);
    back.texture(keep_.resource.Get(), gpu::Use::ResolveDest, kRead);
    back.issue();
    keep_.use = kRead;
    kept_ = true;
    return true;
}

bool GameBloom::apply(ID3D12GraphicsCommandList* list, DescriptorRing& ring, const Inputs& in, const Params& p,
                      std::uint64_t frame_index, unsigned frames_in_flight) {
    retire(frame_index);
    const bool normal = p.kind == Kind::Normal;
    const bool kept = std::exchange(kept_, false);
    const bool given = std::exchange(glow_given_, false);
    if (!ready_ || in.scene_target == nullptr || in.frame_width == 0u || in.frame_height == 0u ||
        (normal && !kept && !given)) {
        return false;
    }
    // Additive when the untouched scene is already in place (single-sample normal via glow_ trade, or any simple bloom).
    const bool additive = !normal || given;
    // A traced frame's glow is light on light (game_bloom_shape.h light_glow): the composite reads the scene it writes over.
    const float light = bloom::light_glow(in.traced, normal, in.unclamped);
    const bool added = additive && light == 0.0f;
    ID3D12PipelineState* const composite = composite_pipeline(in.samples, in.hdr, added);
    if (additive && bloom::adds_nothing(p.threshold, normal ? 0u : p.channel, p.tap1, p.intensity, p.strength)) {
        return false;  // untouched scene already in place
    }
    if (!additive && bloom::adds_nothing(p.threshold, 0u, p.tap1, p.intensity, p.strength)) {
        if (composite == nullptr) {
            return false;
        }
        draw_composite(list, ring, in, composite, keep_, keep_, keep_, Constants{});
        return true;
    }
    const bloom::Shape s = bloom::shape_of(in.frame_width, in.frame_height, in.scale);
    // The images at the largest shape of every step the frame may take: a step change makes none again.
    const bloom::Capacity cap = bloom::largest_shape(in.whole_width(), in.whole_height(), kAuthoredLines,
                                                     in.lowest_sixteenths);
    const unsigned blurs1 = normal ? 2u : 1u;
    const bool made = composite != nullptr &&
                      ensure_target(work_, kWorkFormat, cap.w1, cap.h1, true, frame_index, frames_in_flight, L"bloom work") &&
                      ensure_target(box_tmp_, kWorkFormat, cap.w1, cap.h1, true, frame_index, frames_in_flight,
                                    L"bloom box") &&
                      ensure_target(mask_, kWorkFormat, cap.w1, cap.h1, true, frame_index, frames_in_flight, L"bloom mask") &&
                      ensure_target(level1_, kWorkFormat, cap.w1, cap.h1, true, frame_index, frames_in_flight,
                                    L"bloom level 1") &&
                      ensure_target(blur_h_[0], kWorkFormat, cap.w1, cap.h1, true, frame_index, frames_in_flight,
                                    L"bloom level 1 blur") &&
                      (blurs1 <= 1u || ensure_target(blur_h_[1], kWorkFormat, cap.w1, cap.h1, true, frame_index,
                                                     frames_in_flight, L"bloom level 1 blur")) &&
                      (!normal ||
                       (ensure_target(level2_in_, kWorkFormat, cap.w2, cap.h2, true, frame_index, frames_in_flight,
                                      L"bloom level 2 source") &&
                        ensure_target(level2_, kWorkFormat, cap.w2, cap.h2, true, frame_index, frames_in_flight,
                                      L"bloom level 2") &&
                        ensure_target(blur2_h_[0], kWorkFormat, cap.w2, cap.h2, true, frame_index, frames_in_flight,
                                      L"bloom level 2 blur") &&
                        ensure_target(blur2_h_[1], kWorkFormat, cap.w2, cap.h2, true, frame_index, frames_in_flight,
                                      L"bloom level 2 blur") &&
                        ensure_target(blur2_h_[2], kWorkFormat, cap.w2, cap.h2, true, frame_index, frames_in_flight,
                                      L"bloom level 2 blur")));
    if (!made) {
        return false;
    }

    // The Gaussians standing for the rings (game_bloom_shape.h).
    const bloom::Widths widths = bloom::widths_of(normal, s, in.frame_width, in.frame_height, p.ring_x, p.ring_y);
    const float* const sigma1x = widths.x1;
    const float* const sigma1y = widths.y1;
    const float* const sigma2x = widths.x2;
    const float* const sigma2y = widths.y2;

    const UINT increment = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto table = [&](const std::array<ID3D12Resource*, 3>& srvs, const std::array<DXGI_FORMAT, 3>& formats,
                           const std::array<ID3D12Resource*, 3>& uavs) { return this->table(ring, srvs, formats, uavs); };
    const DXGI_FORMAT scene_format = in.hdr ? kSceneHdrColorFormat : kSceneColorFormat;
    const auto dispatch = [&](ID3D12PipelineState* pipeline, const Constants& c, D3D12_GPU_DESCRIPTOR_HANDLE gpu,
                              unsigned width, unsigned height) {
        D3D12_GPU_DESCRIPTOR_HANDLE uavs = gpu;
        uavs.ptr += 3u * static_cast<UINT64>(increment);
        list->SetPipelineState(pipeline);
        list->SetComputeRoot32BitConstants(0, sizeof(Constants) / 4u, &c, 0);
        ring.bind(list);
        list->SetComputeRootDescriptorTable(1, gpu);
        list->SetComputeRootDescriptorTable(2, uavs);
        list->Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u);
    };
    list->SetComputeRootSignature(root_signature_.Get());

    // Selection source: the dedicated glow target (given), or in-place resolved scene (simple or MSAA normal).
    const bool read_scene = !given;
    BarriersD3D12 scene_use{list};
    if (read_scene) {
        scene_use.texture(in.scene_target, gpu::Use::ColorWrite, gpu::Use::ComputeRead);
        scene_use.issue();
    }
    ID3D12Resource* const down_src = given ? glow_.resource.Get() : in.scene_target;
    const DXGI_FORMAT down_fmt = given ? glow_.format : scene_format;
    {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[2] = s.f;
        c.params[0] = bloom::source_ceiling(in.unclamped);
        c.sigma[0] = light;
        c.uv[0] = static_cast<float>(in.frame_width);
        c.uv[1] = static_cast<float>(in.frame_height);
        transition(list, work_, gpu::Use::ComputeWrite);
        dispatch(down_.Get(), c, table({down_src, nullptr, nullptr}, {down_fmt, {}, {}}, {work_.resource.Get(), nullptr, nullptr}),
                 s.w1, s.h1);
        transition(list, work_, kRead);
    }
    if (read_scene) {
        scene_use.undo();
    }
    // The game's 4 x 4 pixel footprint (across, then down with the selection).
    const bool across = s.box > 1.0f;
    if (across) {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[3] = 0u;
        c.params[0] = s.box;
        c.params[1] = -1.0f;
        transition(list, box_tmp_, gpu::Use::ComputeWrite);
        dispatch(box_.Get(), c,
                 table({work_.resource.Get(), nullptr, nullptr}, {kWorkFormat, {}, {}},
                       {box_tmp_.resource.Get(), nullptr, nullptr}),
                 s.w1, s.h1);
        transition(list, box_tmp_, kRead);
    }
    {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[3] = 1u;
        c.params[0] = s.box;
        c.params[1] = light != 0.0f ? -1.0f : bloom::selection_boundary(p.threshold, normal ? 0u : p.channel);  // light: chosen above
        c.params[2] = static_cast<float>(normal ? 0u : std::min(p.channel, 3u));
        transition(list, mask_, gpu::Use::ComputeWrite);
        dispatch(box_.Get(), c,
                 table({(across ? box_tmp_ : work_).resource.Get(), nullptr, nullptr}, {kWorkFormat, {}, {}},
                       {mask_.resource.Get(), nullptr, nullptr}),
                 s.w1, s.h1);
        transition(list, mask_, kRead);
    }
    // Level 1: the rings' Gaussians across, then down, summed at the taps' weight (normal: clamped, as the scene target holds
    // it).
    {
        Constants c{};
        c.size[0] = s.w1;
        c.size[1] = s.h1;
        c.size[2] = blurs1;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = sigma1x[i];
        for (unsigned i = 0; i < blurs1; ++i) transition(list, blur_h_[i], gpu::Use::ComputeWrite);
        dispatch(blur_.Get(), c,
                 table({mask_.resource.Get(), nullptr, nullptr}, {kWorkFormat, {}, {}},
                       {blur_h_[0].resource.Get(), blurs1 > 1u ? blur_h_[1].resource.Get() : nullptr, nullptr}),
                 s.w1, s.h1);
        for (unsigned i = 0; i < blurs1; ++i) transition(list, blur_h_[i], kRead);
        c.size[3] = 1u;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = sigma1y[i];
        c.params[0] = light != 0.0f ? 1.0f / static_cast<float>(blurs1)
                                    : (normal ? bloom::kLevel1Taps : bloom::kSimpleTaps) * std::clamp(p.tap1, 0.0f, 1.0f);
        c.params[1] = normal && !in.unclamped && light == 0.0f ? 1.0f : 0.0f;
        transition(list, level1_, gpu::Use::ComputeWrite);
        dispatch(blur_.Get(), c,
                 table({blur_h_[0].resource.Get(), blurs1 > 1u ? blur_h_[1].resource.Get() : nullptr, nullptr},
                       {kWorkFormat, kWorkFormat, {}}, {level1_.resource.Get(), nullptr, nullptr}),
                 s.w1, s.h1);
        transition(list, level1_, kRead);
    }
    // Level 2 (normal): level 1 in n x n boxes, its three rings' Gaussians.
    if (normal) {
        Constants c{};
        c.size[0] = s.w2;
        c.size[1] = s.h2;
        c.size[2] = s.n;
        c.params[0] = bloom::source_ceiling(in.unclamped || light != 0.0f);
        c.uv[0] = static_cast<float>(s.w1);
        c.uv[1] = static_cast<float>(s.h1);
        transition(list, level2_in_, gpu::Use::ComputeWrite);
        dispatch(down_.Get(), c,
                 table({level1_.resource.Get(), nullptr, nullptr}, {kWorkFormat, {}, {}},
                       {level2_in_.resource.Get(), nullptr, nullptr}),
                 s.w2, s.h2);
        transition(list, level2_in_, kRead);
        c = {};
        c.size[0] = s.w2;
        c.size[1] = s.h2;
        c.size[2] = 3u;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = sigma2x[i];
        for (Target& t : blur2_h_) transition(list, t, gpu::Use::ComputeWrite);
        dispatch(blur_.Get(), c,
                 table({level2_in_.resource.Get(), nullptr, nullptr}, {kWorkFormat, {}, {}},
                       {blur2_h_[0].resource.Get(), blur2_h_[1].resource.Get(), blur2_h_[2].resource.Get()}),
                 s.w2, s.h2);
        for (Target& t : blur2_h_) transition(list, t, kRead);
        c.size[3] = 1u;
        for (unsigned i = 0; i < 3u; ++i) c.sigma[i] = sigma2y[i];
        c.params[0] = light != 0.0f ? 1.0f / 3.0f : bloom::kLevel2Taps * std::clamp(p.tap2, 0.0f, 1.0f);
        c.params[1] = in.unclamped || light != 0.0f ? 0.0f : 1.0f;
        transition(list, level2_, gpu::Use::ComputeWrite);
        dispatch(blur_.Get(), c,
                 table({blur2_h_[0].resource.Get(), blur2_h_[1].resource.Get(), blur2_h_[2].resource.Get()},
                       {kWorkFormat, kWorkFormat, kWorkFormat}, {level2_.resource.Get(), nullptr, nullptr}),
                 s.w2, s.h2);
        transition(list, level2_, kRead);
    }

    // Add bloom directly over the live scene (additive) or write kept scene + bloom (MSAA fallback, light).
    if (additive && !added && !copy_frame(list, in, lit_, L"bloom lit scene", frame_index, frames_in_flight)) {
        return false;
    }
    Constants c{};
    c.params[0] = std::clamp(p.intensity, 0.0f, 1.0f);
    c.params[1] = std::max(p.strength, 0.0f) * bloom::glow_share(in.traced, normal);
    c.params[2] = normal ? 1.0f : 2.0f;
    c.params[3] = light != 0.0f ? 1.0f + light : in.unclamped ? 1.0f : 0.0f;
    const bloom::CompositeUv uv = bloom::composite_uv(s, normal ? cap : bloom::Capacity{cap.w1, cap.h1, cap.w1, cap.h1});
    std::copy(std::begin(uv.uv), std::end(uv.uv), c.uv);
    std::copy(std::begin(uv.limit), std::end(uv.limit), c.sigma);
    draw_composite(list, ring, in, composite, added ? level1_ : additive ? lit_ : keep_, level1_, normal ? level2_ : level1_, c);
    return true;
}

// One descriptor table a pass: three SRVs (t0-t2), three UAVs (u0-u2); unused slots null.
D3D12_GPU_DESCRIPTOR_HANDLE GameBloom::table(DescriptorRing& ring, const std::array<ID3D12Resource*, 3>& srvs,
                                             const std::array<DXGI_FORMAT, 3>& formats,
                                             const std::array<ID3D12Resource*, 3>& uavs) {
    const UINT increment = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const DescriptorRing::Table t = ring.allocate(6u);
    for (unsigned i = 0; i < 6u; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h = t.cpu;
        h.ptr += static_cast<SIZE_T>(i) * increment;
        if (i < 3u) {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = srvs[i] != nullptr ? formats[i] : kWorkFormat;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Texture2D.MipLevels = 1;
            ring.write_view(h, srvs[i], view);
        } else {
            D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
            view.Format = kWorkFormat;
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            ring.write_view(h, uavs[i - 3u], view);
        }
    }
    return t.gpu;
}

// The scene (t0) plus the bloom from the levels (t1, t2) over the frame, into the scene target's render target.
void GameBloom::draw_composite(ID3D12GraphicsCommandList* list, DescriptorRing& ring, const Inputs& in,
                               ID3D12PipelineState* pipeline, const Target& scene, const Target& first,
                               const Target& second, Constants c) {
    const D3D12_GPU_DESCRIPTOR_HANDLE gpu =
        table(ring, {scene.resource.Get(), first.resource.Get(), second.resource.Get()},
              {scene.format, first.format, second.format}, {nullptr, nullptr, nullptr});
    list->SetGraphicsRootSignature(root_signature_.Get());
    list->SetGraphicsRoot32BitConstants(0, sizeof(Constants) / 4u, &c, 0);
    ring.bind(list);
    list->SetGraphicsRootDescriptorTable(1, gpu);
    list->SetPipelineState(pipeline);
    list->OMSetRenderTargets(1, &in.rtv, FALSE, nullptr);
    const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(in.frame_width), static_cast<float>(in.frame_height),
                                  0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(in.frame_width), static_cast<LONG>(in.frame_height)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &scissor);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
}

}  // namespace galaxy::render
