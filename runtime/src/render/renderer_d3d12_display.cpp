// svc.display's pictures with Direct3D 12 (render_core.h says what the five calls do, core/display_walk.cpp who calls them
// and when). Each output has a swap chain and a set of targets of its own. While one is drawn its set stands where the
// scene's stands, so every pass of the frame works on it unchanged, and the scene's set waits aside, untouched.
//
// Nothing here waits for the card or a screen: a chain is resized, or let go, once the card is past the output's last
// submission, a present is made without waiting, and a picture whose chain has no image free is not drawn.
#include "galaxy/render/renderer_d3d12.h"

#include "barriers_d3d12.h"
#include "galaxy/content_viewport.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/mod_post.h"
#include "galaxy/render/post_process.h"
#include "galaxy/render/streamline_bridge.h"
#include "galaxy/render/texture_store.h"

#pragma warning(push, 0)
#include <dxgi1_6.h>
#pragma warning(pop)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

namespace galaxy::render {
namespace {

constexpr unsigned kDisplayBuffers = 3u;
constexpr unsigned kDisplayLatency = 2u;
// A chain whose latency object stays unsignalled this long is presented to anyway, without waiting: a window the
// compositor does not show (covered, or never shown) takes no picture off its queue.
constexpr double kLatencyGivenUpMs = 250.0;

void display_check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[96];
        std::snprintf(text, sizeof(text), "[RendererD3D12] display %s HRESULT=0x%08lX", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
}

[[nodiscard]] bool device_lost_answer(HRESULT hr) noexcept {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
}

}  // namespace

struct RendererD3D12::DisplayOutput {
    // The chain, on the output's window.
    ComPtr<IDXGIFactory4> factory;  // its own: a factory keeps one window's association
    ComPtr<IDXGISwapChain3> chain;
    std::array<ComPtr<ID3D12Resource>, kDisplayBuffers> buffers;
    ComPtr<ID3D12DescriptorHeap> buffer_views;
    HANDLE latency = nullptr;
    bool credit = false;  // the latency object let one present through, not made yet
    bool tearing = false;
    bool refused = false;  // the window took no chain: said once, and asked again only for another window
    void* window = nullptr;
    unsigned width = 0u, height = 0u;
    std::int64_t presented_qpc = 0;
    std::uint64_t fence = 0u;  // the last submission that drew into this output's chain or targets
    std::uint64_t drawn_frame = ~std::uint64_t{0};

    // The targets, each member in the place of the renderer's own of the same name while the output is drawn.
    SceneTargetSet scene, alt, wide, layer2d;
    ComPtr<ID3D12DescriptorHeap> scene_rtv, scene_dsv, alt_rtv, alt_dsv, wide_rtv, layer2d_rtv, layer2d_base_rtv;
    ComPtr<ID3D12Resource> layer2d_base, upscaled;
    std::uint64_t output_used = 0u, wide_used = 0u, layer_used = 0u, upscaled_used = 0u;
    camera::MeterClock clock;
    PostProcessor::Targets post;
    AmbientOcclusion::Targets ao;
    GameBloom::Targets bloom;
    SceneCamera::Targets eye;
    bool eye_in = false;  // the camera's was traded in
    FrameMap made_scene{};
    unsigned made_samples = 0u;
    bool made_float = false;

    // This picture's.
    D3D12_VIEWPORT fitted{};
    std::uint32_t clear = 0u;
    bool shown = false;
    double gpu_ms = 0.0;

    ~DisplayOutput() {
        if (latency != nullptr) {
            CloseHandle(latency);
        }
    }
    void release_chain() noexcept {
        for (auto& buffer : buffers) {
            buffer.Reset();
        }
        if (latency != nullptr) {
            CloseHandle(latency);
            latency = nullptr;
        }
        chain.Reset();
        factory.Reset();
        credit = false;
        window = nullptr;
        width = height = 0u;
    }
};

struct RendererD3D12::DisplayOutputs {
    std::array<DisplayOutput, display::kOutputs> output;
    std::uint32_t current = 0u;

    // The card's time for each output's pictures: two marks a slot and output, read once the submission is past.
    ComPtr<ID3D12QueryHeap> times;
    ComPtr<ID3D12Resource> times_read;
    std::array<std::array<std::uint64_t, display::kOutputs>, kFramesInFlight> times_fence{};

