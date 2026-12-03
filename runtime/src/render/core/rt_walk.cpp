// SPDX-License-Identifier: GPL-3.0-only
// RtWalk (rt_walk.h): ray tracing's frame graph. Nothing here runs, allocates or calls the back end unless rt_active().
#include "render/core/rt_walk.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace galaxy::render::core {

namespace {

using rt::ImageFormat;

// By RtRes. A `Before` resource is made with its name's (history), so it has no image of its own.
constexpr RtResInfo kInfo[kRtResCount] = {
    {"none", ImageFormat::Rgba8, 1u, false},
    {"depth", ImageFormat::R16f, 1u, false},
    {"item-map", ImageFormat::R16f, 1u, false},
    {"motion", ImageFormat::Rg16f, 1u, false},
    {"guide", ImageFormat::Rgba16f, 1u, false},
    {"normals", ImageFormat::Rgba16f, 1u, false},
    {"material", ImageFormat::Rgba8, 1u, false},
    {"base", ImageFormat::Rgba8, 1u, false},
    {"lift", ImageFormat::R16f, 1u, false},
    {"sun-raw", ImageFormat::Rgba16f, 1u, false},
    {"di-diffuse", ImageFormat::Rgba16f, 1u, false},
    {"di-specular", ImageFormat::Rgba16f, 1u, false},
    {"di-reservoirs", ImageFormat::Rgba16f, 1u, true},
    {"di-reservoirs-before", ImageFormat::Rgba16f, 1u, false},
    {"di-hit-distance", ImageFormat::R16f, 1u, false},
    {"near-raw", ImageFormat::R16f, 1u, false},
    {"gi-raw", ImageFormat::Rgba16f, 1u, false},
    {"gi-reservoirs", ImageFormat::Rgba32ui, 1u, true},
    {"gi-reservoirs-before", ImageFormat::Rgba32ui, 1u, false},
    {"reflect-raw", ImageFormat::Rgba16f, 1u, false},
    {"specular-motion", ImageFormat::Rg16f, 1u, false},
    {"transmit-raw", ImageFormat::Rgba16f, 1u, false},
    {"volume-scatter", ImageFormat::Rgba16f, 4u, false},
    {"rr-diffuse", ImageFormat::Rgba8, 1u, false},
    {"rr-specular", ImageFormat::Rgba8, 1u, false},
    {"rr-normal-roughness", ImageFormat::Rgba16f, 1u, false},
};

// The resource a `Before` is the frame before's image of; the resource itself otherwise.
constexpr RtRes base_of(RtRes res) noexcept {
    return res == RtRes::DiReservoirsBefore ? RtRes::DiReservoirs : res == RtRes::GiReservoirsBefore ? RtRes::GiReservoirs : res;
}
constexpr bool is_before(RtRes res) noexcept { return base_of(res) != res; }

unsigned ceil_div(unsigned a, unsigned b) noexcept { return (a + b - 1u) / b; }

}  // namespace

const RtResInfo& rt_res_info(RtRes res) noexcept { return kInfo[static_cast<std::size_t>(res)]; }

RtPlan rt_plan(const RtPlanInput& in) noexcept {
    RtPlan plan;
    if (!rt::rt_active()) {
        plan.why = "ray tracing is not active";
        return plan;
    }
    if (!in.depth) {
        plan.why = "the renderer gives no scene depth";
    } else if (!in.item_map) {
        plan.why = "the renderer has no visibility map of the scene's items (the tracer's prepass is not there)";
    } else if (!in.scene) {
        plan.why = "the scene has no instance with a structure (nothing drawn, or its meshes wait for their builds)";
    }
    if (plan.why != nullptr) {
        return plan;
    }
    for (std::size_t i = 0; i < kRtNodeCount; ++i) {
        const RtNode& node = kRtNodes[i];
        if ((node.second_layer && !in.layer2) || (node.shader == RtShader::SharcClear && !in.cache_reset)) {
            continue;
        }
        plan.nodes[plan.count++] = static_cast<std::uint8_t>(i);
    }
    return plan;
}

RtWalk::RtWalk() noexcept {
    for (auto& set : images_) {
        set.fill(rt::kNoImage);
    }
}

RtWalk::~RtWalk() { stop(); }

bool RtWalk::start(gpu::Device* device, void* texture_layout) {
    if (backend_.started()) {
        return true;
    }
    // The back end asks rt_start_allowed itself and makes nothing when it says no.
    if (!backend_.start(device, texture_layout)) {
        return false;
    }
    sharc_hash_ = backend_.make_buffer(rt::kSharcHashBytes, "sharc-hash");
    sharc_data_ = backend_.make_buffer(rt::kSharcDataBytes, "sharc-data");
    if (sharc_hash_ == rt::kNoBuffer || sharc_data_ == rt::kNoBuffer) {
        std::fprintf(stderr, "[rt] the device has no memory for the radiance cache (%.0f MB): ray tracing is off\n",
                     static_cast<double>(rt::kSharcHashBytes + rt::kSharcDataBytes) / 1048576.0);
        stop();
        return false;
    }
    sharc_empty_ = true;
    history_ = false;
    last_frame_ = 0u;
    image_failures_ = 0u;
    return true;
}

