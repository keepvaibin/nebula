// svc.display's pictures with Direct3D 11 (renderer_d3d12_display.cpp says the plan): a swap chain and a set of targets
// of each output's own, which stand where the scene's stand while the output is drawn.
//
// The immediate context goes on recording after the frame's end. A chain is resized once the card is past the output's
// last picture, a present is made without waiting, and a picture whose chain has no image free is not drawn.
#include "galaxy/render/d3d11/renderer_d3d11.h"

#include "galaxy/content_viewport.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/host_window_win32.h"
#include "galaxy/render/texture_store.h"

#include <dxgi1_5.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace galaxy::render {
namespace {

constexpr unsigned kDisplayBuffers = 3u;
constexpr unsigned kDisplayLatency = 2u;
constexpr double kLatencyGivenUpMs = 250.0;  // renderer_d3d12_display.cpp

[[nodiscard]] bool device_lost_answer(HRESULT hr) noexcept {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
}

}  // namespace

struct RendererD3D11::DisplayOutput {
    d3d11::ComPtr<IDXGISwapChain1> chain;
    d3d11::ComPtr<ID3D11RenderTargetView> view;  // buffer 0
    HANDLE latency = nullptr;
    bool credit = false;
    bool flip = false, tearing = false;
    bool refused = false;
    void* window = nullptr;
    unsigned width = 0u, height = 0u;
    std::int64_t presented_qpc = 0;
    std::uint64_t fence = 0u;  // the first signal after the output's last commands
    std::uint64_t drawn_frame = ~std::uint64_t{0};

    SceneSet scene, wide, alt;
    FrameMap scene_map{}, scene_extent{}, alt_map{}, alt_extent{};
    std::uint64_t wide_used = 0u, output_used = 0u;
    camera::MeterClock clock;
    d3d11::PostProcessor::Targets post;
    d3d11::AmbientOcclusion::Targets ao;
    d3d11::GameBloom::Targets bloom;
    d3d11::SceneCamera::Targets eye;
    bool eye_in = false;
    FrameMap made_scene{};
    unsigned made_samples = 0u;

    // The card's time for the output's pictures, a set of queries a frame slot.
    struct Time {
        d3d11::ComPtr<ID3D11Query> disjoint, start, end;
        bool pending = false;
    };
    std::array<Time, kFramesInFlight> times{};
    Time* timing = nullptr;

    D3D11_VIEWPORT fitted{};
    std::uint32_t clear = 0u;
    bool shown = false;
    double gpu_ms = 0.0;

    ~DisplayOutput() {
        if (latency != nullptr) {
            CloseHandle(latency);
        }
    }
    void release_chain() noexcept {
        view.Reset();
        if (latency != nullptr) {
            CloseHandle(latency);
            latency = nullptr;
        }
        const bool had = chain != nullptr;
        chain.Reset();
        credit = false;
        window = nullptr;
        width = height = 0u;
        // A flip chain goes only once the context lets go of it, and a window takes no second one before that.
        if (had && d3d11::Context::get().ready()) {
            d3d11::Context::get().immediate()->Flush();
        }
    }
};

struct RendererD3D11::DisplayOutputs {
    std::array<DisplayOutput, display::kOutputs> output;
    std::uint32_t current = 0u;
    struct Kept {
        FrameMap content_output, scene_extent, scene_rectangle, target_map, shot_output;
        bool output_scene_active, scene_drawn;
        core::AoMisses ao_misses;
        GpuPass pass;
    } kept{};
};

