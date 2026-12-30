// svc.display's pictures on the render thread (display_outputs.h, display_budget.h): each open output's newest frame list,
// drawn between the main screen's frames into the output's own targets and swap chain.
//
// A display's list is the game's as the main screen's is, with a camera, a shape and a 2D layer of its own, and walks the
// same way; what is left out is what belongs to one picture after another. No list before it, so no picture between two and
// no motion; no temporal upscaler and no ray tracing; its instance blocks, kept shapes, target pictures and pass copies are
// its own. So the main screen's next picture finds everything of its last one as it left it, and comes out the same with a
// display open as without.
//
// It is recorded as a second submission in the frame slot the main screen's last frame used (render_core.h): the
// slot's rings go on where that frame stopped, and the rows and vertices the next frame reads as the previous ones stay.
#include "galaxy/render/render_core.h"

#include "galaxy/host_extension.h"
#include "galaxy/launch_args.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/rt/rt_active.h"
#include "render/core/compose_plan.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iostream>
#include <utility>

namespace galaxy::render {
namespace {

// What one output may have waiting: the newest that is ready, and newer ones whose operations the next frame applies.
constexpr std::size_t kMostWaiting = 3u;
// Walks of one list that found no room in the rings before it is given up: the rings grow at the main screen's next frame.
constexpr unsigned kMostTries = 4u;

[[nodiscard]] double ms_between(std::int64_t from, std::int64_t to) noexcept {
    return static_cast<double>(to - from) * 1000.0 / static_cast<double>(galaxy::qpc_frequency());
}

void release_list(NebulaFrameList* list) noexcept {
    // The game writes the list's memory again once it sees the flag: every read of it comes first, on every CPU.
    std::atomic_thread_fence(std::memory_order_release);
    nebula_frame_list_release(list);
}

[[nodiscard]] bool has_ops(const core::RegistryOps& ops) noexcept {
    return !ops.models.empty() || !ops.meshes.empty() || !ops.slots.empty() || !ops.pipelines.empty() || !ops.tables.empty() ||
           !ops.freed_models.empty() || !ops.freed_meshes.empty();
}

}  // namespace

// ---- The game's thread ----

void RenderCore::submit_display(std::uint32_t output, const NebulaOutputPicture& picture, NebulaFrameList* list) {
    if (list == nullptr) {
        return;
    }
    if (!initialized_ || output >= display::kOutputs || !display::outputs().any()) {
        release_list(list);
        return;
    }
    DisplayChunk chunk;
    chunk.list = list;
    chunk.output = output;
    chunk.picture = picture;
    {
        const auto hold = device_gate_.hold();
        chunk.device_epoch = device_gate_.epoch();
        // Registries first: a table taken here names textures whose work is taken too.
        chunk.registry_ops = registries_.take_ops();
        chunk.texture_ops = texture_store_.take_ops();
    }
    {
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        // A failure of the render thread is told by the main screen's next frame.
        if (stop_render_thread_ || render_thread_error_ != nullptr) {
            release_list(list);
            return;
        }
        chunk.order = ++submit_order_;
        display_queue_.push_back(std::move(chunk));
    }
    queue_cv_.notify_one();
}

void RenderCore::wake_displays() noexcept {
    {
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        displays_asked_.store(true, std::memory_order_relaxed);
    }
    queue_cv_.notify_one();
}

// ---- The render thread: what arrives and what goes ----

void RenderCore::display_done(std::unique_ptr<DisplayPicture> list) noexcept {
    if (list == nullptr) {
        return;
    }
    release_list(std::exchange(list->data.list, nullptr));
    if (display_free_.size() < display::kOutputs * kMostWaiting) {
        display_free_.push_back(std::move(list->data));
    }
}

// The list and every one before it have their operations applied.
bool RenderCore::display_ready(const DisplayPicture& list) const noexcept {
    const std::uint32_t serial = list.data.serial;
    return std::none_of(deferred_ops_.begin(), deferred_ops_.end(), [serial](const DeferredOps& d) { return d.serial <= serial; }) &&
           std::none_of(lists_.begin(), lists_.end(), [serial](const std::unique_ptr<ListEntry>& entry) {
               return entry->ops_waiting && entry->data.serial < serial;
           });
}

void RenderCore::display_arrived(DisplayChunk& chunk) {
    if (chunk.device_epoch != device_gate_.epoch()) {
        release_list(chunk.list);  // of the device that was lost: its operations went with it
        return;
    }
    auto entry = std::make_unique<DisplayPicture>();
    if (!display_free_.empty()) {
        entry->data = emptied_list_data(std::move(display_free_.back()));
        display_free_.pop_back();
    }
    entry->data.list = chunk.list;
    entry->data.serial = ++list_serial_;
    entry->picture = chunk.picture;
    const std::uint32_t serial = entry->data.serial;
    // The instances it names are the main lists' too: numbered with them, forgotten with them.
    forgotten_instances_.clear();
    material_instances_.arrive(*chunk.list, serial, forgotten_instances_);
    for (const std::uint32_t instance : forgotten_instances_) {
        instance_blocks_.forget(instance);
        display_blocks_.forget(instance);
    }
    DisplayState& state = displays_[chunk.output];
    block_models_of(*chunk.list, chunk.registry_ops, serial);
    state.ring = ring_bytes_of(*chunk.list, frame_block_models_);
    state.ring.matrix += core::compose_inputs_bound(*chunk.list, frame_block_models_) + 256u;
    if (has_ops(chunk.registry_ops) || chunk.texture_ops != nullptr) {
        // Whether or not the list is ever drawn: ids were made and freed in it. In the main screen's next frame.
        deferred_ops_.push_back({std::move(chunk.registry_ops), std::move(chunk.texture_ops), serial, chunk.list->game_frame, true});
        ++display_deferred_;
    }
    state.lists.push_back(std::move(entry));
    while (state.lists.size() > kMostWaiting) {
        display_done(std::move(state.lists.front()));
        state.lists.pop_front();
    }
}

void RenderCore::apply_deferred_ops(std::uint32_t serial) {
    auto end = deferred_ops_.begin();
    for (; end != deferred_ops_.end() && end->serial < serial; ++end) {
        apply_list_ops(end->registry, end->textures, end->serial, end->game_frame, nullptr);
        display_deferred_ -= end->display ? 1u : 0u;
    }
    deferred_ops_.erase(deferred_ops_.begin(), end);
}

void RenderCore::displays_before_ops(std::uint32_t serial, bool frees) noexcept {
    for (DisplayState& state : displays_) {
        // What an earlier list freed goes for good now.
        while (!state.lists.empty() && state.lists.front()->outlived) {
            display_done(std::move(state.lists.front()));
            state.lists.pop_front();
        }
        if (frees) {
            for (const std::unique_ptr<DisplayPicture>& list : state.lists) {
                list->outlived = list->outlived || list->data.serial < serial;
            }
        }
    }
}

void RenderCore::forget_display(std::uint32_t output) noexcept {
    DisplayState& state = displays_[output];
    while (!state.lists.empty()) {
        display_done(std::move(state.lists.front()));
        state.lists.pop_front();
    }
    state.ring = {};
    state.shown_qpc = 0;
    state.walk_ms = 0.0;
}

void RenderCore::drop_displays() noexcept {
    for (std::uint32_t output = 0u; output < display::kOutputs; ++output) {
        forget_display(output);
        DisplayState& state = displays_[output];
        if (std::exchange(state.made, false)) {
            state.pictures.shutdown();
        }
    }
    display_free_.clear();
    display_arriving_.clear();
    display_deferred_ = 0u;
    display_shapes_[0].clear();
    display_shapes_[1].clear();
    display_pipelines_ = 0u;
    display_pipelines_settings_ = ~0u;
    display_misses_ = 0u;
}

// ---- The render thread: when and how one is drawn ----

bool RenderCore::displays_turn(double left_ms, double slot_ms) {
    displays_asked_.store(false, std::memory_order_relaxed);
    for (DisplayChunk& chunk : display_arriving_) {
        display_arrived(chunk);
    }
    display_arriving_.clear();

    display::Manager& outputs = display::outputs();
    displays_releasing_ = false;
    for (std::uint32_t output = 0u; output < display::kOutputs; ++output) {
        const std::uint64_t serial = outputs.to_release(output);
        if (serial == 0u) {
            continue;
        }
        forget_display(output);
        if (renderer_.drop_display(output)) {
            outputs.released(output, serial);
        } else {
            displays_releasing_ = true;
        }
    }

    // A test's hidden run with fixed steps runs as fast as it can, its main screen in nobody's sight: every list is drawn
    // as it comes, so a picture of a display is of its step.
    const bool every = ::galaxy::launch_args().started_hidden && (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
    const std::int64_t now = galaxy::qpc_now();
    const std::uint64_t behind = renderer_.submitted_fence_value() - renderer_.completed_fence_value();
    for (std::uint32_t turn = 1u; turn <= display::kOutputs; ++turn) {
        const std::uint32_t output = (display_last_ + turn) % display::kOutputs;
        DisplayState& state = displays_[output];
        // The newest that is ready, and none older than it.
        auto newest = std::find_if(state.lists.rbegin(), state.lists.rend(),
                                   [this](const std::unique_ptr<DisplayPicture>& list) { return display_ready(*list); });
        if (newest == state.lists.rend()) {
            continue;
        }
        while (state.lists.front() != *newest) {
            display_done(std::move(state.lists.front()));
            state.lists.pop_front();
            newest = std::find_if(state.lists.rbegin(), state.lists.rend(),
                                  [this](const std::unique_ptr<DisplayPicture>& list) { return display_ready(*list); });
        }
        display::Target target;
        if (!outputs.target(output, target)) {
            continue;  // minimized or not up yet: the newest list waits for it
        }
        const double cost_ms = renderer_.display_gpu_ms(output);
        const double since_ms = state.shown_qpc != 0 ? ms_between(state.shown_qpc, now) : DisplayBudget::kStarvedMs;
        if (!(every || display_budget_.may_draw(cost_ms, state.walk_ms, left_ms, behind, since_ms, slot_ms)) || !draw_display(output, target)) {
            continue;
        }
        display_last_ = output;
        display_budget_.drawn(cost_ms);
        return true;
    }
    return false;
}

// The displays draw without motion and at their own sample count. Where the main screen's scene has the same forms, they are
// there; else every pipeline is asked for in the displays' as well, once a display is drawn, behind the main screen's.
void RenderCore::prepare_display_pipelines() {
    const bool wide = wide_scene_ || renderer_.light_scene();
    const bool float_scene = renderer_.float_scene();
    const unsigned samples = renderer_.scene_samples_log2();
    const std::uint32_t settings = samples | (wide ? 4u : 0u) | (pixel_lit_ ? 16u : 0u) | (float_scene ? 64u : 0u);
    if (settings == pipelines_settings_) {
        return;
    }
    if (settings != display_pipelines_settings_) {
        display_pipelines_settings_ = settings;
        display_pipelines_ = 0u;
    }
    const std::uint32_t count = registries_.pipeline_count();
    if (display_pipelines_ == count) {
        return;
    }
    std::vector<core::Pipelines::Prepared> entries;
    entries.reserve(count - display_pipelines_);
    for (std::uint32_t id = display_pipelines_; id < count; ++id) {
        const core::PipelineEntry& pipeline = registries_.pipeline(id);
        if (!pipeline.lit_form || pixel_lit_) {
            entries.push_back({id, std::make_shared<const core::PipelineEntry>(pipeline)});
        }
    }
    pipelines_.prepare(entries, prepared_scene_variants(samples, wide, float_scene), false, false, false, false, false);
    display_pipelines_ = count;
}

bool RenderCore::draw_display(std::uint32_t output, const display::Target& target) {
    DisplayState& state = displays_[output];
    DisplayPicture& list = *state.lists.front();
    if (!list.checked) {
        list.checked = true;
        if (const std::string bad = registries_.bad_id(*list.data.list); !bad.empty()) [[unlikely]] {
            static std::atomic<unsigned> told{0u};
            if (told.fetch_add(1u, std::memory_order_relaxed) < 4u) {
                std::fprintf(stderr, "[display] list %u refused: it names %s\n", list.data.serial, bad.c_str());
            }
            display_done(std::move(state.lists.front()));
            state.lists.pop_front();
            return false;
        }
    }
    // A list with no 3D scene is all 2D layer, which is drawn at the output's own pixels whatever the scale asked for.
    NebulaOutputPicture picture = list.picture;
    if ((list.data.list->flags & NEBULA_FRAME_HAS_SCENE) == 0u) {
        picture.resolution_scale = 1.0f;
    }
    if (!renderer_.begin_display(target, picture)) {
        return false;
    }
    const std::int64_t began = galaxy::qpc_now();
    const std::uint64_t missed = pipelines_.misses();
    if (!state.made) {
        state.made = state.pictures.initialize(renderer_.device(), renderer_.frame_map());
    }
    state.pictures.set_frame_map(renderer_.frame_map());
    state.pictures.begin_frame(renderer_.frame_slot(), kFramesInFlight);
    renderer_.attach_texture_uploads(texture_store_);

    // What the main screen's walks keep between them stands aside.
    struct Kept {
        float sky_up[3], jitter[2], mip_bias;
        std::uint32_t view_flags, picture, picture_frame;
        const NebulaFrameList* picture_list;
        bool rt_ready, occlusion;
        core::RtWalk* rt;
    } const kept{{sky_up_[0], sky_up_[1], sky_up_[2]},
                 {scene_jitter_px_[0], scene_jitter_px_[1]},
                 scene_mip_bias_,
                 view_flags_,
                 walk_picture_,
                 walk_picture_frame_,
                 walk_picture_list_,
                 rt_ready_,
                 ambient_occlusion_,
                 rt_};
    const auto swap_kept = [&] {
        std::swap(display_pictures_, state.pictures);
        std::swap(instance_blocks_, display_blocks_);
        std::swap(walk_shapes_, display_shapes_[0]);
        std::swap(walk_shapes_last_, display_shapes_[1]);
    };
    const RenderConfig render = get_render_config();
    swap_kept();
    rt_ = nullptr;
    rt_ready_ = false;
    rt::set_rt_left_out(true);
    ambient_occlusion_ = render.ambient_occlusion && renderer_.ambient_occlusion_ready();
    scene_jitter_px_[0] = scene_jitter_px_[1] = 0.0f;
    scene_mip_bias_ = 0.0f;
    display_walk_ = true;
    display_output_ = output;
    display_shown_ = false;

    instance_blocks_.walk_began(renderer_.submitted_fence_value());
    instance_blocks_.reclaim(renderer_.completed_fence_value());
    prepare_display_pipelines();
    const std::string capture = display_snapshot_path(output);  // a test's
    if (!capture.empty()) {
        renderer_.set_debug_capture_paths(capture);
    }
    renderer_.bind_scene();
    core::WalkTime time;
    time.reset = true;  // no picture before it
    walk_list(list.data, nullptr, time);
    const bool presented = renderer_.end_display();
    if (!capture.empty()) {
        renderer_.set_debug_capture_paths({});
    }

    display_walk_ = false;
    swap_kept();
    rt::set_rt_left_out(false);
    rt_ = kept.rt;
    rt_ready_ = kept.rt_ready;
    ambient_occlusion_ = kept.occlusion;
    std::copy_n(kept.sky_up, 3, sky_up_);
    std::copy_n(kept.jitter, 2, scene_jitter_px_);
    scene_mip_bias_ = kept.mip_bias;
    view_flags_ = kept.view_flags;
    walk_picture_list_ = kept.picture_list;
    walk_picture_frame_ = kept.picture_frame;
    walk_picture_ = kept.picture;
    walk_ = {};

    display_misses_ += pipelines_.misses() - missed;
    const std::int64_t ended = galaxy::qpc_now();
    DisplayBudget::smooth(state.walk_ms, ms_between(began, ended));
    state.shown_qpc = ended;
    if (presented) {
        display::outputs().presented(output, target.serial);
    }
    // Shown, or never to be: a list whose walk found no room for its rows waits for the main screen's next frame.
    if (display_shown_ || ++list.tries >= kMostTries) {
        display_done(std::move(state.lists.front()));
        state.lists.pop_front();
    }
    return true;
}

}  // namespace galaxy::render
