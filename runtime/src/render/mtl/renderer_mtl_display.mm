// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RendererMtl: svc.display's pictures (render_core.h says what each call does). A display's picture is a second
// submission inside the frame slot the main screen's last frame used: its own command buffers in the slot's lists, the
// rings left as they stand. The scene pipeline runs as it does for the window, into targets of the output's own: at
// begin_display they take the place of the main screen's in the renderer's members (trade_display), and end_display
// trades them back. The main screen's layer, drawables and present are never touched. Nothing here allocates anything
// until an output's first picture.
#include "renderer_mtl_internal.h"

#include "galaxy/render/display_apple_shape.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/texture_store.h"

#include <TargetConditionals.h>

#include <algorithm>
#include <deque>
#include <iostream>

namespace galaxy::render {

using namespace mtl_detail;
namespace shape = ::galaxy::display::apple;

struct RendererMtl::DisplayState {
    // The output's window or screen.
    mtl::Object layer = nullptr;  // CAMetalLayer*, retained
    std::uint64_t serial = 0u;
    shape::Size surface{};
    mtl::Format format = mtl::Format::Bgra8;
    std::shared_ptr<shape::DrawableGate> gate = std::make_shared<shape::DrawableGate>();

    // The renderer's members of the same names, traded.
    FrameMap scene_set_map_{}, scene_set_extent_{}, scene_extent_{}, scene_rectangle_{};
    std::uint64_t rectangle_frame_ = ~std::uint64_t{0};
    SceneSet scene_set_{}, wide_scene_{}, alt_scene_{};
    FrameMap alt_scene_map_{}, alt_scene_extent_{};
    bool alt_scene_storage_ = false;
    std::uint64_t wide_scene_used_step_ = 0u, output_scene_used_step_ = 0u, upscaled_used_step_ = 0u, capture_used_step_ = 0u,
                  motion_used_step_ = 0u;
    bool shot_due_ = false, shot_set_in_ = false;
    FrameMap shot_output_{};
    bool output_scene_active_ = false;
    MotionTargets motion_{};
    bool vis_scene_ = false, reactive_scene_ = false, scene_temporal_ = false, scene_motion_ = false, motion_cleared_ = false,
         layer_window_ = false, water_vis_drawn_ = false, temporal_history_valid_ = false, scene_denoised_ = false;
    FrameMap upscale_output_{}, content_output_{};
    gpu::TextureRef upscaled_, capture_target_;
    bool light_scene_ = false;
    std::unordered_map<std::uint64_t, FramePassTarget> frame_pass_targets_;
    std::uint64_t frame_pass_color_key_ = 0u, frame_pass_depth_key_ = 0u;
    bool scene_depth_needed_ = true, scene_color_fresh_ = false, samples_kept_ = false, parallel_scene_pass_ = false;
    bool scene_drawn_ = false, profile_frame_ = false;
    GpuPass current_pass_ = GpuPass::Scene, list_pass_ = GpuPass::Scene;
    core::AoMisses ao_misses_{};
    camera::MeterClock camera_clock_{};
    GpuWindow gpu_window_{};
    std::array<float, 12> scene_view_{};
    bool scene_view_known_ = false;
    float scene_jitter_[2]{};
    unsigned scene_jitter_index_ = 0u, scene_jitter_phases_ = 0u;
    float scene_lens_[3]{1.0f, 100000.0f, 1.0f};
    SceneView scene_ao_view_{};
    std::vector<ao::ObjectOccluder> scene_ao_objects_;
    std::string backbuffer_capture_path_;
    // The parts' own targets.
    mtl::PostProcessor::Targets post;
    mtl::GameBloom::Targets bloom;
    mtl::AmbientOcclusion::Targets occlusion;
    mtl::SceneCamera::Targets camera;

    // What the targets were made for.
    shape::Size fitted{}, scene{};
    unsigned samples = 0u;
    // Where the 3-D scene's pixels are not the fitted picture's: the set the scene is drawn in. It trades places with
    // scene_set_ where the scene opens (display_scene_rectangle), so the 2-D drawn before and after keeps the display's
    // own pixels.
    SceneSet scaled;

    // The picture being drawn.
    std::uint32_t clear = 0x000000FFu;  // around the picture, 0xRRGGBBAA
    std::uint64_t drawn_frame = ~std::uint64_t{0};
    bool scaled_in = false;
    bool shown = false;
    std::uint64_t passes_before = 0u;
    SceneSet* live = nullptr;
    FrameMap* live_map = nullptr;
    FrameMap* live_extent = nullptr;
    PostProcessSettings post_before{};
    std::size_t vertex_before = 0u, matrix_before = 0u;