bool RendererD3D11::display_swap_chain(DisplayOutput& display, const display::Target& target) {
    d3d11::Context& context = d3d11::Context::get();
    const UINT width = target.surface.width;
    const UINT height = target.surface.height;
    if (width == 0u || height == 0u || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
        return false;
    }
    const bool other_window = display.window != target.surface.native;
    if (display.chain && !other_window && display.width == width && display.height == height) {
        return true;
    }
    if (display.refused && !other_window) {
        return false;
    }
    if (display.chain && completed_fence_value() < display.fence) {
        return false;  // asked again at the next picture, never waited for
    }
    const auto refuse = [&](const char* what, HRESULT hr) {
        if (device_lost_answer(hr)) {
            throw std::runtime_error("the Direct3D 11 device was lost at a display's swap chain");
        }
        std::fprintf(stderr, "[display] output %u: no swap chain (%s 0x%08lX)\n", target.output, what,
                     static_cast<unsigned long>(hr));
        display.release_chain();
        display.window = target.surface.native;
        display.refused = true;
        return false;
    };
    const auto buffer_view = [&] {
        d3d11::ComPtr<ID3D11Texture2D> buffer;
        return SUCCEEDED(display.chain->GetBuffer(0u, IID_PPV_ARGS(&buffer))) &&
               SUCCEEDED(context.device()->CreateRenderTargetView(buffer.Get(), nullptr, &display.view));
    };
    const auto flags = [&] {
        return display.flip ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT |
                                  (display.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u)
                            : 0u;
    };
    if (display.chain && !other_window) {
        context.immediate()->OMSetRenderTargets(0u, nullptr, nullptr);
        display.view.Reset();
        DXGI_SWAP_CHAIN_DESC1 had{};
        (void)display.chain->GetDesc1(&had);
        const HRESULT hr = display.chain->ResizeBuffers(had.BufferCount, width, height, had.Format, flags());
        if (FAILED(hr) || !buffer_view()) {
            return refuse("ResizeBuffers", FAILED(hr) ? hr : E_FAIL);
        }
    } else {
        display.release_chain();
        display.refused = false;
        IDXGIFactory2* const factory = context.factory2();
        if (factory == nullptr) {
            return refuse("IDXGIFactory2", E_NOINTERFACE);
        }
        display.flip = context.flip_model();
        display.tearing = display.flip && context.caps().tearing;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.BufferCount = display.flip ? kDisplayBuffers : 1u;
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.SwapEffect = display.flip ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
        desc.SampleDesc.Count = 1;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = display.flip ? DXGI_ALPHA_MODE_IGNORE : DXGI_ALPHA_MODE_UNSPECIFIED;
        desc.Flags = flags();
        const HRESULT hr = factory->CreateSwapChainForHwnd(context.device(), static_cast<HWND>(target.surface.native), &desc,
                                                           nullptr, nullptr, &display.chain);
        if (FAILED(hr)) {
            return refuse("CreateSwapChainForHwnd", hr);
        }
        // No window association: the factory keeps one window's, and that is the game's own.
        d3d11::ComPtr<IDXGISwapChain2> chain2;
        if (display.flip && SUCCEEDED(display.chain.As(&chain2))) {
            (void)chain2->SetMaximumFrameLatency(kDisplayLatency);
            display.latency = chain2->GetFrameLatencyWaitableObject();
        }
        if (!buffer_view()) {
            return refuse("GetBuffer", E_FAIL);
        }
        display.window = target.surface.native;
    }
    display.width = width;
    display.height = height;
    return true;
}

void RendererD3D11::display_swap_targets(DisplayOutput& display) noexcept {
    std::swap(scene_set_, display.scene);
    std::swap(scene_set_map_, display.scene_map);
    std::swap(scene_set_extent_, display.scene_extent);
    std::swap(wide_scene_, display.wide);
    std::swap(alt_scene_, display.alt);
    std::swap(alt_scene_map_, display.alt_map);
    std::swap(alt_scene_extent_, display.alt_extent);
    std::swap(wide_scene_used_step_, display.wide_used);
    std::swap(output_scene_used_step_, display.output_used);
    std::swap(camera_clock_, display.clock);
    post_.swap_targets(display.post);
    ao_.swap_targets(display.ao);
    bloom_.swap_targets(display.bloom);
}