    // What the main screen's frames keep in the renderer's own members, aside while a display is drawn.
    struct Kept {
        FrameMap content_output, upscale_output, scene_extent, scene_rectangle, shot_output;
        bool light_scene, scene_temporal, scene_motion, vis_scene, reactive_scene, layer_window, water_vis_drawn;
        bool output_scene_active, wide_live, layer2d_live, scene_drawn;
        core::AoMisses ao_misses;
        PostProcessSettings post;
    } kept{};
};

bool RendererD3D12::display_swap_chain(DisplayOutput& display, const display::Target& target) {
    const UINT width = target.surface.width;
    const UINT height = target.surface.height;
    if (width == 0u || height == 0u || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
        return false;
    }
    const bool other_window = display.window != target.surface.native;
    if (display.chain && !other_window && display.width == width && display.height == height) {
        return true;
    }
    if (display.refused && !other_window) {
        return false;
    }
    // The card may still write the chain's buffers: asked again at the next picture, never waited for.
    if (display.chain && completed_fence_value() < display.fence) {
        return false;
    }
    const auto buffers = [&] {
        D3D12_CPU_DESCRIPTOR_HANDLE view = display.buffer_views->GetCPUDescriptorHandleForHeapStart();
        const UINT stride = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        for (unsigned i = 0; i < kDisplayBuffers; ++i) {
            if (FAILED(display.chain->GetBuffer(i, IID_PPV_ARGS(&display.buffers[i])))) {
                return false;
            }
            device_->CreateRenderTargetView(display.buffers[i].Get(), nullptr, view);
            view.ptr += stride;
        }
        return true;
    };
    const auto refuse = [&](const char* what, HRESULT hr) {
        if (device_lost_answer(hr)) {
            display_check(hr, what);
        }
        std::fprintf(stderr, "[display] output %u: no swap chain (%s 0x%08lX)\n", target.output, what,
                     static_cast<unsigned long>(hr));
        display.release_chain();
        display.window = target.surface.native;
        display.refused = true;
        return false;
    };
    if (display.chain && !other_window) {
        for (auto& buffer : display.buffers) {
            buffer.Reset();
        }
        const HRESULT hr = display.chain->ResizeBuffers(
            kDisplayBuffers, width, height, kBackbufferFormat,
            DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (display.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u));
        if (FAILED(hr) || !buffers()) {
            return refuse("ResizeBuffers", FAILED(hr) ? hr : E_FAIL);
        }
    } else {
        display.release_chain();
        display.refused = false;
        HRESULT hr = dxgi_factory_->QueryInterface(IID_PPV_ARGS(&display.factory));
        ComPtr<IDXGIFactory4> own;
        using CreateFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
        const HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
        const auto create = dxgi != nullptr ? reinterpret_cast<CreateFactory2>(GetProcAddress(dxgi, "CreateDXGIFactory2")) : nullptr;
        if (create != nullptr && SUCCEEDED(create(0u, IID_PPV_ARGS(&own)))) {
            display.factory = own;
        }
        BOOL tearing = FALSE;
        ComPtr<IDXGIFactory5> factory5;
        display.tearing = SUCCEEDED(display.factory.As(&factory5)) &&
                          SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))) &&
                          tearing;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.BufferCount = kDisplayBuffers;
        desc.Width = width;
        desc.Height = height;
        desc.Format = kBackbufferFormat;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.SampleDesc.Count = 1;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (display.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u);
        ComPtr<IDXGISwapChain1> made;
        // On the queue itself: Streamline's presents are the main window's.
        const HWND window = static_cast<HWND>(target.surface.native);
        hr = display.factory->CreateSwapChainForHwnd(streamline::native_queue(queue_.Get()), window, &desc, nullptr, nullptr, &made);
        if (FAILED(hr) || FAILED(made.As(&display.chain))) {
            return refuse("CreateSwapChainForHwnd", FAILED(hr) ? hr : E_NOINTERFACE);
        }
        (void)display.factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        (void)display.chain->SetMaximumFrameLatency(kDisplayLatency);
        display.latency = display.chain->GetFrameLatencyWaitableObject();
        if (!display.buffer_views) {
            D3D12_DESCRIPTOR_HEAP_DESC heap{};
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            heap.NumDescriptors = kDisplayBuffers;
            display_check(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&display.buffer_views)), "view heap");
        }
        if (!buffers()) {
            return refuse("GetBuffer", E_FAIL);
        }
        display.window = target.surface.native;
    }
    display.width = width;
    display.height = height;
    return true;
}