    // The card's time: each submitted picture's command buffers, read once they are done.
    std::deque<std::vector<mtl::Object>> timing;
    double gpu_ms = 0.0;
    std::uint64_t fence = 0u;

    static void release_buffers(std::vector<mtl::Object>& buffers) noexcept {
        for (mtl::Object& buffer : buffers) {
            mtl::release(buffer);
        }
        buffers.clear();
    }
    void harvest() noexcept {
        while (!timing.empty()) {
            double start = 0.0, end = 0.0;
            for (const mtl::Object buffer : timing.front()) {
                id<MTLCommandBuffer> const commands = commands_of(buffer);
                if (commands.status != MTLCommandBufferStatusCompleted && commands.status != MTLCommandBufferStatusError) {
                    return;
                }
                if (commands.status == MTLCommandBufferStatusCompleted && commands.GPUStartTime > 0.0) {
                    start = start > 0.0 ? std::min(start, static_cast<double>(commands.GPUStartTime)) : commands.GPUStartTime;
                    end = std::max(end, static_cast<double>(commands.GPUEndTime));
                }
            }
            if (start > 0.0 && end >= start) {
                const double ms = (end - start) * 1000.0;
                gpu_ms = gpu_ms > 0.0 ? gpu_ms * 0.75 + ms * 0.25 : ms;
            }
            release_buffers(timing.front());
            timing.pop_front();
        }
    }
    ~DisplayState() {
        for (std::vector<mtl::Object>& buffers : timing) {
            release_buffers(buffers);
        }
        mtl::release(layer);
    }
};

// Every member an output keeps its own of, traded both ways by the same list.
void RendererMtl::trade_display(DisplayState& state) noexcept {
    const auto trade = [](auto& mine, auto& theirs) { std::swap(mine, theirs); };
#define NEBULA_TRADE(name) trade(name, state.name)
    NEBULA_TRADE(scene_set_map_);
    NEBULA_TRADE(scene_set_extent_);
    NEBULA_TRADE(scene_extent_);
    NEBULA_TRADE(scene_rectangle_);
    NEBULA_TRADE(rectangle_frame_);
    NEBULA_TRADE(scene_set_);
    NEBULA_TRADE(wide_scene_);
    NEBULA_TRADE(alt_scene_);
    NEBULA_TRADE(alt_scene_map_);
    NEBULA_TRADE(alt_scene_extent_);
    NEBULA_TRADE(alt_scene_storage_);
    NEBULA_TRADE(wide_scene_used_step_);
    NEBULA_TRADE(output_scene_used_step_);
    NEBULA_TRADE(upscaled_used_step_);
    NEBULA_TRADE(capture_used_step_);
    NEBULA_TRADE(motion_used_step_);
    NEBULA_TRADE(shot_due_);
    NEBULA_TRADE(shot_set_in_);
    NEBULA_TRADE(shot_output_);
    NEBULA_TRADE(output_scene_active_);
    NEBULA_TRADE(motion_);
    NEBULA_TRADE(vis_scene_);
    NEBULA_TRADE(reactive_scene_);
    NEBULA_TRADE(scene_temporal_);
    NEBULA_TRADE(scene_motion_);
    NEBULA_TRADE(motion_cleared_);
    NEBULA_TRADE(layer_window_);
    NEBULA_TRADE(water_vis_drawn_);
    NEBULA_TRADE(temporal_history_valid_);
    NEBULA_TRADE(scene_denoised_);
    NEBULA_TRADE(upscale_output_);
    NEBULA_TRADE(content_output_);
    NEBULA_TRADE(upscaled_);
    NEBULA_TRADE(capture_target_);
    NEBULA_TRADE(light_scene_);
    NEBULA_TRADE(frame_pass_targets_);
    NEBULA_TRADE(frame_pass_color_key_);
    NEBULA_TRADE(frame_pass_depth_key_);
    NEBULA_TRADE(scene_depth_needed_);
    NEBULA_TRADE(scene_color_fresh_);
    NEBULA_TRADE(samples_kept_);
    NEBULA_TRADE(parallel_scene_pass_);
    NEBULA_TRADE(scene_drawn_);
    NEBULA_TRADE(profile_frame_);
    NEBULA_TRADE(current_pass_);
    NEBULA_TRADE(list_pass_);
    NEBULA_TRADE(ao_misses_);
    NEBULA_TRADE(camera_clock_);
    NEBULA_TRADE(gpu_window_);
    NEBULA_TRADE(scene_view_);
    NEBULA_TRADE(scene_view_known_);
    NEBULA_TRADE(scene_jitter_);
    NEBULA_TRADE(scene_jitter_index_);
    NEBULA_TRADE(scene_jitter_phases_);
    NEBULA_TRADE(scene_lens_);
    NEBULA_TRADE(scene_ao_view_);
    NEBULA_TRADE(scene_ao_objects_);
    NEBULA_TRADE(backbuffer_capture_path_);
#undef NEBULA_TRADE
    post_.swap_targets(state.post);
    bloom_.swap_targets(state.bloom);
    ao_.swap_targets(state.occlusion);
    scene_camera_.swap_targets(state.camera);
}

bool RendererMtl::begin_display(const display::Target& target, const NebulaOutputPicture& picture) {
    mtl::Context& context = mtl::Context::get();
    // After a frame's end_frame and before the next begin_frame alone (commands_ is null there).
    if (display_ != nullptr || commands_ != nullptr || frame_index_ == 0u || !context.ready() || target.output >= displays_.size() ||
        target.surface.native == nullptr || target.surface.width == 0u || target.surface.height == 0u) {
        return false;
    }
    std::shared_ptr<DisplayState>& slot = displays_[target.output];
    if (slot == nullptr) {
        slot = std::make_shared<DisplayState>();
    }
    DisplayState& state = *slot;
    if (state.drawn_frame == frame_index_ || (state.serial == target.serial && !state.gate->free(galaxy::steady_ms())) ||
        !mtl::SceneCamera::make_targets(state.camera)) {
        return false;
    }
    state.harvest();
    const shape::Size surface{target.surface.width, target.surface.height};
    @autoreleasepool {
        if (state.serial != target.serial || state.surface != surface || state.layer == nullptr) {
            CAMetalLayer* const layer = (__bridge CAMetalLayer*)target.surface.native;
            if (state.serial != target.serial || state.layer == nullptr) {
                mtl::release(state.layer);
                state.layer = own(layer);
                state.gate = std::make_shared<shape::DrawableGate>();
                state.format = TARGET_OS_OSX ? mtl::Format::Bgr10a2 : mtl::Format::Bgra8;
                layer.device = metal_device();
                layer.pixelFormat = TARGET_OS_OSX ? MTLPixelFormatBGR10A2Unorm : MTLPixelFormatBGRA8Unorm;
                layer.framebufferOnly = YES;
                layer.opaque = YES;
                layer.presentsWithTransaction = NO;
                layer.allowsNextDrawableTimeout = YES;
                layer.maximumDrawableCount = 3u;
                CGColorSpaceRef const space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                layer.colorspace = space;
                CGColorSpaceRelease(space);
#if TARGET_OS_OSX
                layer.displaySyncEnabled = NO;  // a display never waits for its screen's refresh
#endif
            }
            layer.drawableSize = CGSizeMake(surface.width, surface.height);
            state.serial = target.serial;
            state.surface = surface;
        }
    }

    // The main screen's answers, before the output's members stand in its place.
    const unsigned samples = wanted_msaa_samples();
    const bool main_temporal = temporal_mode();
    const std::uint32_t most = context.caps().max_texture_size;
    const shape::Placed placed = shape::fit_picture(
        surface, picture.width != 0u && picture.height != 0u ? shape::Size{picture.width, picture.height} : surface);
    const shape::Size fitted = shape::scene_size({placed.width, placed.height}, 1.0f, most);
    const shape::Size scene = shape::scene_size(fitted, picture.resolution_scale, most);
    const FrameMap fitted_map(fitted.width, fitted.height);
    const FrameMap scene_map(scene.width, scene.height);

    display_ = &state;
    trade_display(state);
    state.live = live_;
    state.live_map = live_map_;
    state.live_extent = live_extent_;
    live_ = &scene_set_;
    live_map_ = &scene_set_map_;
    live_extent_ = &scene_set_extent_;

    if (state.fitted != fitted || state.scene != scene || state.samples != samples || !scene_set_.color) {
        destroy_scene_set(scene_set_);
        destroy_scene_set(state.scaled);
        destroy_scene_set(wide_scene_);
        destroy_scene_set(alt_scene_);
        alt_scene_map_ = alt_scene_extent_ = FrameMap{};
        for (auto& [key, made] : frame_pass_targets_) {
            retire(std::move(made.texture));
        }
        frame_pass_targets_.clear();
        state.fitted = {};
        light_scene_ = false;
        if (!create_scene_set(scene_set_, fitted_map, samples) ||
            (scene != fitted && !create_scene_set(state.scaled, scene_map, samples))) {
            std::cerr << "[display] no targets of " << fitted.width << "x" << fitted.height << " for output " << target.output
                      << '\n';
            destroy_scene_set(scene_set_);
            destroy_scene_set(state.scaled);
            leave_display();
            return false;
        }
        state.fitted = fitted;
        state.scene = scene;
        state.samples = samples;
        std::cerr << "[display] output " << target.output << ": " << scene.width << "x" << scene.height << " in "
                  << fitted.width << "x" << fitted.height << " of " << surface.width << "x" << surface.height << '\n';
    }
    scene_set_map_ = scene_set_extent_ = scene_extent_ = fitted_map;
    scene_rectangle_ = scene_map;
    rectangle_frame_ = frame_index_;
    content_output_ = upscale_output_ = fitted_map;
    output_scene_active_ = scene_temporal_ = scene_motion_ = vis_scene_ = reactive_scene_ = layer_window_ = false;
    scene_depth_needed_ = true;
    scene_color_fresh_ = false;
    scene_drawn_ = false;
    profile_frame_ = false;
    current_pass_ = GpuPass::Scene;
    state.scaled_in = false;
    state.shown = false;
    state.clear = picture.clear;

    // The main screen's post settings, its temporal antialiasing replaced by SMAA: a display has no history.
    state.post_before = post_.settings();
    PostProcessSettings settings = post_process_settings_from(get_render_config());
    if (main_temporal) {
        settings.aa = PostProcessSettings::Aa::kSmaa;
    } else if (settings.aa == PostProcessSettings::Aa::kAuto) {
        settings.aa = PostProcessSettings::Aa::kOff;
    }
    if (post_.ready()) {
        post_.apply_settings(settings);
    }

    // The slot's command list again: its uploads first, then its draws.
    Frame& frame = frames_[frame_slot_];
    frame_ = &frame;
    state.vertex_before = vertex_ring_.cursor();
    state.matrix_before = matrix_ring_.cursor();
    @autoreleasepool {
        id<MTLCommandBuffer> const uploads = [queue() commandBuffer];
        if (uploads == nil) {
            throw std::runtime_error("device lost: the Metal queue gave no command buffer for the texture uploads");
        }
        uploads.label = @"display texture uploads";
        frame.uploads = own(uploads);
        frame.upload_blit = own([uploads blitCommandEncoder]);
    }
    next_command_buffer(GpuPass::Scene);
    state.passes_before = gpu_window_.passes;
    encoder_.attach(nullptr, 0u, 0u);
    reset_draw_bindings();
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(frame.upload_blit);
    }
    return true;
}