bool RendererD3D11::begin_display(const display::Target& target, const NebulaOutputPicture& picture) {
    d3d11::Context& context = d3d11::Context::get();
    if (!context.ready() || display_in_ || frame_index_ == 0u || scene_pass_open_ || target_pass_active_ ||
        target.output >= display::kOutputs || !live_->color || live_->wide || output_scene_active_) {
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
    ID3D11DeviceContext* const ctx = this->context();
    for (DisplayOutput::Time& time : display.times) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
        UINT64 start = 0u, end = 0u;
        if (time.pending &&
            ctx->GetData(time.disjoint.Get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ctx->GetData(time.start.Get(), &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ctx->GetData(time.end.Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
            time.pending = false;
            if (!disjoint.Disjoint && disjoint.Frequency != 0u && end >= start) {
                const double ms = static_cast<double>(end - start) * 1000.0 / static_cast<double>(disjoint.Frequency);
                display.gpu_ms = display.gpu_ms == 0.0 ? ms : display.gpu_ms + 0.2 * (ms - display.gpu_ms);
            }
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
                                                static_cast<long>(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)));
    };
    const FrameMap scene(side(fitted.width), side(fitted.height));
    const unsigned samples = live_->samples;
    const bool new_set = !display.scene.color || display.made_scene != scene || display.made_samples != samples;
    if (new_set) {
        destroy_scene_set(display.scene);
        display.scene = SceneSet{};
        if (!create_scene_set(display.scene, scene, samples)) {
            display.made_scene = {};
            return false;
        }
        display.made_scene = scene;
        display.made_samples = samples;
    }
    display.scene_map = display.scene_extent = scene;

    display.timing = &display.times[frame_index_ % kFramesInFlight];
    if (!display.timing->disjoint) {
        D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP_DISJOINT, 0u};
        bool made = SUCCEEDED(context.device()->CreateQuery(&query, &display.timing->disjoint));
        query.Query = D3D11_QUERY_TIMESTAMP;
        made = made && SUCCEEDED(context.device()->CreateQuery(&query, &display.timing->start)) &&
               SUCCEEDED(context.device()->CreateQuery(&query, &display.timing->end));
        if (!made) {
            *display.timing = {};
        }
    }
    if (!display.timing->disjoint || display.timing->pending) {
        display.timing = nullptr;
    } else {
        ctx->Begin(display.timing->disjoint.Get());
        ctx->End(display.timing->start.Get());
    }

    all.current = target.output;
    display.drawn_frame = frame_index_;
    display.shown = false;
    display.clear = picture.clear;
    display.fitted = {static_cast<float>(fitted.left), static_cast<float>(fitted.top), static_cast<float>(fitted.width),
                      static_cast<float>(fitted.height), 0.0f, 1.0f};
    all.kept = {content_output_, scene_extent_,        scene_rectangle_, target_map_,  shot_output_,
                output_scene_active_, scene_drawn_, ao_misses_,       current_pass_};
    display_swap_targets(display);
    display.eye_in = scene_camera_.ready() && scene_camera_.swap_targets(display.eye);
    display_in_ = true;
    content_output_ = FrameMap(static_cast<unsigned>(fitted.width), static_cast<unsigned>(fitted.height));
    scene_extent_ = FrameMap{};  // no dynamic resolution
    scene_rectangle_ = scene;
    target_map_ = scene;  // no spatial upscaler: the scene is resampled to the picture
    shot_output_ = {};
    output_scene_active_ = false;

    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(ctx);
    }
    reset_draw_bindings();
    bind_scene();
    if (new_set) {
        clear_scene(0x000000FFu, true, true);
    }
    return true;
}

