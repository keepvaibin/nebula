// SPDX-License-Identifier: GPL-3.0-only
// The Direct3D 11 renderer (d3d11/renderer_d3d11.h): device, swap chain, frames, present, the draws' replay, samplers and
// tables. The scene target, its passes, copies, pictures and the renderer's parts are renderer_d3d11_scene.cpp.
#include "galaxy/render/present_clock.h"
#include "galaxy/render/d3d11/renderer_d3d11.h"
#include "../dxgi_pacing.h"

#include "galaxy/content_viewport.h"
#include "galaxy/crash_report.h"
#include "galaxy/display_aspect.h"
#include "galaxy/render/device_memory.h"
#include "galaxy/benchmark.h"
#include "galaxy/frame_timeline.h"
#include "galaxy/launch_args.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/host_window_win32.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/texture_store.h"

#include "sm50/utility_shaders_dxbc.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace galaxy::render {

namespace {

bool trace_present_stats_enabled() {
    return ::galaxy::diagnosing(::galaxy::kDiagnosePresentStats);
}

// The default sampler of draws without one of their own: wrap, linear, mip point, every level (renderer_mtl_draw.mm).
constexpr SamplerKey kDefaultSamplerKey{1u | (1u << 2u) | (1u << 4u) | (5u << 5u), 0.0f, 32.0f, 0.0f};

// A constant buffer's window at `offset` (16-byte constants, 256-byte steps): as much of the buffer as a shader can see.
UINT constants_in(std::uint64_t size, std::uint64_t offset) noexcept {
    const std::uint64_t left = size > offset ? (size - offset) / 16u : 0u;
    return static_cast<UINT>(std::min<std::uint64_t>(D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT, left & ~std::uint64_t{15}));
}

}  // namespace

// FSR 3 frame generation is not built on Direct3D 11 (its interface is Direct3D 12's and Vulkan's).
bool fsr_frame_generation_compiled() noexcept { return false; }

// Direct3D 11 has no call that removes its device: the next present reports DXGI_ERROR_DEVICE_REMOVED instead of
// presenting, which goes through the same recovery as a real removal (render_core.cpp restart_device).
void RendererD3D11::lose_device() {
    loss_asked_ = true;
}

void RendererD3D11::allocation_failed(const char* what) const {
    throw std::runtime_error(galaxy::crash::gpu_allocation_failure(what, gpu::device_removed(d3d11::Context::get().device())));
}

bool RendererD3D11::initialize(int window_width, int window_height, const FrameMap& frame) {
    scene_map_ = frame;
    frame_extent_ = scene_extent_ = scene_rectangle_ = frame;
    frame_slot_ = 0;
    frame_index_ = 0;
    if (window_ != nullptr) {
        window_shown_ = true;
    } else {
        const host_window::OpenedWindow opened = host_window::open_game_window(*window_owner_, window_width, window_height);
        if (opened.window == nullptr) {
            return false;
        }
        window_ = opened.window;
        window_shown_ = opened.shown;
    }
    try {
        if (!create_device() || !create_states() || !create_swap_chain()) {
            shutdown();
            return false;
        }
        report_adapter();
        memory_.attach(d3d11::Context::get().adapter());
        if (!create_scene_targets(scene_map_, wanted_msaa_samples())) {
            shutdown();
            return false;
        }
        // The scene in a part of its targets, every pass reading that part (dynamic_resolution.h).
        set_dynamic_resolution_offered(true);
        // The scene's depth as a picture (publish_scene_depth_copy): a format the device draws into and filters.
        UINT r32 = 0u;
        constexpr UINT kDepthCopyNeeds = D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
        depth_copy_format_ = SUCCEEDED(d3d11::Context::get().device()->CheckFormatSupport(DXGI_FORMAT_R32_FLOAT, &r32)) &&
                                     (r32 & kDepthCopyNeeds) == kDepthCopyNeeds
                                 ? DXGI_FORMAT_R32_FLOAT
                                 : DXGI_FORMAT_R16_FLOAT;
        // The rings are upload memory with addresses in the renderer's own space; their sizes follow the other renderers'.
        // No ring keeps a frame before the last one readable: nothing on Direct3D 11 reads last frame's vertices (motion).
        gpu::Device* const device = this->device();
        const auto ring = [&](UploadRing& target, const char* name, bool chunks) {
            return target.initialize(device, name, UploadRing::budget(kFirstRingBytes, kFramesInFlight), kFramesInFlight,
                                     kFirstRingBytes, chunks);
        };
        if (!ring(vertex_ring_, "vertex", true) || !ring(index_ring_, "index", true) || !ring(constant_ring_, "constant", true) ||
            !ring(matrix_ring_, "matrix", false)) {
            std::cerr << "[Renderer] upload rings unavailable\n";
            shutdown();
            return false;
        }
        encoder_.attach(&pass_ops_);
        // draw.post's programs compile with the system's HLSL compiler (compile_stage_d3d11.cpp); no frame here has
        // motion, so a program reading it is refused at post_register.
        set_mod_post_compiler(&compile_mod_post_stage, false);
        set_mod_post_motion(false);
        reset_sampler_frame();
        ID3D11Device* const d3d = d3d11::Context::get().device();
        if (!bloom_.initialize(d3d)) {
            std::cerr << "[game-bloom] off on this device; the game's own chain draws it\n";
        }
        if (const RenderConfig cfg = get_render_config(); cfg.post_process) {
            if (!post_.initialize(d3d, context(), post_process_settings_from(cfg))) {
                std::cerr << "[post-process] unavailable; presenting with the plain blit\n";
            }
            set_post_process_status(post_.status());
            if (!ao_.initialize(d3d)) {
                std::cerr << "[ambient-occlusion] off on this device" << std::endl;
            }
            if (!scene_camera_.initialize(d3d)) {
                std::cerr << "[scene-camera] off on this device" << std::endl;
            }
        } else {
            PostProcessStatus off{};
            std::snprintf(off.skip_reason.data(), off.skip_reason.size(), "CONFIG OFF");
            set_post_process_status(off);
            std::cerr << "[post-process] off; presenting with the plain blit\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "[Renderer] Direct3D 11 initialize failed: " << error.what() << '\n';
        init_error_ = error.what();
        shutdown();
        return false;
    }
    std::cout << "[Renderer] Direct3D 11 scene target=" << scene_map_.width << 'x' << scene_map_.height << " depth=D32FS8\n";
    return true;
}

bool RendererD3D11::create_device() {
    d3d11::Context& context = d3d11::Context::get();
    if (!context.initialize(std::string(get_render_config().gpu.data()), launch_args().gpu_validation)) {
        return false;
    }
    const d3d11::DeviceCaps& caps = context.caps();
    std::cout << "[gpu] adapter=\"" << context.device_name() << "\" api=d3d11 feature-level=" << std::hex
              << static_cast<unsigned>(caps.level) << std::dec << " swap-chain=dxgi1.0\n";
    // Every draw binds its own table of sixteen maps: the programs' bound-table form.
    program_use_bound_tables(true);
    draw_layout_ = d3d11::RenderLayout{};
    draw_layout_.max_samples = std::clamp(caps.max_samples, 1u, 8u);
    return true;
}

bool RendererD3D11::create_states() {
    ID3D11Device* const device = d3d11::Context::get().device();
    const auto check = [](HRESULT hr, const char* what) {
        if (FAILED(hr)) {
            throw std::runtime_error(std::string("the renderer's ") + what + " could not be made");
        }
    };
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler, &linear_clamp_), "linear sampler");
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    check(device->CreateSamplerState(&sampler, &point_clamp_), "point sampler");

    check(device->CreateVertexShader(g_utility_BlitVs, sizeof(g_utility_BlitVs), nullptr, &full_screen_vs_), "full-screen vertex shader");
    const struct {
        Utility which;
        const unsigned char* bytes;
        std::size_t size;
    } pixel[] = {
        {Utility::Blit, g_utility_BlitPs, sizeof(g_utility_BlitPs)},
        {Utility::Clear, g_utility_ClearPs, sizeof(g_utility_ClearPs)},
        {Utility::ClearDepth, g_utility_ClearDepthPs, sizeof(g_utility_ClearDepthPs)},
        {Utility::DepthResolve, g_utility_DepthResolvePs, sizeof(g_utility_DepthResolvePs)},
        {Utility::Convert, g_utility_SceneConversionPs, sizeof(g_utility_SceneConversionPs)},
        {Utility::DisplayFilter, g_utility_DisplayFilterPs, sizeof(g_utility_DisplayFilterPs)},
        {Utility::DepthCopy, g_utility_DepthCopyPs, sizeof(g_utility_DepthCopyPs)},
    };
    for (const auto& shader : pixel) {
        check(device->CreatePixelShader(shader.bytes, shader.size, nullptr, &utility_ps_[static_cast<std::size_t>(shader.which)]),
              "utility pixel shader");
    }
    if (galaxy::diagnosing(galaxy::kDiagnoseConstantsWatch)) {
        constants_watch_ = std::make_unique<d3d11::ConstantsWatch>();
        if (!constants_watch_->initialize(device, g_utility_ConstantsWatchCs)) {
            std::cerr << "[constants] watch: its objects could not be made; the run is not watched\n";
        }
    }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    raster.ScissorEnable = TRUE;
    check(device->CreateRasterizerState(&raster, &utility_raster_), "utility rasterizer");
    for (unsigned mask = 0; mask < write_masks_.size(); ++mask) {
        D3D11_BLEND_DESC blend{};
        blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blend.RenderTarget[0].DestBlend = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].RenderTargetWriteMask = static_cast<UINT8>(mask);
        check(device->CreateBlendState(&blend, &write_masks_[mask]), "write mask");
    }
    // The renderer's own draws: no depth use; the depth clear's draw (depth and stencil replaced, as Direct3D 12's
    // ClearDepthStencilView of a rectangle does); the depth resolve (depth written whatever is there, stencil kept).
    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = FALSE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
    depth.StencilReadMask = depth.StencilWriteMask = 0xFFu;
    depth.FrontFace = depth.BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_ALWAYS};
    check(device->CreateDepthStencilState(&depth, &depth_uses_[static_cast<std::size_t>(DepthUse::None)]), "depth state");
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    check(device->CreateDepthStencilState(&depth, &depth_uses_[static_cast<std::size_t>(DepthUse::Resolve)]), "depth state");
    depth.StencilEnable = TRUE;
    depth.FrontFace = depth.BackFace = {D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE,
                                        D3D11_COMPARISON_ALWAYS};
    check(device->CreateDepthStencilState(&depth, &depth_uses_[static_cast<std::size_t>(DepthUse::Clear)]), "depth state");
    return true;
}