// The scene opens (begin_scene_rectangle): where its pixels are not the picture's, its own set takes scene_set_'s place.
void RendererMtl::display_scene_rectangle() {
    DisplayState& state = *display_;
    if (state.scaled_in || state.scene == state.fitted || output_scene_active_ || target_pass_active_ || live_ != &scene_set_ ||
        live_->wide) {
        return;
    }
    const bool drawn = gpu_window_.passes != state.passes_before;
    end_scene_pass("display_scene_rectangle");
    const gpu::TextureRef under = drawn ? scene_set_.color : gpu::TextureRef{};
    std::swap(scene_set_, state.scaled);
    const FrameMap scene_map(state.scene.width, state.scene.height);
    scene_set_map_ = scene_set_extent_ = scene_extent_ = scene_map;
    state.scaled_in = true;
    reset_draw_bindings();
    bind_scene();
    if (under) {
        // What the list drew before its scene goes on under it.
        const FramePassGeometry sampling =
            frame_pass_geometry(scene_map.width, scene_map.height, FrameMap(state.fitted.width, state.fitted.height));
        const SceneConversionShaderConstants constants = make_scene_conversion_constants(
            kCopyLayoutDisplay, sampling.src_x, sampling.src_y, sampling.step_x, sampling.step_y,
            static_cast<float>(state.fitted.width), static_cast<float>(state.fitted.height));
        const SceneClearValues clear = make_scene_clear_values(0x000000FFu);
        begin_scene_pass(&clear, "display_scene_rectangle");
        utility_draw(pass_, scene_pass_pipeline(mtl::UtilityShader::SceneConversionPs, static_cast<std::uint8_t>(kWriteAll)),
                     DepthUse::None, pass_width_, pass_height_,
                     gpu::rect(0, 0, static_cast<std::int32_t>(pass_width_), static_cast<std::int32_t>(pass_height_)), &constants,
                     sizeof(constants), under->texture);
        reset_draw_bindings();
        bind_scene();
    }
}