void RendererD3D11::show_display() {
    if (!display_in_) {
        return;
    }
    DisplayOutput& display = displays_->output[displays_->current];
    if (live_->wide) {
        end_wide_scene();
    }
    end_scene_pass();
    resolve_scene_color();
    ID3D11DeviceContext* const ctx = context();
    ID3D11RenderTargetView* const target = display.view.Get();
    const std::uint32_t c = display.clear;
    const float clear[4] = {static_cast<float>(c >> 24u & 0xFFu) / 255.0f, static_cast<float>(c >> 16u & 0xFFu) / 255.0f,
                            static_cast<float>(c >> 8u & 0xFFu) / 255.0f, 1.0f};
    ctx->ClearRenderTargetView(target, clear);
    ctx->OMSetRenderTargets(1u, &target, nullptr);
    const D3D11_VIEWPORT& fitted = display.fitted;
    const int left = static_cast<int>(fitted.TopLeftX), top = static_cast<int>(fitted.TopLeftY);
    const int width = static_cast<int>(fitted.Width), height = static_cast<int>(fitted.Height);
    if (post_.ready()) {
        post_.record(ctx, *live_->color, live_map_->width, live_map_->height, target, fitted);
    } else {
        utility_draw(Utility::Blit, live_->color->view.Get(), nullptr, 0u, fitted,
                     gpu::rect(left, top, left + width, top + height));
    }
    ctx->OMSetRenderTargets(0u, nullptr, nullptr);
    if (!backbuffer_capture_path_.empty()) {
        // A test's: the picture without the bars.
        d3d11::ComPtr<ID3D11Texture2D> buffer;
        d3d11::ComPtr<ID3D11Texture2D> staging =
            capture_staging(static_cast<unsigned>(width), static_cast<unsigned>(height), DXGI_FORMAT_R8G8B8A8_UNORM);
        if (staging && SUCCEEDED(display.chain->GetBuffer(0u, IID_PPV_ARGS(&buffer)))) {
            const D3D11_BOX box{static_cast<UINT>(left), static_cast<UINT>(top), 0u, static_cast<UINT>(left + width),
                                static_cast<UINT>(top + height), 1u};
            ctx->CopySubresourceRegion(staging.Get(), 0u, 0u, 0u, 0u, buffer.Get(), 0u, &box);
            captures_.recorded({std::move(staging), 0u, backbuffer_capture_path_, static_cast<unsigned>(width),
                                static_cast<unsigned>(height), 0u, Captures::Form::Rgba8});
            backbuffer_capture_path_.clear();
        }
    }
    reset_draw_bindings();
    display.shown = true;
}

bool RendererD3D11::end_display() {
    if (!display_in_) {
        return false;
    }
    DisplayOutputs& all = *displays_;
    DisplayOutput& display = all.output[all.current];
    if (live_->wide) {
        end_wide_scene();
    }
    end_output_scene();
    end_scene_pass();
    ID3D11DeviceContext* const ctx = context();
    if (display.timing != nullptr) {
        ctx->End(display.timing->end.Get());
        ctx->End(display.timing->disjoint.Get());
        display.timing->pending = true;
        display.timing = nullptr;
    }
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(nullptr);
    }
    // The next frame's signal covers what was recorded here.
    display.fence = submitted_fence_value() + 1u;

    const DisplayOutputs::Kept& kept = all.kept;
    if (std::exchange(display.eye_in, false)) {
        (void)scene_camera_.swap_targets(display.eye);
    }
    display_swap_targets(display);
    display_in_ = false;
    content_output_ = kept.content_output;
    scene_extent_ = kept.scene_extent;
    scene_rectangle_ = kept.scene_rectangle;
    target_map_ = kept.target_map;
    shot_output_ = kept.shot_output;
    output_scene_active_ = kept.output_scene_active;
    scene_drawn_ = kept.scene_drawn;
    ao_misses_ = kept.ao_misses;
    current_pass_ = kept.pass;
    reset_draw_bindings();

    if (!display.shown) {
        ctx->Flush();
        return false;
    }
    const HRESULT hr =
        display.chain->Present(0u, DXGI_PRESENT_DO_NOT_WAIT | (display.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u));
    if (device_lost_answer(hr)) {
        throw std::runtime_error("the Direct3D 11 device was lost at a display's present");
    }
    ctx->Flush();
    if (FAILED(hr)) {
        return false;  // the queue was full, or the window is going: never the main screen's trouble
    }
    display.credit = false;
    display.presented_qpc = galaxy::qpc_now();
    return true;
}

bool RendererD3D11::drop_display(std::uint32_t output) {
    if (!displays_ || output >= display::kOutputs || !d3d11::Context::get().ready()) {
        return true;
    }
    // Direct3D 11 keeps what the card still reads alive by itself: the references go now.
    DisplayOutput& display = displays_->output[output];
    destroy_scene_set(display.scene);
    destroy_scene_set(display.alt);
    display.release_chain();
    std::destroy_at(&display);  // as never drawn: the next picture makes it all again
    std::construct_at(&display);
    return true;
}

double RendererD3D11::display_gpu_ms(std::uint32_t output) const noexcept {
    return displays_ && output < display::kOutputs ? displays_->output[output].gpu_ms : 0.0;
}

}  // namespace galaxy::render