void RendererD3D11::report_adapter() {
    const d3d11::Context& context = d3d11::Context::get();
    const std::string& name = context.device_name();
    const unsigned vendor = context.caps().vendor;
    host_window::rtx_adapter.store(false, std::memory_order_relaxed);
    DXGI_ADAPTER_DESC1 desc{};
    IDXGIAdapter1* const adapter = context.adapter();
    const bool described = adapter != nullptr && SUCCEEDED(adapter->GetDesc1(&desc));
    set_device_unified_memory(context.caps().unified_memory);
    record_render_adapter(name.c_str(), vendor, described ? desc.DeviceId : 0u, described ? desc.SubSysId : 0u);
    record_render_driver(dxgi_driver_version(adapter));
    RenderFeatureCaps caps{};
    caps.adapter_vendor_id = vendor;
    std::snprintf(caps.adapter_description.data(), caps.adapter_description.size(), "%s", name.c_str());
    const bool msaa = draw_layout_.max_samples > 1u;
    caps.msaa = make_render_feature_status(true, msaa, true, true,
                                           msaa ? "the scene target is multisampled" : "the GPU has no multisampled scene target formats");
    caps.taa = make_render_feature_status(false, false, false, false, "temporal upscaling runs on Direct3D 12 and Vulkan");
    caps.streamline_bridge_built = false;
    caps.streamline = make_render_feature_status(false, false, false, false, "NVIDIA Streamline runs on Direct3D 12");
    caps.reflex = make_render_feature_status(false, false, false, false, "Reflex runs on Direct3D 12");
    caps.dlss_super_resolution = make_render_feature_status(false, false, false, false, "DLSS runs on Direct3D 12");
    caps.dlss_frame_generation = make_render_feature_status(false, false, false, false, "frame generation runs on Direct3D 12");
    set_render_feature_caps(caps);
}

bool RendererD3D11::wants_vsync() const {
    return get_render_config().vsync_interval != 0u;
}

bool RendererD3D11::wants_hdr() const {
    return false;
}

// A DXGI 1.0 swap chain (WDDM 1.1: Windows 7 has no CreateSwapChainForHwnd, flip model, waitable object or tearing):
// kSwapChainBuffers 8-bit buffers at the window's size, discarded on present, and a frame latency of one frame set on
// the DXGI 1.1 device (IDXGIDevice1).
bool RendererD3D11::create_swap_chain() {
    d3d11::Context& context = d3d11::Context::get();
    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferDesc.Width = std::max(host_window::backbuffer_width, 1u);
    scd.BufferDesc.Height = std::max(host_window::backbuffer_height, 1u);
    scd.BufferDesc.Format = swap_format_;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = kSwapChainBuffers;
    scd.OutputWindow = window_;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    tearing_ = false;
    if (FAILED(context.factory()->CreateSwapChain(context.device(), &scd, &swap_chain_))) {
        init_error_ = "the swap chain could not be made";
        std::cerr << "[Renderer] " << init_error_ << '\n';
        return false;
    }
    context.factory()->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER);
    d3d11::ComPtr<IDXGIDevice1> dxgi_device;
    if (FAILED(context.device()->QueryInterface(IID_PPV_ARGS(&dxgi_device))) || FAILED(dxgi_device->SetMaximumFrameLatency(1u))) {
        std::cerr << "[present] SetMaximumFrameLatency failed\n";
    }
    frame_latency_waitable_ = nullptr;
    {
        static bool logged = false;
        if (!logged) {
            logged = true;
            std::cerr << "[present] DXGI 1.0 swap chain (WDDM 1.1): VSync off presents without waiting, VSync on: Present(1..4)\n";
        }
    }
    swap_width_ = scd.BufferDesc.Width;
    swap_height_ = scd.BufferDesc.Height;
    swap_vsync_ = wants_vsync();
    d3d11::ComPtr<ID3D11Texture2D> buffer;
    if (FAILED(swap_chain_->GetBuffer(0u, IID_PPV_ARGS(&buffer))) ||
        FAILED(context.device()->CreateRenderTargetView(buffer.Get(), nullptr, &backbuffer_rtv_))) {
        init_error_ = "the swap chain's buffer could not be drawn into";
        return false;
    }
    swap_dirty_ = false;
    return true;
}

bool RendererD3D11::resize_swap_chain(std::uint32_t width, std::uint32_t height) {
    if (!swap_chain_) {
        return false;
    }
    // Every reference to the buffers goes first (the immediate context's included).
    context()->OMSetRenderTargets(0u, nullptr, nullptr);
    backbuffer_rtv_.Reset();
    context()->Flush();
    DXGI_SWAP_CHAIN_DESC desc{};
    swap_chain_->GetDesc(&desc);
    if (FAILED(swap_chain_->ResizeBuffers(kSwapChainBuffers, width, height, swap_format_, desc.Flags))) {
        std::cerr << "[Renderer] resize: ResizeBuffers failed\n";
        return false;
    }
    d3d11::ComPtr<ID3D11Texture2D> buffer;
    if (FAILED(swap_chain_->GetBuffer(0u, IID_PPV_ARGS(&buffer))) ||
        FAILED(d3d11::Context::get().device()->CreateRenderTargetView(buffer.Get(), nullptr, &backbuffer_rtv_))) {
        throw std::runtime_error("the swap chain's buffer could not be drawn into after a resize");
    }
    swap_width_ = width;
    swap_height_ = height;
    swap_vsync_ = wants_vsync();
    swap_dirty_ = false;
    return true;
}

RendererD3D11::Kept RendererD3D11::take_apart_lost_device() {
    keep_window_ = true;
    try {
        shutdown();
    } catch (const std::exception& error) {
        std::cerr << "[RendererD3D11] the lost device's shutdown: " << error.what() << "\n";
    }
    return Kept{window_};
}

void RendererD3D11::shutdown() {
    memory_.release();
    set_mod_post_compiler(nullptr, false);
    d3d11::Context& context = d3d11::Context::get();
    if (context.ready()) {
        pass_ops_.clear();
        scene_pass_open_ = false;
        context.immediate()->ClearState();
        release_mod_post();
        wait_for_gpu_idle();
        if (mirrored_store_ != nullptr) {
            mirrored_store_->backend().set_upload_list(nullptr);
        }
        mirrored_store_ = nullptr;
        post_.shutdown();
        bloom_.shutdown();
        ao_.shutdown();
        scene_camera_.shutdown();
        scene_ = wide_scene_ = alt_scene_ = target_scene_ = SceneSet{};
        target_slots_.clear();
        pictures_.clear();
        frame_pass_targets_.clear();
        captures_.clear();
        for (Frame& frame : frames_) {
            frame = Frame{};
        }
        samplers_.clear();
        sampler_tables_.clear();
        default_sampler_table_ = gpu::Table{};
        persistent_tables_.clear();
        retired_tables_.clear();
        free_tables_.clear();
        zero_vertices_.reset();
        zero_stream_bytes_ = 0u;
        zero_stream_address_ = 0u;
        {
            std::vector<gpu::BufferRef> old;
            for (UploadRing* ring : {&vertex_ring_, &index_ring_, &constant_ring_, &matrix_ring_}) {
                ring->release_into(old);
            }
        }
        utility_ps_ = {};
        full_screen_vs_.Reset();
        utility_raster_.Reset();
        write_masks_ = {};
        depth_uses_ = {};
        linear_clamp_.Reset();
        point_clamp_.Reset();
        root_buffer_.Reset();
        backbuffer_rtv_.Reset();
        if (frame_latency_waitable_ != nullptr) {
            CloseHandle(frame_latency_waitable_);
            frame_latency_waitable_ = nullptr;
        }
        swap_chain_.Reset();
        context.immediate()->Flush();
    }
    surface_lock_ = {};
    context.shutdown();
    present_pacer_.reset();
    if (!keep_window_ && window_owner_ != nullptr) {
        host_window::close_game_window(*window_owner_);
        window_ = nullptr;
        window_shown_ = false;
    }
}

void RendererD3D11::grow_rings() {
    // A ring whose frames took over half their budget (or spilled) grows; one whose last 30 seconds (and 600 frames)
    // stayed under a quarter of it gives half of its memory back on a frame without the scene (UploadRing::kQuietNs).
    // Only that ring is made again; --diagnostics ring-stress makes them all again every kRingStressFrames frames.
    const UploadRingSlot rings[] = {{&vertex_ring_, "vertex", kFramesInFlight, true},
                                    {&index_ring_, "index", kFramesInFlight, true},
                                    {&constant_ring_, "constant", kFramesInFlight, true},
                                    {&matrix_ring_, "matrix", kFramesInFlight, false}};
    const RingRemake due = upload_rings_due(rings, frame_index_, ring_growth_failed_);
    if (due == RingRemake::None) {
        return;
    }
    const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::RingResize);
    // A ring is made again as new upload memory; the old memory goes with the frames that may still read it.
    std::vector<gpu::BufferRef> old;
    remake_upload_rings(device(), rings, due == RingRemake::All, ring_growth_failed_, old);
    for (gpu::BufferRef& buffer : old) {
        frame_->retired_buffers.push_back(std::move(buffer));
    }
}

void RendererD3D11::trace_rings() const {
    const auto line = [](const char* name, const UploadRing& ring) {
        std::cerr << "[memory] ring " << name << ' ' << static_cast<double>(ring.capacity()) / (1024.0 * 1024.0)
                  << " MB, a frame took at most " << static_cast<double>(ring.high_water()) / (1024.0 * 1024.0) << " MB\n";
    };
    line("vertex", vertex_ring_);
    line("index", index_ring_);
    line("constant", constant_ring_);
    line("matrix", matrix_ring_);
}

void RendererD3D11::wait_for_gpu_idle() {
    d3d11::Context& context = d3d11::Context::get();
    if (!context.ready()) {
        return;
    }
    // Everything recorded so far, fenced and waited for.
    (void)context.wait(context.signal());
}

bool RendererD3D11::quit_requested() const noexcept {
    return host_window::quit_request.load(std::memory_order_acquire);
}

UploadBuffer RendererD3D11::create_upload_buffer(std::size_t bytes, const char* name) {
    return gpu::create_upload_memory(device(), bytes, name);
}

std::uint64_t RendererD3D11::completed_fence_value() const {
    return d3d11::Context::get().completed_value();
}