void RendererD3D12::display_swap_targets(DisplayOutput& display) noexcept {
    std::swap(scene_set_, display.scene);
    std::swap(alt_scene_, display.alt);
    std::swap(alt_scene_rtv_heap_, display.alt_rtv);
    std::swap(alt_scene_dsv_heap_, display.alt_dsv);
    std::swap(hdr_scene_scene_, display.wide);
    std::swap(hdr_scene_rtv_heap_, display.wide_rtv);
    std::swap(layer2d_set_, display.layer2d);
    std::swap(layer2d_rtv_heap_, display.layer2d_rtv);
    std::swap(layer2d_base_, display.layer2d_base);
    std::swap(layer2d_base_rtv_heap_, display.layer2d_base_rtv);
    std::swap(upscaled_, display.upscaled);
    std::swap(output_scene_used_step_, display.output_used);
    std::swap(wide_scene_used_step_, display.wide_used);
    std::swap(layer2d_used_step_, display.layer_used);
    std::swap(upscaled_used_step_, display.upscaled_used);
    std::swap(camera_clock_, display.clock);
    post_process_.swap_targets(display.post);
    ambient_occlusion_.swap_targets(display.ao);
    game_bloom_.swap_targets(display.bloom);
    live_ = &scene_set_;
}

bool RendererD3D12::begin_display(const display::Target& target, const NebulaOutputPicture& picture) {
    // Between frames only, after the first one (its slot and rings are the ones gone on with).
    if (device_gone_ || !device_ || display_in_ || frame_index_ == 0u || pass_list_open_ || target_pass_active_ ||
        target.output >= display::kOutputs || !live_->color) {
        return false;
    }
    if (!displays_) {
        displays_ = std::make_shared<DisplayOutputs>();
    }
    DisplayOutputs& all = *displays_;
    DisplayOutput& display = all.output[target.output];
    if (display.drawn_frame == frame_index_) {
        return false;
    }
    const std::uint64_t completed = completed_fence_value();
    for (unsigned slot = 0; slot < kFramesInFlight; ++slot) {
        std::uint64_t& fence = all.times_fence[slot][target.output];
        if (fence == 0u || completed < fence || !all.times_read || timestamp_frequency_ == 0u) {
            continue;
        }
        fence = 0u;
        const SIZE_T at = static_cast<SIZE_T>(slot * display::kOutputs + target.output) * 2u * sizeof(std::uint64_t);
        const D3D12_RANGE range{at, at + 2u * sizeof(std::uint64_t)};
        void* mapped = nullptr;
        if (SUCCEEDED(all.times_read->Map(0, &range, &mapped))) {
            const auto* ticks = reinterpret_cast<const std::uint64_t*>(static_cast<const std::byte*>(mapped) + at);
            if (ticks[1] >= ticks[0]) {
                const double ms = static_cast<double>(ticks[1] - ticks[0]) * 1000.0 / static_cast<double>(timestamp_frequency_);
                display.gpu_ms = display.gpu_ms == 0.0 ? ms : display.gpu_ms + 0.2 * (ms - display.gpu_ms);
            }
            const D3D12_RANGE none{0, 0};
            all.times_read->Unmap(0, &none);
        }
    }
    if (!display_swap_chain(display, target)) {
        return false;
    }
    // A window never shown (a test's hidden run) takes no picture off its queue: nothing to wait for.
    if (display.latency != nullptr && !display.credit && IsWindowVisible(static_cast<HWND>(target.surface.native))) {
        if (WaitForSingleObjectEx(display.latency, 0u, FALSE) == WAIT_OBJECT_0) {
            display.credit = true;
        } else if (display.presented_qpc != 0 &&
                   static_cast<double>(galaxy::qpc_now() - display.presented_qpc) * 1000.0 /
                           static_cast<double>(galaxy::qpc_frequency()) < kLatencyGivenUpMs) {
            return false;  // its queue is full: the next picture
        }
    }

    const double aspect = picture.width != 0u && picture.height != 0u
                              ? static_cast<double>(picture.width) / static_cast<double>(picture.height)
                              : static_cast<double>(display.width) / static_cast<double>(display.height);
    galaxy::ContentViewport fitted =
        galaxy::fit_content_viewport(static_cast<int>(display.width), static_cast<int>(display.height), aspect);
    if (fitted.width <= 0 || fitted.height <= 0) {
        fitted = {0, 0, static_cast<int>(display.width), static_cast<int>(display.height)};
    }
    const float scale = picture.resolution_scale > 0.0f ? std::clamp(picture.resolution_scale, 0.25f, 2.0f) : 1.0f;
    const auto side = [scale](int fitted_side) {
        return static_cast<unsigned>(std::clamp(std::lround(static_cast<double>(fitted_side) * scale), 1l,
                                                static_cast<long>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)));
    };
    const FrameMap scene(side(fitted.width), side(fitted.height));
    const unsigned samples = live_->msaa.samples;
    const bool new_set = !display.scene.color || display.made_scene != scene || display.made_samples != samples ||
                         display.made_float != float_scene_;
    if (new_set) {
        if (!create_scene_set(display.scene, display.scene_rtv, display.scene_dsv, scene, true, false, samples, float_scene_)) {
            std::fprintf(stderr, "[display] output %u: no targets of %ux%u\n", target.output, scene.width, scene.height);
            display.made_scene = {};
            return false;
        }
        display.made_scene = scene;
        display.made_samples = samples;
        display.made_float = float_scene_;
    }
    if (!all.times && timestamp_frequency_ != 0u) {
        D3D12_QUERY_HEAP_DESC queries{};
        queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        queries.Count = kFramesInFlight * display::kOutputs * 2u;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = queries.Count * sizeof(std::uint64_t);
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateQueryHeap(&queries, IID_PPV_ARGS(&all.times))) ||
            FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                    IID_PPV_ARGS(&all.times_read)))) {
            all.times.Reset();
            all.times_read.Reset();
        }
    }

    // The slot's list again, on the allocator the frame recorded on: no reset of what is in flight, and every ring goes
    // on where the frame stopped.
    display_check(command_list_->Reset(allocators_[frame_slot_].Get(), nullptr), "CommandList Reset");
    frame_lists_.clear();
    if (matrix_ring_.writable()) {
        ComposeRowsD3D12::begin_submission(command_list_.Get(), static_cast<ID3D12Resource*>(matrix_ring_.resource()));
    }
    if (all.times) {
        command_list_->EndQuery(all.times.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                                (frame_slot_ * display::kOutputs + target.output) * 2u);
    }

    all.current = target.output;
    display.drawn_frame = frame_index_;
    display.shown = false;
    display.clear = picture.clear;
    display.fitted = {static_cast<float>(fitted.left), static_cast<float>(fitted.top), static_cast<float>(fitted.width),
                      static_cast<float>(fitted.height), 0.0f, 1.0f};

    DisplayOutputs::Kept& kept = all.kept;
    kept = {content_output_,      upscale_output_, scene_extent_,      scene_rectangle_, shot_output_,
            light_scene_,         scene_temporal_, scene_motion_,      vis_scene_,       reactive_scene_,
            layer_window_,        water_vis_drawn_, output_scene_active_, wide_live_,    layer2d_live_,
            scene_drawn_,         ao_misses_,      post_process_.settings()};
    const bool temporal = temporal_mode();
    if (!display.post.status.initialized) {
        display.post.status = post_process_.status();
    }
    display_swap_targets(display);
    display.eye_in = camera_pass_.ready() && camera_pass_.swap_targets(display.eye);
    display_in_ = true;
    if (temporal && post_process_.ready()) {
        // The main screen's edges are its upscaler's work; a display's are SMAA's.
        PostProcessSettings post = post_process_.settings();
        post.aa = PostProcessSettings::Aa::kSmaa;
        post_process_.apply_settings(post, frame_index_, kFramesInFlight);
    }
    content_output_ = upscale_output_ = FrameMap(static_cast<unsigned>(fitted.width), static_cast<unsigned>(fitted.height));
    scene_extent_ = FrameMap{};  // no dynamic resolution
    scene_rectangle_ = scene;
    shot_output_ = {};
    light_scene_ = scene_temporal_ = scene_motion_ = vis_scene_ = reactive_scene_ = false;
    layer_window_ = water_vis_drawn_ = output_scene_active_ = wide_live_ = layer2d_live_ = false;
    set_mod_post_motion(false);

    srv_ring_.forget_bound();  // the list was reset: it has no heaps
    srv_ring_.bind(command_list_.Get());
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    encoder_.attach(command_list_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0u;
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(command_list_.Get());
    }
    bind_scene();
    if (new_set) {
        clear_scene(0x000000FFu, true, true);
    }
    return true;
}

