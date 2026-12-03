// SPDX-License-Identifier: GPL-3.0-only
// RenderCore's side of ray tracing (core/rt_walk.h): starting and stopping the tracer with the config.ini flag and the device,
// handing it the meshes the registries place, and giving it the frame at the scene's opaque end. Built only into the
// Direct3D 12 and Vulkan renderers (NEBULA_RT_HOST). Everything here asks `rt_` first, which exists only while the tracer
// runs, so with ray tracing off nothing below does more than that test.
#include "galaxy/render/render_core.h"

#if defined(NEBULA_RT_HOST)

#include "galaxy/render/affine.h"
#include "galaxy/render/ambient_occlusion_shape.h"
#include "galaxy/render/rt/rt_active.h"
#include "render/core/rt_walk.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace galaxy::render {

namespace {

// Triangles of structures the tracer builds in one frame (rt::Geometry::frame): the builds spread over frames rather than
// spike one. Measured builds will replace this (the old tracer timed them per GPU).
constexpr std::uint64_t kRtBuildBudget = 32000u;

}  // namespace

// The flag is read at the start of every render chunk: a change in config.ini, or the device gone and come back, starts or
// stops the tracer here, between frames.
void RenderCore::rt_follow_setting() {
    const bool wanted = get_render_config().ray_tracing_enabled;
    rt::set_rt_wanted(wanted);
    if (rt_ != nullptr) {
        if (!wanted || rt_->gave_up()) {
            std::fprintf(stderr, "[rt] ray tracing is off%s\n", wanted ? " until the setting is turned on again (the tracer gave up)" : "");
            renderer_.rt_wait_idle();  // nothing the GPU still reads goes before it has finished
            rt_stop();
            rt_gave_up_ = wanted;
        }
        return;
    }
    if (!wanted) {
        rt_gave_up_ = false;
        rt_refusal_told_ = false;
        return;
    }
    if (rt_gave_up_) {
        return;
    }
    if (!rt_capable(rt_caps())) {
        if (!rt_refusal_told_) {
            rt_refusal_told_ = true;
            (void)rt::rt_start_allowed("renderer");  // logs why, once
        }
        return;
    }
    rt_start();
}

void RenderCore::rt_start() {
    rt_ = new core::RtWalk;
    if (!rt_->start(renderer_.device(), renderer_.rt_texture_layout())) {
        delete rt_;
        rt_ = nullptr;
        rt_gave_up_ = true;
        std::fprintf(stderr, "[rt] the device did not start the tracer: ray tracing is off\n");
        return;
    }
    // Meshes placed before it started want their structures too.
    registries_.for_each_placed_mesh([this](std::uint32_t id, const core::GpuMesh& mesh) { rt_want(id, mesh); });
    std::fprintf(stderr, "[rt] ray tracing started\n");
}

void RenderCore::rt_stop() noexcept {
    if (rt_ != nullptr) {
        rt_->stop();
        delete rt_;
        rt_ = nullptr;
    }
}

// A mesh is traced through a structure built once from its vertices as they lie. A mesh whose vertices carry matrices of
// their own (skinned) or a site's vertices (one stream with its own stride) need a step of their own (spec 2.1 pass 1,
// RT_SkinAndOMM) and are not asked for here.
void RenderCore::rt_want(std::uint32_t id, const core::GpuMesh& mesh) {
    if (rt_ == nullptr || mesh.site_stride != 0u || mesh.matrices != 0u || mesh.positions == 0u || mesh.indices == 0u ||
        mesh.vertex_count == 0u) {
        return;
    }
    rt::TriangleInput input;
    input.positions = mesh.positions;
    input.position_stride = 12u;
    input.vertex_count = mesh.vertex_count;
    input.indices = mesh.indices;
    input.index_count = mesh.index_count;
    input.index_bytes = mesh.index_bytes;
    rt_->want(id, input);
}

void RenderCore::rt_meshes(const core::RegistryOps& ops) {
    if (rt_ == nullptr) {
        return;
    }
    for (const auto& [id, mesh] : ops.meshes) {
        rt_want(id, mesh);
    }
    for (const std::uint32_t id : ops.freed_meshes) {
        rt_->forget(id);
    }
}