void RendererMtl::show_display() {
    if (display_ == nullptr || display_->shown || !live_->color) {
        return;
    }
    DisplayState& state = *display_;
    state.shown = true;
    end_scene_pass("show_display");
    const gpu::TextureRef picture = live_->color;  // the sets are made at the picture's exact size
    CAMetalLayer* const layer = (__bridge CAMetalLayer*)state.layer;
    const std::uint32_t clear = state.clear;
    @autoreleasepool {
        // Only while a drawable is known to be free: nextDrawable then returns at once.
        const std::uint64_t number = state.gate->take(galaxy::steady_ms());
        id<CAMetalDrawable> const drawable = number != 0u ? [layer nextDrawable] : nil;
        if (number != 0u && drawable == nil) {
            state.gate->presented(number);
        }
        if (drawable != nil) {
            id<MTLTexture> const to = drawable.texture;
            const shape::Size size{static_cast<std::uint32_t>(to.width), static_cast<std::uint32_t>(to.height)};
            const shape::Placed placed = shape::fit_picture(size, state.fitted);
            MTLRenderPassDescriptor* const descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
            descriptor.colorAttachments[0].texture = to;
            descriptor.colorAttachments[0].loadAction = MTLLoadActionClear;
            descriptor.colorAttachments[0].clearColor =
                MTLClearColorMake(((clear >> 24u) & 255u) / 255.0, ((clear >> 16u) & 255u) / 255.0,
                                  ((clear >> 8u) & 255u) / 255.0, 1.0);
            descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> const encoder = [commands_of(commands_) renderCommandEncoderWithDescriptor:descriptor];
            encoder.label = @"display present";
            const mtl::Object pass = own(encoder);
            blit_picture(pass, state.format, *picture, size.width, size.height,
                         gpu::rect(placed.left, placed.top, placed.left + static_cast<std::int32_t>(placed.width),
                                   placed.top + static_cast<std::int32_t>(placed.height)));
            end_own_pass(pass);
            const std::shared_ptr<shape::DrawableGate> gate = state.gate;
#if !TARGET_OS_SIMULATOR
            [drawable addPresentedHandler:^(id<MTLDrawable>) {
                gate->presented(number);
            }];
#endif
            [commands_of(commands_) addCompletedHandler:^(id<MTLCommandBuffer>) {
                gate->done(number, galaxy::steady_ms());
            }];
            [commands_of(commands_) presentDrawable:drawable];
        }
    }
    // The test capture: the fitted picture without the bars, written as the window's is.
    // Once: the path is this display's own, and the walk empties the main screen's afterwards.
    if (const std::string path = std::exchange(backbuffer_capture_path_, {}); !path.empty()) {
        const std::uint32_t width = state.fitted.width, height = state.fitted.height;
        std::shared_ptr<mtl::Texture> made = mtl::Context::get().create_texture(
            width, height, 1u, mtl::Format::Rgba8, mtl::kUseTarget | mtl::kUseSample, mtl::Storage::Private, "display capture");
        std::shared_ptr<mtl::Buffer> readback =
            made ? capture_buffer(static_cast<std::uint64_t>(width) * height * 4u, "display capture") : nullptr;
        if (readback) {
            const mtl::Object pass = begin_color_pass(made->texture, true, "display capture");
            blit_picture(pass, mtl::Format::Rgba8, *picture, width, height,
                         gpu::rect(0, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)));
            end_own_pass(pass);
            @autoreleasepool {
                id<MTLBlitCommandEncoder> const blit = [commands_of(commands_) blitCommandEncoder];
                blit.label = @"display capture";
                [blit copyFromTexture:texture_of(made)
                                 sourceSlice:0
                                 sourceLevel:0
                                sourceOrigin:MTLOriginMake(0, 0, 0)
                                  sourceSize:MTLSizeMake(width, height, 1)
                                    toBuffer:buffer_of(readback)
                           destinationOffset:0
                      destinationBytesPerRow:NSUInteger{width} * 4u
                    destinationBytesPerImage:NSUInteger{width} * height * 4u];
                [blit endEncoding];
            }
            captures_.recorded({std::move(readback), 0u, path, width, height, width * 4u,
                                Captures::Form::Rgba8});
            retire(std::move(made));
        }
    }
    reset_draw_bindings();
}