void RendererD3D11::wait_for_fence_value(std::uint64_t fence_value) {
    const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::FrameWait);
    if (fence_value == 0u) {
        throw std::runtime_error("invalid frame-specific GPU fence wait");
    }
    if (!d3d11::Context::get().wait(fence_value)) {
        throw std::runtime_error("frame-specific GPU completion wait failed or the device was lost");
    }
}

bool RendererD3D11::video_memory(std::uint64_t& usage, std::uint64_t& budget) const noexcept {
    return memory_.read(usage, budget);
}

void RendererD3D11::probe_occlusion() noexcept {
    if (!swap_chain_ || !occluded_) {
        return;
    }
    // A test present draws nothing and moves no buffer: S_OK once the window shows, DXGI_STATUS_OCCLUDED while it does not.
    if (swap_chain_->Present(0u, DXGI_PRESENT_TEST) != DXGI_STATUS_OCCLUDED) {
        occluded_ = false;
    }
}

void RendererD3D11::attach_texture_uploads(TextureStore& cache) {
    mirrored_store_ = &cache;
    cache.backend().set_upload_list(context());
}

void RendererD3D11::begin_frame() {
    host_window::watch_render_config_file();
    follow_window_and_resize();
    apply_window_size();
    apply_dynamic_resolution();
    frame_slot_ = static_cast<unsigned>(frame_index_ % kFramesInFlight);
    Frame& frame = frames_[frame_slot_];
    frame_ = &frame;
    grow_rings();
    sync_post_process();
    bloom_.trim_idle();
    ao_.trim_idle();
    if (frame.fence != 0u) {
        wait_for_fence_value(frame.fence);
        // The slot's last frame's GPU time, from its timestamps (the fence passed: they are there).
        if (frame.timed) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
            UINT64 start = 0u, end = 0u;
            ID3D11DeviceContext* const ctx = context();
            if (ctx->GetData(frame.disjoint.Get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                !disjoint.Disjoint && disjoint.Frequency != 0u &&
                ctx->GetData(frame.frame_time[0].Get(), &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                ctx->GetData(frame.frame_time[1].Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && end >= start) {
                const double gpu_ms = static_cast<double>(end - start) * 1000.0 / static_cast<double>(disjoint.Frequency);
                frame_gpu_.add(gpu_ms, frame.scene_drawn, frame.generated);
                const float before = frame_gpu_ema_ms_.load(std::memory_order_relaxed);
                frame_gpu_ema_ms_.store(before == 0.0f ? static_cast<float>(gpu_ms)
                                                       : before + (static_cast<float>(gpu_ms) - before) * 0.1f,
                                        std::memory_order_relaxed);
                stats_.gpu_ms += gpu_ms;
                ++stats_.gpu_samples;
                read_pass_times(frame, disjoint.Frequency, end);
            }
        }
    }
    frame.pass_mark_count = 0u;
    frame.retired.clear();
    frame.retired_buffers.clear();
    frame.tables_used = 0u;
    // Once a second of the game (target slots age on idle_clock).
    if (idle_clock() - target_swept_step_ >= kTargetSweepSteps) {
        target_swept_step_ = idle_clock();
        sweep_target_slots();
    }
    reset_sampler_frame();
    // The frame's GPU time: always for the scene's average (interpolation_gpu_cost_ms), a query pair a frame.
    ID3D11Device* const device = d3d11::Context::get().device();
    if (!frame.disjoint) {
        D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP_DISJOINT, 0u};
        frame.timed = SUCCEEDED(device->CreateQuery(&query, &frame.disjoint));
        query.Query = D3D11_QUERY_TIMESTAMP;
        frame.timed = frame.timed && SUCCEEDED(device->CreateQuery(&query, &frame.frame_time[0])) &&
                      SUCCEEDED(device->CreateQuery(&query, &frame.frame_time[1]));
    }
    // The passes' timestamps: for the settings page while it asks, or the diagnostics.
    const bool pass_timing = frame.timed && (gpu_timing_on() || ::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses));
    if (pass_timing && frame.pass_queries.empty()) {
        D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP, 0u};
        frame.pass_queries.resize(kGpuPassSlots);
        for (d3d11::ComPtr<ID3D11Query>& q : frame.pass_queries) {
            if (FAILED(device->CreateQuery(&query, &q))) {
                frame.pass_queries.clear();
                break;
            }
        }
    }
    pass_times_.begin_frame(pass_timing && !frame.pass_queries.empty());
    if (frame.timed) {
        context()->Begin(frame.disjoint.Get());
        context()->End(frame.frame_time[0].Get());
        if (pass_times_.timed()) {
            context()->End(frame.pass_queries[0].Get());
            frame.pass_marks[0] = GpuPass::Scene;
            frame.pass_mark_count = 1u;
        }
    }
    current_pass_ = GpuPass::Scene;
    index_ring_.begin_frame(frame_slot_);
    constant_ring_.begin_frame(frame_slot_);
    vertex_ring_.begin_frame(frame_slot_);
    matrix_ring_.begin_frame(frame_slot_);
    reset_draw_bindings();
    scene_pass_open_ = false;
    scene_drawn_ = false;
    presented_ = false;
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(context());
    }
}

unsigned RendererD3D11::present_sync_interval(unsigned configured, float max_fps) {
    const bool game_frame = std::exchange(present_game_frame_, false);
    return dxgi_sync_interval(configured, variable_refresh_, display_refresh_hz_, max_fps, game_frame,
                              [this] { return interpolation_mode(); });
}

bool RendererD3D11::interpolation_mode() const {
    const RenderConfig cfg = get_render_config();
    return interpolated_frames_per_game_frame(present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval,
                                                                 display_refresh_hz_)) != 0u;
}

std::uint64_t RendererD3D11::end_frame(bool present_swap_chain, SubmissionCallback on_submitted, void* submission_context,
                                       bool generated) {
    Frame& frame = frames_[frame_slot_];
    end_scene_pass();
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(nullptr);
    }
    ID3D11DeviceContext* const ctx = context();
    if (constants_watch_ != nullptr) {
        constants_watch_->frame(ctx);  // fenced by this frame's signal below
    }
    if (frame.timed) {
        ctx->End(frame.frame_time[1].Get());
        ctx->End(frame.disjoint.Get());
    }
    const bool presenting = present_swap_chain && presented_ && swap_chain_ && !occluded_;
    double pace_wait_ms = 0.0;
    double present_ms = 0.0;
    if (presenting) {
        const RenderConfig cfg = get_render_config();
        const UINT vsync = present_sync_interval(std::min(2u, cfg.vsync_interval), cfg.max_fps);
        const UINT flags = 0u;  // DXGI_PRESENT_ALLOW_TEARING is DXGI 1.5
        // Interpolation presents on the render core's slot clock; otherwise the pacer holds presents to the cap.
        const float paced_fps = paced_present_rate(presented_max_fps(cfg), cfg.vsync_interval, variable_refresh_, display_refresh_hz_);
        pace_wait_ms = interpolation_mode() ? 0.0 : present_pacer_.pace(variable_refresh_ ? 0u : cfg.vsync_interval, paced_fps);
        // The display's own signal that a frame may be queued, awaited asleep and bounded (renderer_d3d12.cpp).
        if (frame_latency_waitable_ != nullptr && vsync != 0u) {
            const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Acquire);
            if (WaitForSingleObjectEx(frame_latency_waitable_, 100u, TRUE) == WAIT_TIMEOUT && ++latency_timeouts_ <= 4u) {
                std::cerr << "[present] the frame latency object did not signal within 100 ms\n";
            }
        }
        const std::int64_t start = galaxy::qpc_now();
        // --diagnostics timeline: the present's call, as Direct3D 12 records it (a = the present's ordinal, b = its interval).
        static std::uint64_t timeline_present_ordinal = 0u;
        const bool timeline_present = galaxy::timeline::enabled();
        if (timeline_present) {
            galaxy::timeline::record(galaxy::timeline::Event::PresentBegin, ++timeline_present_ordinal, vsync);
        }
        HRESULT hr = S_OK;
        {
            const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::Present);
            if (loss_asked_) {
                loss_asked_ = false;  // lose_device: as the driver reports a removed device
                hr = DXGI_ERROR_DEVICE_REMOVED;
            } else {
                LARGE_INTEGER began, ended;
                QueryPerformanceCounter(&began);
                hr = swap_chain_->Present(vsync, flags);
                QueryPerformanceCounter(&ended);
                d3d11::Context::get().diag.present_ticks += static_cast<std::uint64_t>(ended.QuadPart - began.QuadPart);
            }
        }
        if (timeline_present) {
            galaxy::timeline::record(galaxy::timeline::Event::PresentEnd, timeline_present_ordinal);
        }
        const std::int64_t end = galaxy::qpc_now();
        present_ms = static_cast<double>(end - start) * 1000.0 / static_cast<double>(galaxy::qpc_frequency());
        occluded_ = hr == DXGI_STATUS_OCCLUDED;
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            surface_lock_ = {};
            throw std::runtime_error("the Direct3D 11 device was lost at present");
        }
        swap_present_qpc_ = end;
        std::int64_t vblank = 0, period = 0;
        report_dxgi_present(swap_chain_.Get(), hr == S_OK, vblank_grid(vblank, period) ? period : 0);
    }
    surface_lock_ = {};
    const std::uint64_t fence = d3d11::Context::get().signal();
    (void)d3d11::Context::get().report_messages();
    frame.fence = fence;
    frame.scene_drawn = scene_drawn_;
    frame.generated = generated;
    last_submitted_ = fence;
    captures_.submitted(fence);
    if (on_submitted != nullptr) {
        on_submitted(submission_context, fence);
    }
    if (presenting) {
        // Presents per second over the last second (the FRAME RATE row).
        ++measured_present_count_;
        if (measured_present_window_qpc_ == 0) {
            measured_present_window_qpc_ = swap_present_qpc_;
            measured_present_count_ = 0u;
        } else if (swap_present_qpc_ - measured_present_window_qpc_ >= galaxy::qpc_frequency()) {
            const double hz = static_cast<double>(measured_present_count_) * static_cast<double>(galaxy::qpc_frequency()) /
                              static_cast<double>(swap_present_qpc_ - measured_present_window_qpc_);
            measured_present_hz_.store(hz, std::memory_order_relaxed);
            host_window::measured_present_hz.store(hz, std::memory_order_relaxed);
            measured_present_window_qpc_ = swap_present_qpc_;
            measured_present_count_ = 0u;
        }
        report_present_stats(pace_wait_ms, present_ms);
        if (!window_shown_ && window_ != nullptr && !host_window::hidden_window_mode_enabled()) {
            window_shown_ = true;
            host_window::show_window(window_);
        }
    }
    presented_ = false;
    ++frame_index_;
    return fence;
}

