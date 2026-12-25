// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_nrd_pass.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace galaxy::render::rt {
namespace {

// The reach a way is told as a share of (rt_nrd_words.hlsli kNrdReachNear, kNrdReachGrows, kNrdReachMirror; the game's unit is about a centimetre).
constexpr float kReach[3] = {300.0f, 0.1f, 20.0f};
// Units: what lies farther gets no answer at all, only what was in the picture's memory before (stripes on the Dreadnought's far props at 50000). NVIDIA's own
// value; the packing holds every surface nearer than it and only the sky beyond (rt_nrd_words.hlsli kNrdFarthest, kNrdSkyZ).
constexpr float kRange = 500000.0f;
// The planes of the projection it is told: it takes the picture's angles from the matrix and every depth from its own picture.
constexpr float kNear = 1.0f, kFar = 2.0f * kRange;
// How wide it filters and how long it remembers, at NVIDIA's own values. The plug-in takes a 0 in any of these as told: no filter, no memory.
constexpr std::uint32_t kFastFrames = 6u;      // the short memory that keeps the long one from lagging
constexpr std::uint32_t kStableFrames = 63u;   // the last pass's; it holds to max_frames where that is less
constexpr std::uint32_t kMendedFrames = 3u;    // after a start, filled from wider about
constexpr float kFirstReachBody = 30.0f, kFirstReachFaces = 50.0f;  // pixels: the filter before the memory
constexpr float kReachLeast = 1.0f, kReachMost = 30.0f;             // pixels: the filter after it, settled and new
constexpr std::uint32_t kSunStableFrames = 5u;

}  // namespace

void nrd_view_to_clip(const NrdFrame& frame, float (&out)[16]) noexcept {
    std::fill(std::begin(out), std::end(out), 0.0f);
    const float across = 0.5f * std::fabs(frame.ray[0]) * static_cast<float>(frame.used_width);
    const float down = 0.5f * std::fabs(frame.ray[2]) * static_cast<float>(frame.used_height);
    out[0] = across > 0.0f ? 1.0f / across : 1.0f;
    out[5] = down > 0.0f ? 1.0f / down : 1.0f;
    out[10] = kNear / (kFar - kNear);  // near 1, far 0
    out[14] = kNear * kFar / (kFar - kNear);
    out[11] = -1.0f;
}

void nrd_jitter(const NrdFrame& frame, float (&out)[2]) noexcept {
    const auto off = [](float step, float at, std::uint32_t size) {
        const float pixels = step != 0.0f ? at / step + 0.5f * static_cast<float>(size) : 0.0f;
        return std::isfinite(pixels) ? std::clamp(pixels, -0.5f, 0.5f) : 0.0f;
    };
    out[0] = off(frame.ray[0], frame.ray[1], frame.used_width);
    out[1] = off(frame.ray[2], frame.ray[3], frame.used_height);
}

void nrd_world_to_view(const NrdFrame& frame, float (&now)[16], float (&before)[16]) noexcept {
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            float turned = row == column ? 1.0f : 0.0f, then = turned;
            if (row < 3 && column < 3) {
                turned = frame.eye_from_world[row][column];
                then = frame.before_from_eye[row][0] * frame.eye_from_world[0][column] + frame.before_from_eye[row][1] * frame.eye_from_world[1][column] +
                       frame.before_from_eye[row][2] * frame.eye_from_world[2][column];
            } else if (row < 3) {
                then = frame.before_from_eye[row][3];
            }
            now[column * 4 + row] = turned;
            before[column * 4 + row] = then;
        }
    }
}

NrdPass::~NrdPass() {
    if (instance_ != nullptr) {
        library_->destroy(instance_);
    }
}

bool NrdPass::refuse(const char* why) {
    if (why_ == nullptr || std::strcmp(why_, why) != 0) {
        std::fprintf(stderr, "[nrd] this frame is not denoised: %s\n", why);
    }
    why_ = why;
    fresh_ = true;
    return false;
}

void NrdPass::release(const Retire& retire) noexcept {
    for (std::vector<std::uint32_t>* pool : {&permanent_, &transient_}) {
        for (const std::uint32_t image : *pool) {
            if (image != kNoImage && retire) {
                retire(image);
            }
        }
        pool->clear();
    }
    if (instance_ != nullptr) {
        library_->destroy(instance_);
    }
    instance_ = nullptr;
    desc_ = {};
    programs_.clear();
    bytes_ = 0u;
    width_ = height_ = 0u;
    fresh_ = true;
    set_ = false;
}

void NrdPass::backend_gone() noexcept { release({}); }