bool RendererMtl::end_display() {
    if (display_ == nullptr) {
        return false;
    }
    DisplayState& state = *display_;
    mtl::Context& context = mtl::Context::get();
    Frame& frame = *frame_;
    end_scene_pass("end_display");
    if (mirrored_store_ != nullptr) {
        mirrored_store_->backend().set_upload_list(nullptr);
    }
    std::uint64_t fence = 0u;
    std::vector<mtl::Object> committed;
    @autoreleasepool {
        [(__bridge id<MTLBlitCommandEncoder>)frame.upload_blit endEncoding];
        drop(frame.upload_blit);
        if (mirrored_store_ != nullptr && mirrored_store_->backend().take_uploaded()) {
            (void)context.commit(frame.uploads);
            committed.push_back(std::exchange(frame.uploads, nullptr));
        }
        drop(frame.uploads);
        for (std::size_t i = 0; i + 1u < frame.lists.size(); ++i) {
            (void)context.commit(frame.lists[i]);
        }
        fence = context.commit_frame(frame.lists.back());
    }
    committed.insert(committed.end(), frame.lists.begin(), frame.lists.end());
    frame.lists.clear();
    frame.list_passes.clear();
    commands_ = nullptr;
    // What the slot and the ring segment wait for now is this submission.
    frame.fence = fence;
    last_submitted_ = fence;
    history_segment_fence_[history_segment_] = fence;
    history_used_ = history_used_ || vertex_ring_.cursor() != state.vertex_before || matrix_ring_.cursor() != state.matrix_before;
    captures_.submitted(fence);
    state.fence = fence;
    state.drawn_frame = frame_index_;
    state.timing.push_back(std::move(committed));
    while (state.timing.size() > 4u) {  // a time nothing asked for
        DisplayState::release_buffers(state.timing.front());
        state.timing.pop_front();
    }
    const bool presented = state.shown;
    leave_display();
    return presented;
}