void RendererD3D11::report_present_stats(double pace_wait_ms, double present_ms) {
    if (!trace_present_stats_enabled()) {
        return;
    }
    const std::int64_t now = galaxy::qpc_now();
    if (stats_.window_start_qpc == 0) {
        stats_.window_start_qpc = now;
    }
    if (stats_.last_present_qpc != 0) {
        const double interval = static_cast<double>(now - stats_.last_present_qpc) * 1000.0 / static_cast<double>(galaxy::qpc_frequency());
        stats_.interval_ms += interval;
        stats_.interval_max_ms = std::max(stats_.interval_max_ms, interval);
        ++stats_.intervals;
    }
    stats_.last_present_qpc = now;
    ++stats_.presents;
    stats_.pace_wait_ms += pace_wait_ms;
    stats_.pace_wait_max_ms = std::max(stats_.pace_wait_max_ms, pace_wait_ms);
    stats_.present_ms += present_ms;
    stats_.present_max_ms = std::max(stats_.present_max_ms, present_ms);
    const double seconds = static_cast<double>(now - stats_.window_start_qpc) / static_cast<double>(galaxy::qpc_frequency());
    if (seconds < 2.0) {
        return;
    }
    const double presents = static_cast<double>(stats_.presents);
    std::ostringstream message;
    message << "[present-stats] fps=" << presents / seconds << " frame-ms(avg/max)="
            << (stats_.intervals != 0u ? stats_.interval_ms / static_cast<double>(stats_.intervals) : 0.0) << '/'
            << stats_.interval_max_ms << " pace-wait-ms(avg/max)=" << stats_.pace_wait_ms / presents << '/'
            << stats_.pace_wait_max_ms << " present-ms(avg/max)=" << stats_.present_ms / presents << '/' << stats_.present_max_ms
            << " vsync=" << get_render_config().vsync_interval << " gpu-ms(avg)=";
    if (stats_.gpu_samples != 0u) {
        message << stats_.gpu_ms / static_cast<double>(stats_.gpu_samples);
    } else {
        message << "unavailable";
    }
    message << " gpu-samples=" << stats_.gpu_samples;
    if (::galaxy::diagnosing(::galaxy::kDiagnoseGpuPasses)) {
        message << pass_times_.take_window_field();  // each pass's ms a timed frame
    }
    message << " api=d3d11\n";
    std::cerr << message.str();
    stats_ = PresentStats{};
    stats_.window_start_qpc = now;
    stats_.last_present_qpc = now;
}

// The GPU pass timing rule of every renderer (board vk T1): the time between two timestamps is the work that fills it,
// the pass that began at the first. A scope's end takes a timestamp of the outer pass, so work that continues after it
// (the scene's geometry after the camera's widen draw or the bloom's composite) is the outer pass's. Direct3D 11 has no
// render passes to keep timestamps out of; the draws recorded before the change run first (flush_draws), so they are
// billed to the pass they were recorded in. Only while timing (the pictures do not change: the same draws, same order).
void RendererD3D11::gpu_pass(GpuPass pass) {
    if (pass == current_pass_) {
        return;
    }
    current_pass_ = pass;
    Frame& frame = frames_[frame_slot_];
    if (!pass_times_.timed() || frame.pass_mark_count >= frame.pass_queries.size()) {
        return;
    }
    flush_draws();
    context()->End(frame.pass_queries[frame.pass_mark_count].Get());
    frame.pass_marks[frame.pass_mark_count++] = pass;
}

void RendererD3D11::stamp_pass(GpuPass pass) {
    Frame& frame = frames_[frame_slot_];
    if (!pass_times_.timed() || frame.pass_mark_count >= frame.pass_queries.size()) {
        return;
    }
    context()->End(frame.pass_queries[frame.pass_mark_count].Get());
    frame.pass_marks[frame.pass_mark_count++] = pass;
}