// The frame at the scene's opaque end, where its depth is final: the structures' builds, the scene, the passes. With the
// tracer started but without what the passes read (see RtFrameReport::why) it still builds structures ahead and records
// no pass.
void RenderCore::rt_scene_end(const NebulaFramePass& pass) {
    if (rt_ == nullptr || !rt::rt_active() || !scene_phase_ || pass.scene_view == NEBULA_NONE32 || pass.scene_camera == NEBULA_NONE32) {
        return;
    }
    const NebulaFrameList& list = *walk_.now->list;
    const NebulaFrameView& view = list.views[pass.scene_view];
    const ScaledViewport viewport = viewport_pixels(view.viewport, renderer_.frame_map());
    if (view.orthographic != 0u || !viewport.valid()) {
        return;
    }
    const SceneView camera = scene_depth_view(walk_view_projections_[pass.scene_view], viewport);
    const Renderer::RtCommands commands = renderer_.rt_commands_begin();
    rt::TextureView depth{};
    unsigned width = 0u, height = 0u;
    if (!renderer_.rt_depth_begin(depth, width, height)) {
        renderer_.rt_commands_end();
        return;
    }
    core::RtFrameInput in;
    ao::Constants eye{};
    if (ao::make_constants(camera, width, height, 1u, false, eye)) {
        in.commands = commands.commands;
        in.descriptors = commands.descriptors;
        in.frame_slot = renderer_.frame_slot();
        in.frame_index = frame_index_;
        in.width = width;
        in.height = height;
        in.depth = depth;
        // Not given today, and so not guessed: the tracer's visibility map of the scene's items and the motion vectors (the
        // prepass targets were removed with the old tracer), the instances' matrices (the compose pass makes the rows on the
        // GPU; the CPU holds none), the world lights and emitters (the frame list no longer carries them).
        in.allocate = [this](std::size_t bytes, std::size_t alignment) {
            const UploadRing::Allocation at = renderer_.constant_ring().allocate(bytes, alignment);
            return core::RtUpload{at.cpu, at.gpu};
        };
        std::memcpy(in.ray, eye.ray, sizeof(in.ray));
        std::memcpy(in.depth_terms, eye.depth, sizeof(in.depth_terms));
        std::memcpy(in.viewport, eye.viewport, sizeof(in.viewport));
        const Affine34& view_now = walk_cameras_[pass.scene_camera];
        Affine34 world_from_eye{};
        const bool invertible = affine_inverse(view_now, world_from_eye);
        std::memcpy(in.world_from_eye, world_from_eye.data(), sizeof(in.world_from_eye));
        Affine34 eye_from_before = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        Affine34 world_from_before{};
        if (rt_->view_before_known && affine_inverse(rt_->view_before, world_from_before)) {
            eye_from_before = affine_multiply(view_now, world_from_before);
        }
        std::memcpy(in.eye_from_before, eye_from_before.data(), sizeof(in.eye_from_before));
        rt_->view_before = view_now;
        rt_->view_before_known = invertible;
        in.cut = walk_.now->cut || walk_.time.reset || !invertible;
        in.budget_triangles = kRtBuildBudget;
        const core::RtFrameReport report = rt_->frame(in);
        // The renderer's outside denoiser (DLSS Ray Reconstruction, present only with the plug-in installed) takes the guides
        // the frame's RrGuides pass wrote, raw signals aside; without them it evaluates as DLSS alone.
        if (rt::Denoiser* denoiser = renderer_.rt_denoiser(); denoiser != nullptr) {
            bool guided = false;
            for (std::size_t i = 0; i < core::kRtNodeCount; ++i) {
                guided = guided || (core::kRtNodes[i].shader == RtShader::RrGuides && report.ran[i] != 0u);
            }
            rt::DenoiseGuides guides{};
            if (guided) {
                rt::Backend& backend = rt_->backend();
                guides.diffuse_albedo = backend.image_to_sample(rt_->image(core::RtRes::RrDiffuse));
                guides.specular_albedo = backend.image_to_sample(rt_->image(core::RtRes::RrSpecular));
                guides.normal_roughness = backend.image_to_sample(rt_->image(core::RtRes::RrNormalRoughness));
                guides.hit_distance = backend.image_to_sample(rt_->image(core::RtRes::ReflectRaw));  // the distance in its alpha
                std::memcpy(guides.world_to_view, view_now.data(), sizeof(guides.world_to_view));
                guides.valid = guides.diffuse_albedo != nullptr && guides.specular_albedo != nullptr &&
                               guides.normal_roughness != nullptr && guides.hit_distance != nullptr;
            }
            denoiser->guides(guides);
        }
    }
    renderer_.rt_depth_end();
    renderer_.rt_commands_end();
}

}  // namespace galaxy::render

#endif  // NEBULA_RT_HOST