void RendererD3D12::show_display() {
    if (!display_in_) {
        return;
    }
    DisplayOutput& display = displays_->output[displays_->current];
    if (wide_live_) {
        end_wide_scene();
    }
    end_layer_2d();
    resolve_scene(false, true);
    const UINT index = display.chain->GetCurrentBackBufferIndex();
    ID3D12Resource* const buffer = display.buffers[index].Get();
    D3D12_CPU_DESCRIPTOR_HANDLE view = display.buffer_views->GetCPUDescriptorHandleForHeapStart();
    view.ptr += static_cast<SIZE_T>(index) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12Resource* const source = live_->color.Get();
    BarriersD3D12 uses{command_list_.Get()};
    uses.texture(buffer, gpu::Use::Present, gpu::Use::ColorWrite);
    uses.texture(source, gpu::Use::ColorWrite, gpu::Use::PixelRead);
    uses.issue();
    const std::uint32_t c = display.clear;
    const float clear[4] = {static_cast<float>(c >> 24u & 0xFFu) / 255.0f, static_cast<float>(c >> 16u & 0xFFu) / 255.0f,
                            static_cast<float>(c >> 8u & 0xFFu) / 255.0f, 1.0f};
    command_list_->ClearRenderTargetView(view, clear, 0u, nullptr);
    command_list_->OMSetRenderTargets(1, &view, FALSE, nullptr);
    srv_ring_.bind(command_list_.Get());
    const D3D12_VIEWPORT& fitted = display.fitted;
    if (post_process_.ready()) {
        // The float scene (HDR output) comes down to SDR as a capture of the main screen does.
        post_process_.record(command_list_.Get(), srv_ring_, source, live_->map.width, live_->map.height, view, fitted,
                             frame_index_, kFramesInFlight, float_scene_ ? capture_output(hdr_output_) : PostOutput{});
    } else {
        record_plain_blit(source, view, fitted);
    }
    BarriersD3D12 back{command_list_.Get()};
    back.texture(source, gpu::Use::PixelRead, gpu::Use::ColorWrite);
    back.issue();
    if (!next_backbuffer_capture_path_.empty()) {
        // A test's: the picture without the bars.
        const UINT left = static_cast<UINT>(fitted.TopLeftX), top = static_cast<UINT>(fitted.TopLeftY);
        const UINT width = static_cast<UINT>(fitted.Width), height = static_cast<UINT>(fitted.Height);
        const UINT pitch = (width * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
        CaptureReadback readback = capture_readback(static_cast<UINT64>(pitch) * height, L"display capture");
        BarriersD3D12 copy{command_list_.Get()};
        copy.texture(buffer, gpu::Use::ColorWrite, gpu::Use::CopySource);
        copy.issue();
        D3D12_TEXTURE_COPY_LOCATION from{}, to{};
        from.pResource = buffer;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource = readback.buffer.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint.Format = kBackbufferFormat;
        to.PlacedFootprint.Footprint.Width = width;
        to.PlacedFootprint.Footprint.Height = height;
        to.PlacedFootprint.Footprint.Depth = 1;
        to.PlacedFootprint.Footprint.RowPitch = pitch;
        const D3D12_BOX box{left, top, 0u, left + width, top + height, 1u};
        command_list_->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
        copy.undo();
        captures_.recorded({std::move(readback), 0u, next_backbuffer_capture_path_, width, height, pitch, Captures::Form::Rgba8});
        next_backbuffer_capture_path_.clear();
    }
    BarriersD3D12 shown{command_list_.Get()};
    shown.texture(buffer, gpu::Use::ColorWrite, gpu::Use::Present);
    shown.issue();
    command_list_->SetGraphicsRootSignature(root_signature_.Get());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;
    display.shown = true;
}

bool RendererD3D12::end_display() {
    if (!display_in_) {
        return false;
    }
    DisplayOutputs& all = *displays_;
    DisplayOutput& display = all.output[all.current];
    if (wide_live_) {
        end_wide_scene();
    }
    end_output_scene();
    if (all.times) {
        const UINT first = (frame_slot_ * display::kOutputs + all.current) * 2u;
        command_list_->EndQuery(all.times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first + 1u);
        command_list_->ResolveQueryData(all.times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first, 2u, all.times_read.Get(),
                                        static_cast<UINT64>(first) * sizeof(std::uint64_t));
    }
    srv_ring_.flush();
    for (ComPtr<ID3D12DescriptorHeap>& replaced : srv_ring_.take_replaced()) {
        retire_ring_.retire(frame_slot_, std::move(replaced), 0u, core::RetireRing::Release::Worker);
    }
    display_check(command_list_->Close(), "CommandList Close");
    submit_lists_.clear();
    if (mirrored_store_ != nullptr) {
        if (ID3D12CommandList* const acquire = mirrored_store_->backend().submit_uploads(queue_.Get())) {
            submit_lists_.push_back(acquire);
        }
    }
    submit_lists_.insert(submit_lists_.end(), frame_lists_.begin(), frame_lists_.end());
    submit_lists_.push_back(command_list_.Get());
    queue_->ExecuteCommandLists(static_cast<UINT>(submit_lists_.size()), submit_lists_.data());
    // The slot's fence, and the ring segment's: both were written again.
    const std::uint64_t fence = ++next_fence_value_;
    fence_values_[frame_slot_] = fence;
    history_segment_fence_[history_segment_] = fence;
    display.fence = fence;
    if (all.times) {
        all.times_fence[frame_slot_][all.current] = fence;
    }
    display_check(queue_->Signal(fence_.Get(), fence), "Queue Signal");
    captures_.submitted(fence);

    // The main screen's targets and state, as its frame left them.
    const DisplayOutputs::Kept& kept = all.kept;
    if (post_process_.ready()) {
        post_process_.apply_settings(kept.post, frame_index_, kFramesInFlight);
    }
    if (std::exchange(display.eye_in, false)) {
        (void)camera_pass_.swap_targets(display.eye);
    }
    display_swap_targets(display);
    display_in_ = false;
    content_output_ = kept.content_output;
    upscale_output_ = kept.upscale_output;
    scene_extent_ = kept.scene_extent;
    scene_rectangle_ = kept.scene_rectangle;
    shot_output_ = kept.shot_output;
    light_scene_ = kept.light_scene;
    scene_temporal_ = kept.scene_temporal;
    scene_motion_ = kept.scene_motion;
    vis_scene_ = kept.vis_scene;
    reactive_scene_ = kept.reactive_scene;
    layer_window_ = kept.layer_window;
    water_vis_drawn_ = kept.water_vis_drawn;
    output_scene_active_ = kept.output_scene_active;
    wide_live_ = kept.wide_live;
    layer2d_live_ = kept.layer2d_live;
    scene_drawn_ = kept.scene_drawn;
    ao_misses_ = kept.ao_misses;
    set_mod_post_motion(temporal_ != nullptr && temporal_mode());
    invalidate_draw_bindings();
    bound_rt_aux_ = 0xFFu;

    if (!display.shown) {
        return false;
    }
    const HRESULT hr =
        display.chain->Present(0u, DXGI_PRESENT_DO_NOT_WAIT | (display.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u));
    if (device_lost_answer(hr)) {
        display_check(hr, "Present");
    }
    if (FAILED(hr)) {
        return false;  // the queue was full, or the window is going: never the main screen's trouble
    }
    display.credit = false;
    display.presented_qpc = galaxy::qpc_now();
    return true;
}

void RendererD3D12::release_display(DisplayOutput& display) {
    retire_scene_set(display.scene, true);
    retire_scene_set(display.alt, true);
    retire_scene_set(display.wide, false);
    retire_scene_set(display.layer2d, false);
    display.release_chain();
}

bool RendererD3D12::drop_display(std::uint32_t output) {
    if (!displays_ || output >= display::kOutputs) {
        return true;
    }
    DisplayOutput& display = displays_->output[output];
    if (device_gone_ || !device_) {
        return true;
    }
    if (completed_fence_value() < display.fence) {
        return false;
    }
    release_display(display);
    std::destroy_at(&display);  // as never drawn: the next picture makes it all again
    std::construct_at(&display);
    for (auto& slot : displays_->times_fence) {
        slot[output] = 0u;
    }
    return true;
}

double RendererD3D12::display_gpu_ms(std::uint32_t output) const noexcept {
    return displays_ && output < display::kOutputs ? displays_->output[output].gpu_ms : 0.0;
}

}  // namespace galaxy::render