// The slot's last frame's pass times (its fence passed), to the frame's last timestamp.
void RendererD3D11::read_pass_times(Frame& frame, UINT64 frequency, UINT64 frame_end) {
    const unsigned marks = frame.pass_mark_count;
    if (marks == 0u || frequency == 0u) {
        return;
    }
    std::array<UINT64, kGpuPassSlots + 1u> ticks{};
    ID3D11DeviceContext* const ctx = context();
    for (unsigned i = 0u; i < marks; ++i) {
        if (ctx->GetData(frame.pass_queries[i].Get(), &ticks[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) {
            return;
        }
    }
    ticks[marks] = frame_end;
    pass_times_.add_frame(gpu_pass_ms(ticks.data(), frame.pass_marks.data(), marks, 1000.0 / static_cast<double>(frequency)),
                          frame.scene_drawn && !frame.generated);
}

std::size_t RendererD3D11::gpu_pass_times(GpuPassTime* out, std::size_t capacity) const noexcept {
    return pass_times_.page_times(out, capacity);
}

void RendererD3D11::sync_post_process() {
    if (!post_.ready()) {
        return;
    }
    const PostProcessSettings next = post_process_settings_from(get_render_config());
    const PostProcessSettings& current = post_.settings();
    if (next.aa != current.aa || next.smaa_quality != current.smaa_quality || next.upscaler != current.upscaler ||
        next.sharpness != current.sharpness) {
        post_.apply_settings(next);
        set_post_process_status(post_.status());
    }
}

bool RendererD3D11::vblank_grid(std::int64_t& vblank, std::int64_t& period) const noexcept {
    return window_ != nullptr && host_window::vblank_grid(window_, vblank, period);
}

void RendererD3D11::refresh_display_rate() {
    const double mode_hz = host_window::display_refresh_hz(window_);
    if (mode_hz <= 1.0) {
        return;
    }
    // The vblanks' own rate: a display that varies its refresh with the presents shows a rate well under the mode's.
    std::int64_t vblank = 0;
    std::int64_t period = 0;
    const double measured_hz =
        vblank_grid(vblank, period) && period > 0 ? static_cast<double>(galaxy::qpc_frequency()) / static_cast<double>(period) : 0.0;
    // Tearing is what a variable refresh display needs to engage on a flip-model chain.
    const bool variable = tearing_ && next_variable_refresh(variable_refresh_, mode_hz, measured_hz);
    const double hz = variable ? variable_refresh_cap(mode_hz) : mode_hz;
    if (variable != variable_refresh_) {
        if (variable) {
            std::cerr << "[pacing] vrr " << mode_hz << " Hz cap " << hz << '\n';
        } else {
            std::cerr << "[pacing] vrr off\n";
        }
    }
    variable_refresh_ = variable;
    g_variable_refresh.store(variable, std::memory_order_relaxed);
    if (std::abs(hz - display_refresh_hz_) >= 0.1) {
        if (!variable) {
            std::cerr << "[display] refresh-hz=" << hz << '\n';
        }
        display_refresh_hz_ = hz;
    }
}

// The swap chain follows the window's size and the VSync setting, between frames.
void RendererD3D11::follow_window_and_resize() {
    if (host_window::surface_withdrawn.load(std::memory_order_acquire)) {
        return;
    }
    const std::uint64_t extent = host_window::pending_resize_extent.exchange(0u, std::memory_order_acq_rel);
    if (extent != 0u) {
        const auto width = static_cast<std::uint32_t>(extent >> 32u);
        const auto height = static_cast<std::uint32_t>(extent & 0xffffffffu);
        if (width != 0u && height != 0u) {
            host_window::backbuffer_width = width;
            host_window::backbuffer_height = height;
        }
    }
    if (host_window::backbuffer_width != swap_width_ || host_window::backbuffer_height != swap_height_) {
        swap_dirty_ = true;
    }
    // A window with no area (minimised) is not followed until it has one again.
    if (swap_dirty_ && host_window::backbuffer_width != 0u && host_window::backbuffer_height != 0u) {
        (void)resize_swap_chain(host_window::backbuffer_width, host_window::backbuffer_height);
    }
    swap_vsync_ = wants_vsync();
    if (host_window::monitor_changed.exchange(false, std::memory_order_acq_rel) || display_refresh_.due()) {
        refresh_display_rate();
    }
}

void RendererD3D11::log_video_memory(const VideoMemoryOutside& outside) {
    const auto mb = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    (void)video_memory(usage, budget);
    const auto set_bytes = [](const SceneSet& set) {
        return allocation_bytes(set.color.get()) + allocation_bytes(set.depth.get()) + allocation_bytes(set.ms_color.get()) +
               allocation_bytes(set.ms_depth.get());
    };
    const std::uint64_t scene = set_bytes(scene_) + set_bytes(alt_scene_) + set_bytes(target_scene_) +
                                allocation_bytes(wide_scene_.color.get()) + allocation_bytes(wide_scene_.ms_color.get());
    std::uint64_t slots = 0u;
    for (const auto& entry : target_slots_) {
        slots += set_bytes(entry.second.set);
    }
    std::uint64_t frame_pass = 0u;
    for (const auto& entry : frame_pass_targets_) {
        frame_pass += allocation_bytes(entry.second.texture.get());
    }
    std::uint64_t rings = 0u;
    std::uint64_t chunks = 0u;
    for (const UploadRing* ring : {&vertex_ring_, &index_ring_, &constant_ring_, &matrix_ring_}) {
        rings += ring->capacity();
        chunks += ring->live_chunk_bytes();
    }
    std::fprintf(stderr,
                 "[vram] breakdown allocated=%.0f budget=%.0f MB | scene-targets=%.1f target-slots=%zu %.1f frame-pass=%zu %.1f "
                 "pictures=%u %.1f | rings=%.0f chunks=%.0f | staging=%.0f mesh-pages=%u (empty %u) %.0f live %.1f slots=%u "
                 "%.1f | pipelines=%llu\n",
                 mb(usage), mb(budget), mb(scene), target_slots_.size(), mb(slots), frame_pass_targets_.size(), mb(frame_pass),
                 outside.picture_count, mb(outside.picture_bytes), mb(rings), mb(chunks), mb(outside.staging_bytes),
                 outside.mesh_pages, outside.mesh_empty_pages, mb(outside.mesh_page_bytes), mb(outside.mesh_live_bytes),
                 outside.slots, mb(outside.slot_bytes), static_cast<unsigned long long>(outside.pipelines));
}

// ---- draws ----

void RendererD3D11::reset_draw_bindings() noexcept {
    encoder_.reset();
}

void RendererD3D11::bind_constants(unsigned slot, gpu::Address address, bool vertex, bool pixel) {
    const d3d11::Context::BufferOffset at = d3d11::Context::get().resolve(address);
    ID3D11Buffer* buffer = at.buffer != nullptr ? at.buffer->bound(d3d11::BufferUse::Constants) : nullptr;
    const UINT first = static_cast<UINT>(at.offset / 16u);
    const UINT count = at.buffer != nullptr ? constants_in(at.buffer->size, at.offset) : 0u;
    if (count == 0u) {
        buffer = nullptr;
    }
    d3d11::Context::get().verify_against_shadow(at.buffer, d3d11::BufferUse::Constants, at.offset, std::uint64_t{count} * 16u, "view constants");
    static const bool from_system = d3d11::env_flag("NEBULA_D3D11_WINDOWS_FROM_SYSTEM");
    if (from_system) {
        d3d11::Context::get().bind_buffer_window_system((vertex ? d3d11::kVertexConstants : 0u) | (pixel ? d3d11::kPixelConstants : 0u), slot,
                                                        at.buffer, first, count);
        return;
    }
    // Direct3D 11.0 has no binding at an offset: the window is copied into the slot's own constant buffer.
    d3d11::Context::get().bind_buffer_window((vertex ? d3d11::kVertexConstants : 0u) | (pixel ? d3d11::kPixelConstants : 0u), slot,
                                             buffer, first, count);
}

void RendererD3D11::bind_rows(gpu::Address rows, gpu::Address instances) {
    ID3D11ShaderResourceView* views[2] = {};
    const gpu::Address addresses[2] = {rows, instances};
    for (unsigned i = 0; i < 2u; ++i) {
        const d3d11::Context::BufferOffset at = d3d11::Context::get().resolve(addresses[i]);
        views[i] = at.buffer != nullptr ? at.buffer->rows_view(at.offset) : nullptr;
        d3d11::Context::get().verify_against_shadow(at.buffer, d3d11::BufferUse::Rows, at.offset, 4096u, i == 0u ? "rows t16" : "instances t17");
    }
    // t16 the composed rows, t17 the instance table: read by both stages (lights in the pixel stage).
    context()->VSSetShaderResources(16u, 2u, views);
    context()->PSSetShaderResources(16u, 2u, views);
}

// The pass's recorded draws, after every byte of upload memory they read has reached the GPU (d3d11_context.h).
void RendererD3D11::flush_draws() {
    if (pass_ops_.empty()) {
        return;
    }
    d3d11::Context& device = d3d11::Context::get();
    // Diagnostic (NEBULA_D3D11_FLUSH_PASSES=1, with --diagnostics gpu-passes): the GPU time of each flush's buffer uploads is
    // billed to "uploads" and of its draws to "camera" (the camera pass is not used here), the rest stays with the pass.
    static const bool flush_marks = d3d11::env_flag("NEBULA_D3D11_FLUSH_PASSES");
    if (flush_marks) {
        stamp_pass(GpuPass::Uploads);
    }
    device.upload_written();
    if (flush_marks) {
        stamp_pass(GpuPass::Camera);
    }
    // The draws go to the scene target: a multisampled one's resolve is stale from here.
    scene_.color_dirty |= scene_.samples > 1u;
    ID3D11DeviceContext* const ctx = context();
    std::size_t drawn = 0u;
    const auto bind_root = [this, &device](UINT first) {
        // a DrawRoot's 256 bytes (program.hlsli cbuffer Draw), from the constant ring's arena
        device.bind_place(d3d11::kVertexConstants | d3d11::kPixelConstants, 3u,
                          d3d11::Context::ConstantPlace{root_buffer_.Get(), first, 16u});
    };
    // The pass starts with the last root bound (a draw before the pass's first Root keeps it), then each Root its own.
    root_first_.assign(pass_ops_.size(), 0u);
    std::size_t written = write_roots(0u, true);
    bind_root(root_carried_first_);
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    // Diagnostic (NEBULA_D3D11_TRACE_DRAWS=1): each draw's state, for the first 400 draws: what pass it is in, the target, the
    // viewport and scissor, the pipeline's depth, blend and cull state, and the texture table it runs with.
    static const bool trace = d3d11::env_flag("NEBULA_D3D11_TRACE_DRAWS");
    static int traced = 0;
    const d3d11::Pipeline* traced_pipeline = nullptr;
    gpu::ViewportRect traced_viewport{};
    D3D11_RECT traced_scissor{};
    unsigned traced_real = 0u, traced_null = 0u;
    ID3D11ShaderResourceView* traced_first = nullptr;  // the first real texture of the last table
    const auto trace_draw = [&](std::size_t index, const char* kind, UINT count, UINT instances) {
        if (!trace || traced >= 400) {
            return;
        }
        ++traced;
        std::cout << "[trace] flush " << device.diag.flushes << " op " << index << ' ' << kind << " count " << count << " instances " << instances
                  << " | pass " << static_cast<int>(current_pass_) << " scene-open " << (scene_pass_open_ ? 1 : 0) << " target-pass "
                  << (target_pass_active_ ? 1 : 0) << " output-scene " << (output_scene_active_ ? 1 : 0) << " wide " << (scene_.wide ? 1 : 0)
                  << " | target " << (scene_.color ? scene_.color->width : 0u) << 'x' << (scene_.color ? scene_.color->height : 0u) << " samples "
                  << scene_.samples << " | viewport " << traced_viewport.x << ',' << traced_viewport.y << ' ' << traced_viewport.width << 'x'
                  << traced_viewport.height << " depth " << traced_viewport.min_depth << '-' << traced_viewport.max_depth << " scissor "
                  << traced_scissor.left << ',' << traced_scissor.top << ',' << traced_scissor.right << ',' << traced_scissor.bottom;
        if (traced_pipeline != nullptr) {
            D3D11_DEPTH_STENCIL_DESC depth{};
            D3D11_BLEND_DESC blend{};
            D3D11_RASTERIZER_DESC raster{};
            if (traced_pipeline->depth_stencil != nullptr) {
                traced_pipeline->depth_stencil->GetDesc(&depth);
            }
            if (traced_pipeline->blend != nullptr) {
                traced_pipeline->blend->GetDesc(&blend);
            }
            if (traced_pipeline->rasterizer != nullptr) {
                traced_pipeline->rasterizer->GetDesc(&raster);
            }
            std::cout << " | ids " << std::hex << traced_pipeline->vertex_id << '/' << traced_pipeline->pixel_id << std::dec << " ps " << (traced_pipeline->pixel != nullptr ? 1 : 0) << " depth enable " << depth.DepthEnable << " func "
                      << static_cast<int>(depth.DepthFunc) << " write " << static_cast<int>(depth.DepthWriteMask) << " stencil "
                      << depth.StencilEnable << " | blend " << blend.RenderTarget[0].BlendEnable << " mask "
                      << static_cast<unsigned>(blend.RenderTarget[0].RenderTargetWriteMask) << " src " << static_cast<int>(blend.RenderTarget[0].SrcBlend)
                      << " dst " << static_cast<int>(blend.RenderTarget[0].DestBlend) << " | cull " << static_cast<int>(raster.CullMode)
                      << " front-ccw " << raster.FrontCounterClockwise << " depth-clip " << raster.DepthClipEnable;
        }
        std::cout << " | textures " << traced_real << " real, " << traced_null << " null\n";
    };
    // Diagnostic (NEBULA_D3D11_TINT_DRAWS=1): in a flush of 8 draws or more, draw number n writes only the colour channels of
    // mask 1 + n % 7 (red, green, blue, then their pairs), without blending, so the picture shows which draw covers which part.
    // Diagnostic (NEBULA_D3D11_SKIP_BLENDED=1: draws that blend with ONE as the destination factor, the additive ones; =2: every
    // draw that blends) are not made, to see which blended draws put the white on the picture.
    static const int skip_mode = [] {
        char value[16]{};
        const DWORD length = GetEnvironmentVariableA("NEBULA_D3D11_SKIP_BLENDED", value, static_cast<DWORD>(sizeof(value)));
        return length != 0u && length < sizeof(value) ? std::atoi(value) : 0;
    }();
    // NEBULA_D3D11_SKIP_PIXEL=<hex program id>: draws that run that pixel program are not made.
    static const std::uint64_t skip_pixel = [] {
        char value[32]{};
        const DWORD length = GetEnvironmentVariableA("NEBULA_D3D11_SKIP_PIXEL", value, static_cast<DWORD>(sizeof(value)));
        return length != 0u && length < sizeof(value) ? std::strtoull(value, nullptr, 16) : std::uint64_t{0};
    }();
    const auto skipped = [&](UINT count) {
        if (skip_pixel != 0u && traced_pipeline != nullptr && traced_pipeline->pixel_id == skip_pixel) {
            static int said = 0;
            if (said++ < 10) {
                std::cout << "[skip] draw of " << count << " indices with pixel program " << std::hex << skip_pixel << std::dec << '\n';
            }
            return true;
        }
        if (skip_mode == 0 || traced_pipeline == nullptr || traced_pipeline->blend == nullptr) {
            return false;
        }
        D3D11_BLEND_DESC blend{};
        traced_pipeline->blend->GetDesc(&blend);
        const D3D11_RENDER_TARGET_BLEND_DESC& rt = blend.RenderTarget[0];
        const bool skip = rt.BlendEnable != FALSE && (skip_mode == 2 || rt.DestBlend == D3D11_BLEND_ONE);
        static int said = 0;
        if (skip && said++ < 40) {
            std::cout << "[skip] blended draw of " << count << " indices/vertices: src " << static_cast<int>(rt.SrcBlend) << " dst "
                      << static_cast<int>(rt.DestBlend) << '\n';
        }
        return skip;
    };
    static const bool tint = d3d11::env_flag("NEBULA_D3D11_TINT_DRAWS");
    std::size_t tint_draws = 0u;
    if (tint) {
        for (const gpu::DrawOp& scan : pass_ops_) {
            tint_draws += scan.kind == gpu::DrawOp::Kind::DrawIndexed || scan.kind == gpu::DrawOp::Kind::Draw ? 1u : 0u;
        }
    }
    const auto apply_tint = [&](std::size_t ordinal, UINT count) {
        if (!tint || tint_draws < 8u) {
            return;
        }
        static d3d11::ComPtr<ID3D11BlendState> states[8];
        const unsigned mask = 1u + static_cast<unsigned>(ordinal % 7u);
        if (states[mask] == nullptr) {
            D3D11_BLEND_DESC desc{};
            desc.RenderTarget[0].BlendEnable = FALSE;
            desc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            desc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
            desc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            desc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
            desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            desc.RenderTarget[0].RenderTargetWriteMask = static_cast<UINT8>(mask);
            device.device()->CreateBlendState(&desc, &states[mask]);
        }
        ctx->OMSetBlendState(states[mask].Get(), nullptr, 0xFFFFFFFFu);
        static int said = 0;
        if (said++ < 60) {
            static const char* const kColours[8] = {"", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
            std::cout << "[tint] draw " << ordinal << " (" << count << " indices/vertices) shows as " << kColours[mask] << '\n';
        }
    };
    // Diagnostic (NEBULA_D3D11_DRAW_TIMES=1): the GPU time of each draw of the first 40 flushes that hold 6 draws or more, from
    // timestamp queries around every draw; printed after the flush (which waits for the GPU), with the draw's state.
    static const bool time_draws = d3d11::env_flag("NEBULA_D3D11_DRAW_TIMES");
    static int timed_flushes = 0;
    struct DrawTiming {
        d3d11::ComPtr<ID3D11Query> before, after;
        std::string what;
    };
    std::vector<DrawTiming> timings;
    d3d11::ComPtr<ID3D11Query> timing_disjoint;
    bool timing_on = false;
    if (time_draws && timed_flushes < 40) {
        std::size_t draw_total = 0u;
        for (const gpu::DrawOp& scan : pass_ops_) {
            draw_total += scan.kind == gpu::DrawOp::Kind::DrawIndexed || scan.kind == gpu::DrawOp::Kind::Draw ? 1u : 0u;
        }
        if (draw_total >= 6u) {
            D3D11_QUERY_DESC disjoint_desc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0u};
            if (SUCCEEDED(device.device()->CreateQuery(&disjoint_desc, &timing_disjoint))) {
                ctx->Begin(timing_disjoint.Get());
                timing_on = true;
                ++timed_flushes;
                timings.reserve(draw_total);
            }
        }
    }
    const auto timing_begin = [&](const char* kind, UINT count, UINT instances) {
        if (!timing_on) {
            return;
        }
        DrawTiming timing;
        D3D11_QUERY_DESC stamp{D3D11_QUERY_TIMESTAMP, 0u};
        if (FAILED(device.device()->CreateQuery(&stamp, &timing.before)) || FAILED(device.device()->CreateQuery(&stamp, &timing.after))) {
            return;
        }
        std::string what = std::string(kind) + " " + std::to_string(count) + " x" + std::to_string(instances) + " viewport " +
                           std::to_string(static_cast<int>(traced_viewport.width)) + "x" + std::to_string(static_cast<int>(traced_viewport.height)) +
                           " scissor " + std::to_string(traced_scissor.left) + "," + std::to_string(traced_scissor.top) + "-" +
                           std::to_string(traced_scissor.right) + "," + std::to_string(traced_scissor.bottom);
        if (traced_pipeline != nullptr) {
            D3D11_BLEND_DESC blend{};
            D3D11_DEPTH_STENCIL_DESC depth{};
            if (traced_pipeline->blend != nullptr) {
                traced_pipeline->blend->GetDesc(&blend);
            }
            if (traced_pipeline->depth_stencil != nullptr) {
                traced_pipeline->depth_stencil->GetDesc(&depth);
            }
            char ids[64];
            std::snprintf(ids, sizeof(ids), " vs %llx ps-id %llx", static_cast<unsigned long long>(traced_pipeline->vertex_id),
                          static_cast<unsigned long long>(traced_pipeline->pixel_id));
            what += ids;
            what += " blend " + std::to_string(blend.RenderTarget[0].BlendEnable) + " src " + std::to_string(static_cast<int>(blend.RenderTarget[0].SrcBlend)) +
                    " dst " + std::to_string(static_cast<int>(blend.RenderTarget[0].DestBlend)) + " depth " + std::to_string(depth.DepthEnable) +
                    " ps " + std::to_string(traced_pipeline->pixel != nullptr ? 1 : 0);
        }
        what += " textures " + std::to_string(traced_real) + " real";
        if (traced_first != nullptr) {
            d3d11::ComPtr<ID3D11Resource> resource;
            traced_first->GetResource(&resource);
            d3d11::ComPtr<ID3D11Texture2D> texture2d;
            if (resource != nullptr && SUCCEEDED(resource.As(&texture2d))) {
                D3D11_TEXTURE2D_DESC texture_desc{};
                texture2d->GetDesc(&texture_desc);
                what += " (first " + std::to_string(texture_desc.Width) + "x" + std::to_string(texture_desc.Height) + " format " +
                        std::to_string(static_cast<int>(texture_desc.Format)) + " levels " + std::to_string(texture_desc.MipLevels) + ")";
            }
        }
        timing.what = std::move(what);
        ctx->End(timing.before.Get());
        timings.push_back(std::move(timing));
    };
    const auto timing_end = [&]() {
        if (timing_on && !timings.empty() && timings.back().after != nullptr && timings.back().before != nullptr) {
            ctx->End(timings.back().after.Get());
        }
    };
    for (std::size_t index = 0; index < pass_ops_.size(); ++index) {
        const gpu::DrawOp& op = pass_ops_[index];
        switch (op.kind) {
        case gpu::DrawOp::Kind::Pipeline: {
            const auto* pipeline = reinterpret_cast<const d3d11::Pipeline*>(static_cast<std::uintptr_t>(op.a[0]));
            if (pipeline == nullptr) {
                break;
            }
            traced_pipeline = pipeline;
            ctx->IASetInputLayout(pipeline->input.Get());
            ctx->VSSetShader(pipeline->vertex.Get(), nullptr, 0u);
            ctx->PSSetShader(pipeline->pixel.Get(), nullptr, 0u);
            ctx->OMSetBlendState(pipeline->blend.Get(), nullptr, pipeline->sample_mask);
            ctx->RSSetState(pipeline->rasterizer.Get());
            ctx->OMSetDepthStencilState(pipeline->depth_stencil.Get(), pipeline->stencil_reference);
            if (pipeline->topology != topology) {
                topology = pipeline->topology;
                ctx->IASetPrimitiveTopology(topology);
            }
            break;
        }
        case gpu::DrawOp::Kind::View:
            bind_constants(0u, op.a[0], true, true);
            break;
        case gpu::DrawOp::Kind::Material: {
            // b1 the vertex stage's material, b2 the pixel stage's (a written program's both stages read b2).
            for (unsigned i = 0; i < 2u; ++i) {
                const d3d11::Context::BufferOffset at = device.resolve(op.a[i]);
                const UINT count = at.buffer != nullptr ? constants_in(at.buffer->size, at.offset) : 0u;
                device.verify_against_shadow(at.buffer, d3d11::BufferUse::Constants, at.offset, std::uint64_t{std::min(count, 32u)} * 16u,
                                             i == 0u ? "material b1" : "material b2");
                static const bool from_system = d3d11::env_flag("NEBULA_D3D11_WINDOWS_FROM_SYSTEM");
                if (from_system) {
                    device.bind_buffer_window_system(d3d11::kVertexConstants | d3d11::kPixelConstants, 1u + i, count != 0u ? at.buffer : nullptr,
                                                     static_cast<UINT>(at.offset / 16u), count);
                    continue;
                }
                device.bind_buffer_window(d3d11::kVertexConstants | d3d11::kPixelConstants, 1u + i,
                                          count != 0u ? at.buffer->bound(d3d11::BufferUse::Constants) : nullptr,
                                          static_cast<UINT>(at.offset / 16u), count);
            }
            break;
        }
        case gpu::DrawOp::Kind::Root:
            if (index >= written) {
                written = write_roots(index, false);  // the piece ran out: the next, after the draws before
            }
            bind_root(root_first_[index]);
            break;
        case gpu::DrawOp::Kind::Tables: {
            const auto* textures = reinterpret_cast<const d3d11::BoundTable*>(static_cast<std::uintptr_t>(op.a[0]));
            const auto* samplers = reinterpret_cast<const d3d11::BoundTable*>(static_cast<std::uintptr_t>(op.a[1]));
            if (textures != nullptr) {
                if (mirrored_store_ != nullptr) {
                    // What the draws really get: slots with a texture and slots with the null (black) one.
                    void* const null_view = mirrored_store_->backend().null_view();
                    d3d11::Context::Diagnostics& diagnostics = device.diag;
                    ++diagnostics.tables_run;
                    traced_real = traced_null = 0u;
                    traced_first = nullptr;
                    for (std::uint32_t i = 0; i < textures->count; ++i) {
                        if (traced_first == nullptr && textures->items[i] != null_view) {
                            traced_first = static_cast<ID3D11ShaderResourceView*>(textures->items[i]);
                        }
                        (textures->items[i] == null_view ? diagnostics.run_null : diagnostics.run_real) += 1u;
                        (textures->items[i] == null_view ? traced_null : traced_real) += 1u;
                    }
                }
                ctx->PSSetShaderResources(0u, textures->count,
                                          reinterpret_cast<ID3D11ShaderResourceView* const*>(textures->items.data()));
            }
            if (samplers != nullptr) {
                ctx->PSSetSamplers(0u, samplers->count, reinterpret_cast<ID3D11SamplerState* const*>(samplers->items.data()));
            }
            break;
        }
        case gpu::DrawOp::Kind::Rows:
            bind_rows(op.a[0], op.a[1]);
            break;
        case gpu::DrawOp::Kind::Scissor: {
            gpu::Rect rect;
            std::memcpy(&rect, op.w, sizeof(rect));
            const D3D11_RECT scissor{rect.left, rect.top, rect.right, rect.bottom};
            traced_scissor = scissor;
            ctx->RSSetScissorRects(1u, &scissor);
            break;
        }
        case gpu::DrawOp::Kind::Viewport: {
            gpu::ViewportRect rect;
            std::memcpy(&rect, op.w, sizeof(rect));
            const D3D11_VIEWPORT viewport{rect.x, rect.y, rect.width, rect.height, rect.min_depth, rect.max_depth};
            traced_viewport = rect;
            ctx->RSSetViewports(1u, &viewport);
            break;
        }
        case gpu::DrawOp::Kind::Stream: {
            const d3d11::Context::BufferOffset at = device.resolve(op.a[0]);
            ID3D11Buffer* buffer = at.buffer != nullptr ? at.buffer->bound(d3d11::BufferUse::Geometry) : nullptr;
            const UINT stride = op.w[1];
            const UINT offset = static_cast<UINT>(at.offset);
            ctx->IASetVertexBuffers(op.slot, 1u, &buffer, &stride, &offset);
            break;
        }
        case gpu::DrawOp::Kind::Indices: {
            const d3d11::Context::BufferOffset at = device.resolve(op.a[0]);
            ID3D11Buffer* buffer = at.buffer != nullptr ? at.buffer->bound(d3d11::BufferUse::Geometry) : nullptr;
            ctx->IASetIndexBuffer(buffer, op.w[1] == 4u ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, static_cast<UINT>(at.offset));
            break;
        }
        case gpu::DrawOp::Kind::DrawIndexed:
            ++drawn;
            trace_draw(index, "indexed", op.w[0], op.w[1]);
            apply_tint(drawn - 1u, op.w[0]);
            if (skipped(op.w[0])) {
                break;
            }
            timing_begin("indexed", op.w[0], op.w[1]);
            ctx->DrawIndexedInstanced(op.w[0], op.w[1], op.w[2], static_cast<INT>(op.w[3]), 0u);
            timing_end();
            break;
        case gpu::DrawOp::Kind::Draw:
            ++drawn;
            trace_draw(index, "arrays", op.w[0], op.w[1]);
            apply_tint(drawn - 1u, op.w[0]);
            if (skipped(op.w[0])) {
                break;
            }
            timing_begin("arrays", op.w[0], op.w[1]);
            ctx->DrawInstanced(op.w[0], op.w[1], op.w[2], 0u);
            timing_end();
            break;
        case gpu::DrawOp::Kind::Arrays:
            break;  // never recorded: no arrays on Direct3D 11
        }
    }
    {
        // The first flushes, then every 300th: draws issued, and the constant bindings that fell back to an empty slot.
        if (flush_marks) {
            stamp_pass(current_pass_);
        }
        if (timing_on) {
            ctx->End(timing_disjoint.Get());
            ctx->Flush();
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
            while (ctx->GetData(timing_disjoint.Get(), &disjoint, sizeof(disjoint), 0u) != S_OK) {
                SwitchToThread();
            }
            double total_ms = 0.0;
            for (std::size_t i = 0; i < timings.size(); ++i) {
                UINT64 began = 0u, ended = 0u;
                while (ctx->GetData(timings[i].before.Get(), &began, sizeof(began), 0u) != S_OK) {
                    SwitchToThread();
                }
                while (ctx->GetData(timings[i].after.Get(), &ended, sizeof(ended), 0u) != S_OK) {
                    SwitchToThread();
                }
                const double ms = disjoint.Disjoint ? -1.0 : static_cast<double>(ended - began) * 1000.0 / static_cast<double>(disjoint.Frequency);
                total_ms += ms > 0.0 ? ms : 0.0;
                std::cout << "[draw-time] flush " << timed_flushes << " draw " << i << ": " << ms << " ms | " << timings[i].what << '\n';
            }
            std::cout << "[draw-time] flush " << timed_flushes << " total " << total_ms << " ms over " << timings.size() << " draws\n";
        }
        static std::uint64_t flushes = 0u, total = 0u, big = 0u;
        total += drawn;
        device.diag.draws += drawn;
        device.diag.flushes += drawn != 0u ? 1u : 0u;
        // Also the first 60 flushes of 20 draws or more: how many draws a scene's passes hold.
        const bool big_flush = drawn >= 20u && big < 60u;
        big += big_flush ? 1u : 0u;
        if (drawn != 0u && (flushes < 12u || flushes % 30u == 0u || big_flush)) {
            const d3d11::Context::Diagnostics& d = device.diag;
            LARGE_INTEGER frequency;
            QueryPerformanceFrequency(&frequency);
            const auto ms = [&](std::uint64_t ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(frequency.QuadPart); };
            std::cout << "[draws] flush " << flushes << ": " << drawn << " draws (" << total << " in all), places " << d.places << " (failed "
                      << d.place_failures << "), windows " << d.windows << " (failed " << d.window_failures << "), uploads " << d.uploads
                      << " (" << d.upload_bytes / 1024u << " KB), textures made " << d.textures_made << " (filled " << d.textures_filled
                      << "), views written " << d.views_written << " released " << d.views_released << ", table slots " << d.table_slots
                      << " (missed " << d.table_missed << "), tables run " << d.tables_run << " (slots with a texture " << d.run_real << ", with the null texture " << d.run_null << "), constants path " << device.caps().path << " (offset binds " << d.offset_binds
                      << "); ms in uploads " << ms(d.upload_ticks) << ", binds " << ms(d.bind_ticks) << " (places " << ms(d.place_ticks) << ", windows " << ms(d.window_ticks) << ")"
                      << ", present " << ms(d.present_ticks) << "; upload_written: lock " << ms(d.lock_ticks) << ", GetWriteWatch "
                      << ms(d.watch_ticks) << " over " << d.buffers_watched << " buffers (" << d.bytes_watched / (1024u * 1024u)
                      << " MB); fence waits " << ms(d.wait_ticks) << '\n';
        }
        if (drawn != 0u) {
            ++flushes;
        }
    }
    pass_ops_.clear();
}

std::size_t RendererD3D11::write_roots(std::size_t from, bool carried) {
    std::size_t roots = carried ? 1u : 0u;
    for (std::size_t i = from; i < pass_ops_.size(); ++i) {
        roots += pass_ops_[i].kind == gpu::DrawOp::Kind::Root ? 1u : 0u;
    }
    if (roots == 0u) {
        return pass_ops_.size();
    }
    static_assert(sizeof(gpu::DrawRoot) <= 256u);
    d3d11::Context& device = d3d11::Context::get();
    roots = std::min(roots, d3d11::Context::kConstantRingBytes / 4u / 256u);
    d3d11::Context::ConstantPlace place;
    std::byte* const base = device.begin_constants(roots * 256u, place);
    if (base == nullptr) {
        root_buffer_.Reset();  // no roots this pass (the device is lost): its draws read none
        return pass_ops_.size();
    }
    root_buffer_ = place.buffer;
    std::size_t put_count = 0u;
    const auto put = [&](const void* words) {
        std::memcpy(base + put_count * 256u, words, sizeof(gpu::DrawRoot));
        return place.first + static_cast<UINT>(put_count++) * 16u;
    };
    if (carried) {
        root_carried_first_ = put(&root_carried_);
    }
    std::size_t i = from;
    for (; i < pass_ops_.size(); ++i) {
        if (pass_ops_[i].kind != gpu::DrawOp::Kind::Root) {
            continue;
        }
        if (put_count == roots) {
            break;
        }
        root_first_[i] = put(pass_ops_[i].w);
        std::memcpy(&root_carried_, pass_ops_[i].w, sizeof(gpu::DrawRoot));
    }
    device.end_constants();
    return i;
}

// A chunk of a recorded pass replayed inline, as the walker would have drawn it.
void RendererD3D11::replay_draws(std::uint8_t aux, const gpu::DrawOp* ops, std::size_t count) {
    set_draw_aux(aux);
    gpu::replay_ops(encoder_, ops, count, [](const gpu::TextureArrays&) {});
}

void RendererD3D11::utility_draw(Utility shader, ID3D11ShaderResourceView* source, const void* constants, std::size_t constant_bytes,
                                 const D3D11_VIEWPORT& viewport, const gpu::Rect& rect, std::uint8_t write_mask, DepthUse depth) {
    flush_draws();
    ID3D11DeviceContext* const ctx = context();
    if (constants != nullptr && constant_bytes != 0u) {
        d3d11::bind_place(ctx, d3d11::kPixelConstants, 0u,
                          d3d11::Context::get().put_constants(constants, std::min<std::size_t>(constant_bytes, 256u)));
    }
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(full_screen_vs_.Get(), nullptr, 0u);
    ctx->PSSetShader(utility_ps_[static_cast<std::size_t>(shader)].Get(), nullptr, 0u);
    ctx->PSSetShaderResources(0u, 1u, &source);
    ID3D11SamplerState* const sampler = linear_clamp_.Get();
    ctx->PSSetSamplers(0u, 1u, &sampler);
    ctx->RSSetState(utility_raster_.Get());
    ctx->RSSetViewports(1u, &viewport);
    const D3D11_RECT scissor{rect.left, rect.top, rect.right, rect.bottom};
    ctx->RSSetScissorRects(1u, &scissor);
    ctx->OMSetBlendState(write_masks_[write_mask & 0xFu].Get(), nullptr, 0xFFFFFFFFu);
    ctx->OMSetDepthStencilState(depth_uses_[static_cast<std::size_t>(depth)].Get(), 0u);
    ctx->Draw(3u, 0u);
    // What the draws bound is bound again by the next ones; t0 lets go of the source (it may be a target next).
    ID3D11ShaderResourceView* const none = nullptr;
    ctx->PSSetShaderResources(0u, 1u, &none);
    reset_draw_bindings();
}

// ---- samplers and tables ----

ID3D11SamplerState* RendererD3D11::sampler_for(const SamplerKey& key, const RenderConfig& cfg) {
    const SamplerCacheKey cache_key{key, sampler_config_key(cfg)};
    if (const auto it = samplers_.find(cache_key); it != samplers_.end()) {
        return it->second.Get();
    }
    // renderer_d3d12.cpp build_sampler_desc_from_key, field for field.
    const auto wrap = [](std::uint32_t mode) {
        switch (mode) {
        case 0: return D3D11_TEXTURE_ADDRESS_CLAMP;
        case 2: return D3D11_TEXTURE_ADDRESS_MIRROR;
        default: return D3D11_TEXTURE_ADDRESS_WRAP;
        }
    };
    const float cfg_bias = static_cast<float>(std::clamp(cfg.texture_lod_bias, 0u, 8u)) * 0.5f;
    const unsigned anisotropy = std::clamp(cfg.anisotropic_filtering, 1u, 16u);
    const bool mag_linear = (key.filter & 16u) != 0u;
    const std::uint32_t minf = (key.filter >> 5u) & 7u;
    const bool min_linear = minf >= 4u;
    const bool authored = (key.filter & kSamplerAuthoredLevels) != 0u;
    const bool no_anisotropy = (minf & 3u) == 3u || authored;
    const unsigned mip_mode = (minf & 3u) == 3u ? 2u : minf & 3u;
    const bool use_anisotropic = anisotropy > 1u && mip_mode != 0u && min_linear && mag_linear && !no_anisotropy;
    D3D11_SAMPLER_DESC desc{};
    desc.Filter = use_anisotropic ? D3D11_FILTER_ANISOTROPIC
                                  : D3D11_ENCODE_BASIC_FILTER(min_linear ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT,
                                                              mag_linear ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT,
                                                              mip_mode == 2u ? D3D11_FILTER_TYPE_LINEAR : D3D11_FILTER_TYPE_POINT,
                                                              false);
    desc.AddressU = wrap(key.filter & 3u);
    desc.AddressV = wrap((key.filter >> 2u) & 3u);
    desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MipLODBias = std::clamp(key.lod_bias + (authored ? 0.0f : cfg_bias), D3D11_MIP_LOD_BIAS_MIN, D3D11_MIP_LOD_BIAS_MAX);
    desc.MaxAnisotropy = use_anisotropic ? anisotropy : 1u;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (mip_mode != 0u) {
        desc.MinLOD = key.min_lod;
        desc.MaxLOD = key.max_lod > key.min_lod ? key.max_lod : key.min_lod;
    }
    d3d11::ComPtr<ID3D11SamplerState> made;
    if (FAILED(d3d11::Context::get().device()->CreateSamplerState(&desc, &made))) {
        throw std::runtime_error("[samplers] a sampler could not be made");
    }
    ID3D11SamplerState* const raw = made.Get();
    samplers_.emplace(cache_key, std::move(made));
    return raw;
}

// A draw's table, as many maps as d3d11::kBoundTableSlots, the rest the null texture.
void RendererD3D11::write_table(d3d11::BoundTable& table, const TextureHandle* handles, unsigned count, const TextureStore& cache) {
    const TextureBackend& backend = cache.backend();
    for (unsigned m = 0; m < d3d11::kBoundTableSlots; ++m) {
        const bool bound = m < count && handles[m].resource != nullptr;
        table.items[m] = bound ? backend.view_at(handles[m].srv_index) : backend.null_view();
        if (bound) {
            // A slot that names a texture but whose view is not registered (yet) reads the null texture: black.
            d3d11::Context::Diagnostics& diagnostics = d3d11::Context::get().diag;
            ++diagnostics.table_slots;
            diagnostics.table_missed += table.items[m] == static_cast<void*>(backend.null_view()) ? 1u : 0u;
        }
    }
    table.count = d3d11::kBoundTableSlots;
}

gpu::Table RendererD3D11::texture_table_for(const TextureHandle* handles, unsigned count, const TextureStore& cache) {
    Frame& frame = *frame_;
    if (frame.tables_used == frame.tables.size()) {
        frame.tables.emplace_back();
    }
    d3d11::BoundTable& table = frame.tables[frame.tables_used++];
    write_table(table, handles, count, cache);
    return gpu::Table{reinterpret_cast<std::uint64_t>(&table)};
}

gpu::Table RendererD3D11::persistent_texture_table(const TextureHandle* handles, unsigned count, const TextureStore& cache,
                                                   gpu::Table old) {
    const std::uint64_t completed = completed_fence_value();
    std::erase_if(retired_tables_, [&](const RetiredTable& retired) {
        if (retired.fence > completed) {
            return false;
        }
        free_tables_.push_back(retired.table);
        return true;
    });
    if (old.ptr != 0u) {
        retire_texture_table(old);
    }
    d3d11::BoundTable* table = nullptr;
    if (!free_tables_.empty()) {
        table = free_tables_.back();
        free_tables_.pop_back();
    } else {
        persistent_tables_.push_back(std::make_unique<d3d11::BoundTable>());
        table = persistent_tables_.back().get();
    }
    write_table(*table, handles, count, cache);
    return gpu::Table{reinterpret_cast<std::uint64_t>(table)};
}

// A table is only names (the views it holds are the store's): it is free again once the draws that bound it are recorded.
// Kept until the GPU is past them all the same, as the other renderers keep theirs.
void RendererD3D11::retire_texture_table(gpu::Table table) {
    retired_tables_.push_back({reinterpret_cast<d3d11::BoundTable*>(table.ptr), last_submitted_ + 1u});
}

// A bound table's samplers; the maps past `count` read the default sampler.
gpu::Table RendererD3D11::sampler_table_for(const SamplerKey* keys, unsigned count) {
    if (count == 0u) {
        return default_sampler_table_;
    }
    const RenderConfig cfg = get_render_config();
    SamplerTableKey table_key = make_sampler_table_key(keys, count, cfg);
    if (const auto it = sampler_tables_.find(table_key); it != sampler_tables_.end()) {
        return gpu::Table{reinterpret_cast<std::uint64_t>(it->second.get())};
    }
    auto table = std::make_unique<d3d11::BoundTable>();
    for (unsigned i = 0; i < d3d11::kBoundTableSlots; ++i) {
        table->items[i] = sampler_for(i < count ? keys[i] : kDefaultSamplerKey, cfg);
    }
    table->count = d3d11::kBoundTableSlots;
    const gpu::Table made{reinterpret_cast<std::uint64_t>(table.get())};
    sampler_tables_.emplace(std::move(table_key), std::move(table));
    return made;
}

// Between frames: the samplers made again when the settings change, which also makes the walker ask for its tables again.
void RendererD3D11::reset_sampler_frame() {
    const RenderConfig cfg = get_render_config();
    const std::uint32_t config = sampler_config_key(cfg);
    if (default_sampler_table_.ptr != 0u && config == sampler_config_) {
        return;
    }
    std::array<SamplerKey, d3d11::kBoundTableSlots> keys{};
    keys.fill(kDefaultSamplerKey);
    default_sampler_table_ = sampler_table_for(keys.data(), d3d11::kBoundTableSlots);
    sampler_config_ = config;
    ++sampler_generation_;
}

gpu::Address RendererD3D11::zero_stream(std::uint32_t bytes) {
    if (bytes > zero_stream_bytes_) {
        // Frames in flight read the old one: it goes with them.
        if (zero_vertices_) {
            frames_[frame_slot_].retired_buffers.push_back(std::move(zero_vertices_));
        }
        zero_stream_bytes_ = std::max(bytes, 1u << 16u);
        UploadBuffer memory = gpu::create_upload_memory(device(), zero_stream_bytes_, "zero stream");
        if (!memory) {
            zero_stream_bytes_ = 0u;
            allocation_failed("the zero stream");
        }
        std::memset(memory.cpu, 0, zero_stream_bytes_);
        zero_vertices_ = std::move(memory.buffer);
        zero_stream_address_ = memory.gpu;
    }
    return zero_stream_address_;
}

// ---- present ----

// The picture as the window shows it: black, then the picture in its content rectangle.
void RendererD3D11::draw_presented_picture(ID3D11RenderTargetView* target, const d3d11::Texture& picture, unsigned width,
                                           unsigned height, const galaxy::ContentViewport& content) {
    ID3D11DeviceContext* const ctx = context();
    constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx->ClearRenderTargetView(target, kBlack);
    if (present_black_) {
        return;
    }
    ctx->OMSetRenderTargets(1u, &target, nullptr);
    const D3D11_VIEWPORT viewport{static_cast<float>(content.left), static_cast<float>(content.top),
                                  static_cast<float>(content.width), static_cast<float>(content.height), 0.0f, 1.0f};
    if (post_.ready()) {
        post_.record(ctx, picture, width, height, target, viewport);
        reset_draw_bindings();
        return;
    }
    // The plain blit: the picture's own rectangle (its texture may be larger) stretched over the content rectangle.
    (void)width;
    (void)height;
    utility_draw(Utility::Blit, picture.view.Get(), nullptr, 0u, viewport,
                 gpu::rect(content.left, content.top, content.left + content.width, content.top + content.height));
}

bool RendererD3D11::present(const DisplayTexture* source, bool capture_backbuffer, bool black) {
    const GpuPassScope scope{*this, GpuPass::Present};
    present_black_ = black;
    if (source == nullptr || !source->texture) {
        throw std::runtime_error("present requested without a valid display picture blit source");
    }
    end_scene_pass();
    surface_lock_ = std::unique_lock<std::timed_mutex>(host_window::surface_use);
    if (swap_dirty_ || !swap_chain_ || !backbuffer_rtv_ || host_window::surface_withdrawn.load(std::memory_order_acquire)) {
        surface_lock_ = {};
        return false;  // followed at the next frame boundary
    }
    const auto aspect = galaxy::latched_display_aspect();
    const auto content_aspect =
        galaxy::presentation_content_aspect(aspect ? aspect->content_aspect : galaxy::kDesignContentAspect, source->prerecorded_movie);
    const int bb_w = static_cast<int>(swap_width_);
    const int bb_h = static_cast<int>(swap_height_);
    galaxy::ContentViewport content = galaxy::fit_content_viewport(bb_w, bb_h, content_aspect);
    if (content.width <= 0 || content.height <= 0) {
        content = galaxy::ContentViewport{0, 0, bb_w, bb_h};
    }
    (void)galaxy::g_presentation_content.publish(bb_w, bb_h, content);
    if (capture_backbuffer && !present_black_) {
        // A test snapshot also keeps the picture itself, before it is scaled to the window.
        static_cast<void>(debug_copy_selected_display_to_readback(*source));
    }
    draw_presented_picture(backbuffer_rtv_.Get(), *source->texture, source->width, source->height, content);
    // The swap chain's buffer is not bound past here: the flip model takes it at present.
    context()->OMSetRenderTargets(0u, nullptr, nullptr);
    presented_ = true;
    host_window::native_settings_present();
    reset_draw_bindings();
    // A test capture of the presented picture: the buffer as drawn, copied before the present takes it.
    if (capture_backbuffer && !present_black_ && !backbuffer_capture_path_.empty()) {
        d3d11::ComPtr<ID3D11Texture2D> buffer;
        if (SUCCEEDED(swap_chain_->GetBuffer(0u, IID_PPV_ARGS(&buffer)))) {
            D3D11_TEXTURE2D_DESC desc{};
            buffer->GetDesc(&desc);
            d3d11::ComPtr<ID3D11Texture2D> staging = capture_staging(desc.Width, desc.Height, desc.Format);
            if (staging) {
                context()->CopyResource(staging.Get(), buffer.Get());
                captures_.recorded({std::move(staging), 0u, backbuffer_capture_path_, desc.Width, desc.Height, 0u,
                                    desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM ? Captures::Form::TenBit : Captures::Form::Rgba8});
                return true;
            }
        }
    }
    return false;
}

}  // namespace galaxy::render