bool NrdPass::prepare(Backend& backend, std::uint32_t width, std::uint32_t height, bool performance, const Retire& retire,
                      const std::chrono::steady_clock::time_point* until) {
    if (instance_ == nullptr || width != width_ || height != height_ || performance != performance_ || library_ != nrd_library()) {
        release(retire);
        library_ = nrd_library();
        if (library_ == nullptr) {
            return refuse("no denoiser is installed");
        }
        if (width == 0u || height == 0u ||
            library_->create(width, height, NEBULA_NRD_CHECKERBOARD | (performance ? NEBULA_NRD_PERFORMANCE_MODE : 0u), &instance_) != NEBULA_NRD_OK ||
            instance_ == nullptr) {
            instance_ = nullptr;
            return refuse("the denoiser's plug-in made no instance");
        }
        desc_.struct_size = sizeof(desc_);
        if (library_->get_desc(instance_, &desc_) != NEBULA_NRD_OK) {
            release(retire);
            return refuse("the denoiser's plug-in does not say what it needs");
        }
        width_ = width;
        height_ = height;
        performance_ = performance;
        programs_.assign(desc_.pipeline_count, kNoProgram);
    }
    if (!left()) {
        return true;
    }
    for (bool first = true; left(); first = false) {
        if (!first && until != nullptr && std::chrono::steady_clock::now() >= *until) {
            return true;
        }
        const bool kept = permanent_.size() < desc_.permanent_count;
        std::vector<std::uint32_t>& pool = kept ? permanent_ : transient_;
        const NebulaNrdPoolPicture& picture = (kept ? desc_.permanent : desc_.transient)[pool.size()];
        ImageFormat format{};
        const std::uint32_t part = std::max(picture.downsample, 1u);
        const std::uint32_t w = (width + part - 1u) / part, h = (height + part - 1u) / part;
        const std::uint32_t image = nrd_image_format(picture.format, format)
                                        ? backend.make_image(format, w, h, kept ? "Nebula RT Denoiser Kept" : "Nebula RT Denoiser Work")
                                        : kNoImage;
        if (image == kNoImage) {
            release(retire);
            return refuse("the device has no memory for the denoiser's pictures");
        }
        pool.push_back(image);
        bytes_ += backend.image_footprint(format, w, h, 1u).bytes;
    }
    std::fprintf(stderr, "[nrd] %u x %u, %s: %u + %u pictures, %.1f MB\n", width, height, performance ? "performance" : "quality", desc_.permanent_count,
                 desc_.transient_count, static_cast<double>(bytes_) / 1048576.0);
    return true;
}

bool NrdPass::begin(const NrdFrame& frame) {
    set_ = false;
    if (instance_ == nullptr || left() || frame.width != width_ || frame.height != height_ || frame.preset.performance != performance_ || frame.used_width == 0u ||
        frame.used_height == 0u || frame.used_width > width_ || frame.used_height > height_) {
        return refuse("its pictures are of another size");
    }
    NebulaNrdCommonSettings common{};
    common.struct_size = sizeof(common);
    const bool restart = frame.restart || fresh_;
    nrd_view_to_clip(frame, common.view_to_clip);
    nrd_jitter(frame, common.jitter);
    nrd_world_to_view(frame, common.world_to_view, common.world_to_view_before);
    common.used[0] = frame.used_width;
    common.used[1] = frame.used_height;
    common.size[0] = width_;
    common.size[1] = height_;
    std::memcpy(common.view_to_clip_before, restart ? common.view_to_clip : clip_before_, sizeof(clip_before_));
    std::memcpy(common.jitter_before, restart ? common.jitter : jitter_before_, sizeof(jitter_before_));
    std::memcpy(common.used_before, restart ? common.used : used_before_, sizeof(used_before_));
    if (restart) {
        std::memcpy(common.world_to_view_before, common.world_to_view, sizeof(common.world_to_view));
    }
    // The motion is in this frame's pixels, its third number in units of distance (rt_nrd_pack.hlsl).
    common.motion_scale[0] = 1.0f / static_cast<float>(frame.used_width);
    common.motion_scale[1] = 1.0f / static_cast<float>(frame.used_height);
    common.motion_scale[2] = 1.0f;
    common.milliseconds = std::clamp(frame.milliseconds, 0.1f, 500.0f);
    common.range = kRange;
    common.frame = frame.frame;
    common.restart = restart ? 2u : 0u;
    common.has_confidence = 1u;
    common.validation = frame.validation ? 1u : 0u;
    if (library_->set_common(instance_, &common) != NEBULA_NRD_OK) {
        return refuse("it takes the frame's view and size for wrong ones");
    }
    // What is left 0 is NVIDIA's own value; the least kind of a surface is 0, so that no light crosses from one kind to another (rt_nrd_pack.hlsl nrd_kind).
    NebulaNrdReblurSettings light{};
    light.struct_size = sizeof(light);
    std::copy(std::begin(kReach), std::end(kReach), light.hit_distance);
    light.max_frames = frame.preset.max_frames;
    light.max_fast_frames = kFastFrames;
    light.max_stabilized_frames = kStableFrames;
    light.history_fix_frames = kMendedFrames;
    light.diffuse_prepass_radius = kFirstReachBody;
    light.specular_prepass_radius = kFirstReachFaces;
    light.min_blur_radius = kReachLeast;
    light.max_blur_radius = kReachMost;
    light.anti_firefly = 1u;
    light.checkerboard = frame.preset.board ? 1u : 0u;
    light.reconstruct = frame.preset.reconstruct ? 1u : 0u;
    if (library_->set_reblur(instance_, &light) != NEBULA_NRD_OK) {
        return refuse("it takes no such settings for the light");
    }
    NebulaNrdSigmaSettings sun{};
    sun.struct_size = sizeof(sun);
    sun.max_stabilized_frames = kSunStableFrames;
    // The way to the sun in the world: back from the eye by the view's turn.
    float way[3]{};
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            way[column] += frame.eye_from_world[row][column] * frame.to_sun[row];
        }
    }
    const float length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    for (int column = 0; column < 3; ++column) {
        sun.to_light[column] = length > 0.0f ? way[column] / length : column == 1 ? 1.0f : 0.0f;
    }
    if (library_->set_sigma(instance_, &sun) != NEBULA_NRD_OK) {
        return refuse("it takes no such settings for the sun");
    }
    std::memcpy(clip_before_, common.view_to_clip, sizeof(clip_before_));
    std::memcpy(jitter_before_, common.jitter, sizeof(jitter_before_));
    std::memcpy(used_before_, common.used, sizeof(used_before_));
    fresh_ = false;
    set_ = true;
    return true;
}