// The main screen's targets and members again.
void RendererMtl::leave_display() noexcept {
    if (display_ == nullptr) {
        return;
    }
    DisplayState& state = *display_;
    end_scene_pass("leave_display");
    if (target_pass_active_) {  // a walk that threw
        target_pass_active_ = false;
        name_scene_attachments();
    }
    if (output_scene_active_) {
        end_output_scene();
    }
    if (state.scaled_in) {
        std::swap(scene_set_, state.scaled);
        state.scaled_in = false;
    }
    if (post_.ready()) {
        post_.apply_settings(state.post_before);
    }
    live_ = state.live;
    live_map_ = state.live_map;
    live_extent_ = state.live_extent;
    trade_display(state);
    display_ = nullptr;
    encoder_.attach(nullptr, 0u, 0u);
    reset_draw_bindings();
}

void RendererMtl::free_display_copies(DisplayState& state, std::uint32_t id) {
    for (auto it = state.frame_pass_targets_.begin(); it != state.frame_pass_targets_.end();) {
        if (static_cast<std::uint32_t>(it->first) == id) {
            retire(std::move(it->second.texture));
            it = state.frame_pass_targets_.erase(it);
        } else {
            ++it;
        }
    }
}

// The output's targets given up behind the frames in flight (a command buffer keeps what it names until it completes).
void RendererMtl::release_display(std::shared_ptr<DisplayState>& slot) noexcept {
    if (slot == nullptr) {
        return;
    }
    DisplayState& state = *slot;
    for (SceneSet* const set : {&state.scene_set_, &state.scaled, &state.wide_scene_, &state.alt_scene_}) {
        destroy_scene_set(*set);
    }
    for (auto& [key, made] : state.frame_pass_targets_) {
        retire(std::move(made.texture));
    }
    slot.reset();  // the parts' targets go with it: the context holds each texture until the GPU is past it
}

bool RendererMtl::drop_display(std::uint32_t output) {
    if (output >= displays_.size() || displays_[output] == nullptr) {
        return true;
    }
    DisplayState& state = *displays_[output];
    if (display_ == &state || completed_fence_value() < state.fence) {
        return false;  // a picture of it is still being made: asked again
    }
    release_display(displays_[output]);
    return true;
}

double RendererMtl::display_gpu_ms(std::uint32_t output) {
    if (output >= displays_.size() || displays_[output] == nullptr) {
        return 0.0;
    }
    displays_[output]->harvest();
    return displays_[output]->gpu_ms;
}

}  // namespace galaxy::render