void RtWalk::stop() noexcept {
    if (!backend_.started()) {
        return;
    }
    scene_.clear();
    geometry_.clear();
    retired_.clear();
    for (auto& set : images_) {
        set.fill(rt::kNoImage);  // the back end's stop frees its images and buffers
    }
    images_width_ = images_height_ = 0u;
    sharc_hash_ = sharc_data_ = rt::kNoBuffer;
    history_ = false;
    backend_.stop();
}

void RtWalk::want(std::uint64_t key, const rt::TriangleInput& input) {
    if (backend_.started()) {
        geometry_.want(key, input);
    }
}

void RtWalk::forget(std::uint64_t key) {
    if (backend_.started()) {
        geometry_.forget(key);
    }
}

std::uint32_t RtWalk::image(RtRes res) const noexcept {
    const RtRes base = base_of(res);
    const std::uint32_t slot = kInfo[static_cast<std::size_t>(base)].history ? (parity_ ^ (is_before(res) ? 1u : 0u)) : 0u;
    return images_[slot][static_cast<std::size_t>(base)];
}

void RtWalk::release_retired(std::uint64_t frame_index) noexcept {
    std::erase_if(retired_, [&](const std::pair<std::uint64_t, std::uint32_t>& entry) {
        if (frame_index <= entry.first + rt::kFramesToRelease) {
            return false;
        }
        backend_.free_image(entry.second);
        return true;
    });
}

void RtWalk::free_images(std::uint64_t frame_index) noexcept {
    for (auto& set : images_) {
        for (std::uint32_t& image : set) {
            if (image != rt::kNoImage) {
                retired_.emplace_back(frame_index, image);
                image = rt::kNoImage;
            }
        }
    }
    images_width_ = images_height_ = 0u;
    images_layer2_ = false;
    history_ = false;
}

// The images every pass of the graph writes, at this size (all of them or none).
bool RtWalk::ensure_images(unsigned width, unsigned height, bool layer2) {
    if (width == images_width_ && height == images_height_ && (images_layer2_ || !layer2)) {
        return true;
    }
    free_images(last_frame_);
    bool all = true;
    for (std::size_t i = 0; i < kRtNodeCount && all; ++i) {
        if (kRtNodes[i].second_layer && !layer2) {
            continue;
        }
        for (const RtRes res : kRtNodes[i].writes) {
            if (res == RtRes::None) {
                break;
            }
            const RtResInfo& info = kInfo[static_cast<std::size_t>(res)];
            for (unsigned set = 0; set < (info.history ? 2u : 1u) && all; ++set) {
                std::uint32_t& image = images_[set][static_cast<std::size_t>(res)];
                if (image != rt::kNoImage) {
                    continue;
                }
                image = backend_.make_image(info.format, std::max(width / info.divisor, 1u), std::max(height / info.divisor, 1u),
                                            info.name);
                all = image != rt::kNoImage;
            }
        }
    }
    if (!all) {
        // Nothing recorded names them yet: freed at once.
        for (auto& set : images_) {
            for (std::uint32_t& image : set) {
                if (image != rt::kNoImage) {
                    backend_.free_image(image);
                    image = rt::kNoImage;
                }
            }
        }
        return false;
    }
    images_width_ = width;
    images_height_ = height;
    images_layer2_ = layer2;
    return true;
}

bool RtWalk::bind_node(const RtNode& node, const RtFrameInput& in, rt::PassBinds& binds, unsigned, unsigned) const {
    unsigned read = 0u;
    for (const RtRes res : node.reads) {
        if (res == RtRes::None) {
            break;
        }
        switch (res) {
        case RtRes::Depth: binds.textures[0] = in.depth; continue;
        case RtRes::ItemMap: binds.textures[1] = in.item_map; continue;
        case RtRes::Motion: binds.textures[2] = in.motion; continue;
        default: break;
        }
        const std::uint32_t image_name = image(res);
        if (image_name == rt::kNoImage || read >= rt::kPassReads) {
            return false;
        }
        binds.reads[read++] = image_name;
    }
    unsigned written = 0u;
    for (const RtRes res : node.writes) {
        if (res == RtRes::None) {
            break;
        }
        const std::uint32_t image_name = image(res);
        if (image_name == rt::kNoImage || written >= rt::kPassWrites) {
            return false;
        }
        binds.writes[written++] = image_name;
    }
    if (node.cache == RtCache::Write) {
        binds.sharc_hash_write = sharc_hash_;
        binds.sharc_data_write = sharc_data_;
    } else if (node.cache == RtCache::Read) {
        binds.sharc_hash_read = sharc_hash_;
        binds.sharc_data_read = sharc_data_;
    }
    return true;
}