std::uint32_t NrdPass::program(Backend& backend, std::uint32_t pipeline) {
    std::uint32_t& made = programs_[pipeline];
    if (made == kNoProgram) {
        ProgramCode code = nrd_program_code(*library_, desc_, desc_.pipelines[pipeline]);
        const auto known = std::find(names_.begin(), names_.end(), code.name);
        code.name = known != names_.end() ? known->c_str() : names_.emplace_back(code.name).c_str();
        made = backend.make_program_bytecode(code);
    }
    return made;
}

bool NrdPass::record(Backend& backend, std::uint32_t denoisers, const NrdImages& images, const Allocate& allocate) {
    const NebulaNrdDispatch* list = nullptr;
    std::uint32_t count = 0u;
    if (!set_ || library_->get_dispatches(instance_, denoisers, &list, &count) != NEBULA_NRD_OK || (list == nullptr && count != 0u)) {
        return refuse("it gave no dispatches");
    }
    BufferView constants{};
    std::array<std::uint32_t, kCodeReadsMost + kCodeWritesMost> bound{};
    for (std::uint32_t at = 0; at < count; ++at) {
        const NebulaNrdDispatch& one = list[at];
        if (one.pipeline >= desc_.pipeline_count || one.picture_count > bound.size() || one.constants_size > kCodeConstantsMost) {
            return refuse("a dispatch of its is not one of this renderer's");
        }
        for (std::uint32_t k = 0; k < one.picture_count; ++k) {
            const NebulaNrdBinding& of = one.pictures[k];
            const std::vector<std::uint32_t>& pool = of.picture == NEBULA_NRD_PERMANENT ? permanent_ : transient_;
            bound[k] = of.picture == NEBULA_NRD_PERMANENT || of.picture == NEBULA_NRD_TRANSIENT ? (of.index < pool.size() ? pool[of.index] : kNoImage)
                       : of.picture < images.size()                                             ? images[of.picture]
                                                                                                : kNoImage;
            if (bound[k] == kNoImage) {
                return refuse("a picture it asks for is not there");
            }
        }
        if (one.same_constants == 0u || constants.at == 0u) {
            const std::pair<void*, gpu::Address> memory = allocate(std::max(one.constants_size, 16u));
            if (memory.first == nullptr) {
                return refuse("the frame's upload memory is full");
            }
            if (one.constants_size != 0u) {
                std::memcpy(memory.first, one.constants, one.constants_size);
            }
            constants = {memory.second, std::max(one.constants_size, 16u)};
        }
        if (!backend.dispatch_bytecode(program(backend, one.pipeline), std::span(bound.data(), one.picture_count), constants, one.groups_x, one.groups_y)) {
            return refuse("one of its passes was not recorded");
        }
    }
    why_ = nullptr;
    return true;
}

}  // namespace galaxy::render::rt