RtFrameReport RtWalk::frame(const RtFrameInput& in) {
    RtFrameReport report;
    if (!rt::rt_active() || !backend_.started()) {
        report.why = "ray tracing is not active";
        return report;
    }
    release_retired(in.frame_index);
    const auto tell = [&](const char* why) {
        report.why = why;
        if (why != told_) {
            told_ = why;
            std::fprintf(stderr, "[rt] frame %llu: no pass recorded: %s\n", static_cast<unsigned long long>(in.frame_index), why);
        }
    };
    if (in.commands == nullptr || in.width == 0u || in.height == 0u || !in.allocate) {
        tell("the frame gave no commands, size or upload memory");
        return report;
    }
    const unsigned slot = in.frame_slot;
    backend_.frame(slot);
    backend_.begin(in.commands, slot, in.descriptors);
    // The structures first: the builds the frame can afford, so a mesh built here can be named below.
    geometry_.frame(in.commands, slot, in.frame_index, in.budget_triangles);

    // The scene, in the order the caller gave: an instance whose mesh has no structure yet waits (and is asked for first
    // next frame, the nearest first).
    scene_.begin();
    std::vector<const RtInstanceIn*> placed;
    placed.reserve(in.instances.size());
    for (const RtInstanceIn& instance : in.instances) {
        const std::uint64_t name = geometry_.name(instance.key);
        if (name == 0u) {
            const float distance_sq = instance.rows[0][3] * instance.rows[0][3] + instance.rows[1][3] * instance.rows[1][3] +
                                      instance.rows[2][3] * instance.rows[2][3];
            geometry_.drawn_at(instance.key, distance_sq);
            continue;
        }
        scene_.add(instance.rows, instance.id, instance.mask, name, instance.faces, instance.kind);
        placed.push_back(&instance);
    }
    report.instances = static_cast<std::uint32_t>(scene_.instances().size());
    if (!scene_.instances().empty()) {
        const std::span<const rt::Instance> instances = scene_.instances();
        const RtUpload at = in.allocate(instances.size_bytes(), 16u);
        if (at.cpu != nullptr) {
            std::memcpy(at.cpu, instances.data(), instances.size_bytes());
            report.scene = scene_.build(at.gpu, in.frame_index);
        }
    }

    const bool cache_reset = in.cut || sharc_empty_;
    RtPlanInput plan_in;
    plan_in.scene = report.scene;
    plan_in.item_map = in.item_map.texture != nullptr;
    plan_in.depth = in.depth.texture != nullptr;
    plan_in.layer2 = in.second_layer;
    plan_in.cache_reset = cache_reset;
    const RtPlan plan = rt_plan(plan_in);
    if (plan.count == 0u) {
        tell(plan.why != nullptr ? plan.why : "nothing to trace");
        backend_.end();
        return report;
    }
    if (!ensure_images(in.width, in.height, in.second_layer)) {
        image_failures_ += 1u;
        tell("the device has no memory for the tracer's images");
        backend_.end();
        return report;
    }
    image_failures_ = 0u;
    told_ = nullptr;
    parity_ = static_cast<std::uint32_t>(in.frame_index & 1u);
    const bool history = history_ && !in.cut && last_frame_ + 1u == in.frame_index;

    // The item table (t1): 96 bytes an item, at the item's number; zero where no instance has it.
    std::uint32_t most_item = 0u;
    for (const RtInstanceIn* instance : placed) {
        most_item = std::max(most_item, instance->id);
    }
    const std::size_t item_bytes = (std::size_t{most_item} + 1u) * kRtItemWords * 4u;
    const RtUpload items = in.allocate(item_bytes, 256u);
    const RtUpload frame_constants = in.allocate(sizeof(RtFrameConstants), 256u);
    if (items.cpu == nullptr || frame_constants.cpu == nullptr) {
        tell("the frame's upload memory is full");
        backend_.end();
        return report;
    }
    std::memset(items.cpu, 0, item_bytes);
    for (const RtInstanceIn* instance : placed) {
        std::memcpy(static_cast<std::uint32_t*>(items.cpu) + std::size_t{instance->id} * kRtItemWords, instance->item.data(),
                    kRtItemWords * 4u);
    }
    std::uint32_t items_at = 0u;
    rt::PassBinds common;
    common.scene = scene_.structure();
    common.buffers[0] = backend_.view_of(items.gpu, item_bytes, items_at);
    std::uint32_t buffer_at[4] = {items_at, 0u, in.lights_at, in.emitters_at};
    common.buffers[2] = in.lights;
    common.buffers[3] = in.emitters;
    for (unsigned i = 0; i < rt::kPassMeshBuffers; ++i) {
        common.mesh[i] = in.mesh[i];
    }
    RtFrameConstants fc{};
    std::memcpy(fc.ray, in.ray, sizeof(fc.ray));
    std::memcpy(fc.depth, in.depth_terms, sizeof(fc.depth));
    std::memcpy(fc.viewport, in.viewport, sizeof(fc.viewport));
    fc.frame = static_cast<std::uint32_t>(in.frame_index);
    fc.history = history ? 1u : 0u;
    fc.reset = cache_reset ? 1u : 0u;
    fc.item_count = most_item + 1u;
    std::memcpy(fc.sun, in.sun, sizeof(fc.sun));
    std::memcpy(fc.world_from_eye, in.world_from_eye, sizeof(fc.world_from_eye));
    std::memcpy(fc.eye_from_before, in.eye_from_before, sizeof(fc.eye_from_before));
    fc.width = in.width;
    fc.height = in.height;
    fc.groups_x = ceil_div(in.width, 8u);
    fc.groups_y = ceil_div(in.height, 8u);
    fc.history_scale = std::clamp(in.history_scale, 0.5f, 4.0f);
    fc.jitter[0] = in.jitter[0];
    fc.jitter[1] = in.jitter[1];
    fc.flags = (in.sun[0] != 0.0f || in.sun[1] != 0.0f || in.sun[2] != 0.0f ? 1u : 0u) | (in.under_water ? 2u : 0u);
    std::memcpy(fc.buffer_at, buffer_at, sizeof(buffer_at));
    std::memcpy(frame_constants.cpu, &fc, sizeof(fc));
    common.constants = {frame_constants.gpu, sizeof(RtFrameConstants)};

    // Every pass in its order. A pass whose inputs an earlier pass of this frame did not write (no shader in this build,
    // the driver refused it) is not recorded: its outputs stay unwritten, so nothing reads them.
    std::array<std::uint8_t, kRtResCount> written{};
    int cache_use = -1;  // -1 not yet this frame, 0 write, 1 read
    for (std::uint32_t n = 0; n < plan.count; ++n) {
        const std::size_t node_index = plan.nodes[n];
        const RtNode& node = kRtNodes[node_index];
        bool ready = true;
        for (const RtRes res : node.reads) {
            if (res == RtRes::None) {
                break;
            }
            if (rt_res_external(res) || (is_before(res) && history)) {
                continue;
            }
            if (is_before(res)) {
                continue;  // no history this frame: bound (the shader reads none: constants.history is 0)
            }
            ready = ready && written[static_cast<std::size_t>(res)] != 0u;
        }
        rt::PassBinds binds = common;
        ready = ready && bind_node(node, in, binds, in.width, in.height);
        if (ready && node.cache != RtCache::None) {
            const int want = node.cache == RtCache::Read ? 1 : 0;
            if (cache_use != want) {
                backend_.buffer_for(sharc_hash_, want == 1);
                backend_.buffer_for(sharc_data_, want == 1);
                cache_use = want;
            }
        }
        const RtUpload pass = ready ? in.allocate(256u, 256u) : RtUpload{};
        if (ready && pass.cpu == nullptr) {
            ready = false;
        }
        bool done = false;
        if (ready) {
            RtPassConstants pc{};
            pc.pass[0] = node.second_layer ? 1u : 0u;
            std::memcpy(pass.cpu, &pc, sizeof(pc));
            binds.pass_constants = {pass.gpu, 256u};
            unsigned groups_x = ceil_div(std::max(in.width / node.divisor, 1u), 8u);
            unsigned groups_y = ceil_div(std::max(in.height / node.divisor, 1u), 8u);
            if (node.shader == RtShader::SharcClear || node.shader == RtShader::SharcResolve) {
                groups_x = kSharcGroupsX;
                groups_y = kSharcGroupsY;
            }
            done = backend_.dispatch(node.shader, binds, groups_x, groups_y);
        }
        if (done) {
            report.ran[node_index] = 1u;
            ++report.recorded;
            for (const RtRes res : node.writes) {
                if (res != RtRes::None) {
                    written[static_cast<std::size_t>(res)] = 1u;
                }
            }
            if (node.cache == RtCache::Write) {
                sharc_empty_ = false;
            }
        } else {
            ++report.refused;
        }
    }
    // The cache is back in write use at the next frame's first writing pass (above); nothing to do for it here.
    backend_.end_counters();
    backend_.end();
    history_ = report.recorded != 0u;
    last_frame_ = in.frame_index;
    if (report.recorded == 0u) {
        tell("no pass could be recorded (this build holds no tracer shaders, or the driver refused them)");
    }
    return report;
}

}  // namespace galaxy::render::core
