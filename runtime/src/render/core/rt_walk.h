// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// RtWalk: ray tracing's part of a frame (spec 2.1), the host side of the passes the tracer's shaders make
// (runtime/shaders/rt). One RtWalk is made when ray tracing starts (RenderCore::rt_start, only after rt_start_allowed said
// yes) and let go when it stops, so with the setting off, on a device that cannot trace, or on Direct3D 11 and Android
// nothing of it exists: no back end, no pages, images or buffers, and the frame schedules no pass (spec row 14). Every
// entry below also asks rt_active() first.
//
// What a frame does, in order, all of it on the graphics card from what the frame already holds there:
//   the structures' builds within a budget (rt::Geometry::frame);
//   Instances    the scene's instances from the frame's rows (rt_instances.hlsl): the compose pass's rows are each draw
//                matrix's eye from mesh, so the tracer's instances lie where the frame draws them and the CPU reads no
//                pose; then the top-level structure over them (rt::Scene::build_placed);
//   then kRtNodes in order:
//     PrimaryVis   the visibility buffer: a camera ray a pixel, the item and triangle it meets where the frame's depth
//                  has that surface (rt_primary_vis.hlsl), read at t6 by every later pass: no raster prepass
//     Surface      the surfaces of what it names (rt_surface.hlsl): distance and object, normals, motion, material, colour
//     Sun          the sun's visibility, one ray a pixel (rt_sun.hlsl)
//     Apply        the factor the renderer multiplies the scene's colour by (rt_apply.hlsl; RenderCore::rt_scene_end)
//   or, for the reference picture (--diagnostics rt-reference, RtFrameInput::reference), PrimaryVis and Surface, then the
//   Sun pass kRtReferenceSamples times, each with the next sample of its sequence, added into a running mean with no
//   filter (rt_accumulate.hlsl), and Apply from that mean: the same model at 1024 samples a pixel, the truth the
//   real-time picture is measured against (tools/rt_verify).
//   or, for the path-traced reference (--diagnostics rt-paths, RtFrameInput::paths), PrimaryVis and Surface, then the
//   path tracer once a frame, kRtPathsEach paths a pixel added into running means of V, D, I and R kept over the frames
//   while the view and the world hold (rt_reference.hlsl; up to kRtPathsMost paths), those means as the images a denoiser leaves
//   (rt_reference_out.hlsl), and the real-time composite over them (ReflectOut, the lit Apply); with water or glass in
//   the frame, the clear layer with T the path tracer's too (rt_transmit_ref.hlsl), its mirror ray ending in the
//   radiance cache kept up as in real time.
// The bindings of each node are the shaders' own registers, by position (rt_bindings.hlsli: t9 up read, u0 up written),
// as the ray-tracing branch's walk bound the same shaders (51ccb7646 rt_walk.cpp rt_pass_surface, rt_pass_sun). The radiance cache's buffers (SHaRC, spec 2.2) are made at the start; its passes join the graph with
// the indirect light that reads them.
//
// What a frame needs that it was not given is checked, not guessed: with no instance with a structure, no depth, or no
// rows, the frame records no pass and says why once (RtFrameReport::why).

#include "galaxy/render/affine.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_fluid_stage.h"
#include "galaxy/render/rt/rt_nrd_pass.h"
#include "galaxy/render/rt/rt_transient_heap.h"
#include "galaxy/render/rt/rt_omm_upload.h"
#include "galaxy/render/rt/rt_pose_streams.h"
#include "galaxy/render/rt/rt_water_device.h"
#include "galaxy/render/rt/rt_water_scene.h"
#include "galaxy/render/rt/vis_buffer.h"
#include "render/core/rt_records.h"
#include "render/core/rt_emitters.h"
#include "render/core/rt_item_changes.h"
#include "render/rt/rt_geometry.h"
#include "render/rt/rt_pose_pass.h"
#include "render/rt/rt_scene.h"
#include "rt_game_bridge.h"
#include "rt_warming.h"

#include <nebula_frame_list.h>
#include <nebula_game_api.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace galaxy::render::core {

// The tracer's images (Backend::make_image), made when the first frame that needs them runs. A `Before` resource is the
// same image pair as its name's, the frame before's of the two (history).
enum class RtRes : std::uint8_t {
    None,
    ItemMap,                                           // the visibility buffer: item from 1, triangle (rg32ui)
    Guide, GuideBefore, Normals, NormalsBefore, Motion, Material, Base,  // the surfaces (rt_surface.hlsl u0-u4)
    SurfaceGroups,  // which groups of 8 x 8 pixels show one: the last walk that found it there, a word each (rt_surface_groups.hlsli)
    SunRaw,  // the sun's V as traced, a how far off what stands on the ray (rt_sun.hlsl)
    SunOut,  // V as the denoiser leaves it (rt_nrd_words.hlsli), which its next frame begins from, or the path-traced reference (rt_reference_out.hlsl)
    // The game's lamps (rt_lights.hlsl): one light a pixel, its reservoir, its highlight over what the surface mirrors.
    LightsRaw, Reservoirs, ReservoirsBefore, LightsSpec,
    LightsWhole, LightsWholeBefore,  // how bright they and the lines would be with nothing in their way: what the built-in denoiser knows a light's change by
    // The glowing lines (rt_lines.hlsli): each tile's segments; what they lay on a pixel and show at it, unshadowed, and the segment to ask; the one asked for by
    // their light alone, with how bright that is.
    LineTiles, LineLight, LineShine, LinePick, LineTry,
    // The sky and bounce light (rt_indirect.hlsl) at every pixel (a checkerboard below Ultra): its reservoirs (the sample's place,
    // normal and M; its light and W), I raw (rgb, a the sample's way; -1 no ray this frame).
    GiReservoirs, GiReservoirsBefore, GiWeights, GiWeightsBefore, IndirectRaw,
    // The light on what the screen shows, the lamps' and the bounce's in one, a word a pixel: what a ray that meets such a thing takes in the next frame. The denoised
    // light (rt_reflect_out.hlsl), or where another denoiser follows this frame's rays alone, by the pass that holds those (rt_raw_hold.hlsl).
    LightSeen, LightSeenBefore,
    // The raw signals as the composite takes them where another denoiser follows, a word a pixel each: the lamps' light, their highlights, the bounce, the reflections, their lone bright
    // rays held to what is about them where they were cast.
    LampsHeld, ShineHeld, BounceHeld, MirrorHeld,
    // The reflections (rt_reflect.hlsl): R raw (rgb the radiance seen, a the ray's length: 0 not traced, -1 no ray this frame); of what the
    // ray met: xy how far its image moved on the picture, pixels, previous less current; z 1 where it moves by itself, 2 more where it changes; w how surely the
    // image is that one point's, 0 to 1 (0: nothing met).
    ReflectRaw, ReflectHitInfo,
    // What each mirror ray met first (rt_hit_record.hlsli), and the order that is lit in (rt_hit_order.hlsl); the bounce rays' the same.
    ReflectHits, ReflectOrder, IndirectHits, IndirectOrder,
    // What the built-in denoiser takes (rt_nrd_pack.hlsl; the sun's two rt_sun.hlsl): the depth, the surface (normal, roughness, kind), the motion, the two lights, how far
    // their histories are to be trusted, the shade's soft edge and what comes through it; and its picture of all these (rt-signal-near: 6), made where that is asked for.
    NrdViewZ, NrdSurface, NrdMotion, NrdDiffuse, NrdSpecular, NrdDiffuseTrust, NrdSpecularTrust, NrdSoftEdge, NrdShade, NrdShown,
    // Two lights as the composite takes them, denoised or the path-traced reference's (rt_nrd_words.hlsli, rt_reference_out.hlsl): the lamps' and the bounce's in one, the
    // reflections and the lamps' highlights in one.
    DiffuseOut, SpecularOut,
    // The opaque layer's specular picture (rgb) and its diffuse share (a), which the apply composes.
    Mirror,
    BlueNoise,                                         // the samples' noise (rt_sample.hlsli t20), filled once
    // What the renderer multiplies the scene's colour by, and what it then adds: the traced colour. A packed colour each (rt_light_words.hlsli).
    Factor, Added,
    MeanA, MeanB,                                      // the reference's running mean, by turns (rgb the mean, a samples)
    // The path-traced reference's running means (rt_reference.hlsl), this frame's and the frame before's: V (a its
    // paths), D (a the facing), I (a 1 on a surface), R (a 1 where the pixel mirrors).
    PathV, PathVBefore, PathD, PathDBefore, PathI, PathIBefore, PathR, PathRBefore,
    PathT, PathTBefore,  // the clear layer's T, the path tracer's (rt_transmit_ref.hlsl): rgb the mean, a its paths
    // The guides of an outside denoiser that takes the composited picture (DLSS Ray Reconstruction: rt_rr_guides.hlsl),
    // made only while one asks (RtFrameInput::guides): the diffuse and specular albedos, the world normal and
    // roughness, the reflection ray's length, the bounce ray's length, the reflection's motion; the roughness apart, for a
    // denoiser that takes it so and neither of the two before it (rt_guide_made).
    RrDiffuse, RrSpecular, RrNormalRoughness, RrHit, RrDiffuseHit, RrSpecularMotion, RrRoughness,
    // The clear layer (water, glass, ice: the nearest such blended surface in front of the opaque depth): its visibility
    // buffer, the tiles that hold any of it (rt_clear_tiles.hlsli), its surfaces (rt_surface.hlsl's second layer), the item each pixel names, the sun's visibility on it (SunRaw2 as
    // traced, SunSoftRows2 and SunSoft2 as rt_sun_soft.hlsl filters it, along the rows and then down the columns), T
    // (rt_transmit.hlsl: what comes through it toward the eye), and its colour, which the renderer draws over the scene by
    // its alpha (rt_clear.hlsl: a 1 where it covers; RenderCore::rt_clear_over): rgb light where its filter over time follows, which
    // averages light (ClearAverage: rgb, a the frames held and the cover) and writes it toned and under the fog
    // (ClearShown: rt_clear_time.hlsl) for the renderer to draw; with no such filter, in the display's range itself. The
    // guide keeps the frame before's for its test of the same surface. Shape2 is the surface's smooth normal whole
    // (octahedral, two halves): the guide's packed one is 1.5 degree steps, and a fall's sheet bent by its ribs against
    // that shape turned its way out in those steps, a staircase in what its curved lip shows (Beach Bowl, 12-17).
    ItemMap2, ClearTiles, Guide2, Guide2Before, Normals2, Motion2, Material2, Base2, LayerItem, Shape2, SunRaw2, SunSoftRows2, SunSoft2, Transmit, Clear,
    ClearAverage, ClearAverageBefore, ClearShown,
    ClearMirror,  // how far the clear layer's mirror ray went (rt_clear.hlsl g_mirror_way), for its filter over time
    // The light in the air (rt_volume.hlsl, froxels of the scene camera's view: kRtFroxels): the stage's light reaching
    // each cell (rgb, a the sun's V) and its lamps' part apart (rgb, a the sky's openness), each with the frame before's;
    // then the air in front of each cell integrated from the eye (rt_scatter.hlsl: rgb the light the air scatters toward
    // the eye, a what it lets through), which the apply and the clear layer read at their own depth.
    Volume, VolumeBefore, VolumeLights, VolumeLightsBefore, Scatter,
    Count
};
inline constexpr std::size_t kRtResCount = static_cast<std::size_t>(RtRes::Count);

// What a pass does with the radiance cache's two tables (rt_sharc.hlsl): Read, of the one at rest; Add, the update, which reads that one too and adds its
// samples to the other, so it runs beside every reader; Write, of the one at rest: the resolve, past them all, and the clear, before them.
enum class RtCache : std::uint8_t { None, Write, Read, Add };

// How a pass's groups cover its picture: 8 x 8 pixels a group; 16 x 16 pixels a group ((size + 15) / 16 groups a
// side: the sun's penumbra tiles, rays and filters); the noise image's 128 x 128
// texels. Cells: 64 of the radiance cache's slots a group (rt::kSharcCells);
// Sparse: 8 x 8 of one pixel in a square of rt_sharc_stride a side (the cache's update rays).
// Froxels: 8 x 8 cells of one slice a group, kRtFroxels; FroxelColumns: 8 x 8 columns of froxels a group.
// ClearTiles: the tiles that hold any of the clear layer or did the frame before (rt_clear_tiles.hlsli), their groups counted by "primary-vis-clear".
// RaySquares: 32 x 32 of a pass's rays a group (rt_hit_order.hlsl).
// TilePairs: two tiles of 16 x 16 pixels side by side a group (rt_line_light.hlsl).
enum class RtGrid : std::uint8_t { Pixels, Tiles, Noise, Cells, Sparse, Froxels, FroxelColumns, ClearTiles, RaySquares, TilePairs };
// The kinds of clear tile, as rt_clear_tiles.hlsli lists them; the bytes a kind's counts take (kTileCountBytes): its tiles, then its groups
// (three uint32) where a group covers 16 x 16, 16 x 8 and 8 x 8 pixels.
enum class RtClearTiles : std::uint32_t { Any, Water, Glass, Fall, Count };
inline constexpr std::uint32_t kRtTileKinds = static_cast<std::uint32_t>(RtClearTiles::Count), kRtTileCountBytes = 40u;
inline constexpr std::uint32_t kRtTileBlocks = 16384u;  // the blocks of 64 x 64 pixels a picture may have (rt_primary_vis.hlsl block_words)
// The light volume's cells across, down and in depth (rt_volume.hlsl, rt_scatter.hlsl kCells).
inline constexpr unsigned kRtFroxels[3] = {96u, 54u, 48u};
inline constexpr std::uint32_t kRtSharcMostSamples = 32u;
// The cache's update rays a frame: one pixel in a stride by stride block, by the sky and bounce light's level
// (rt_sharc_stride, after the parts word's helpers): High and Ultra one pixel in 36 (kRtSharcWideStride, the nearest
// square stride to one in 32), Medium one in 64, Low one in 100. The cache's cells are world-sized (by their distance
// from the eye, rt_sharc.hlsli), so the paths a frame set how fast each fills.
inline constexpr unsigned kRtSharcWideStride = 6u;
inline constexpr unsigned kRtSharcMediumStride = 8u;
inline constexpr unsigned kRtSharcLowStride = 10u;

// One pass of the frame graph. `reads` and `writes` are by register: reads[i] is t(9 + i), writes[i] u(i); None leaves
// the register unbound. The blue noise is bound at t20 for every pass that names no read of its own there (rt_sample.hlsli), and the renderer's depth and the
// visibility buffer at t5 and t6.
struct RtNode {
    RtShader shader;
    const char* name;
    RtRes reads[rt::kPassReadsAll];
    RtRes writes[rt::kPassWrites];
    RtCache cache;
    RtGrid grid;
    std::uint8_t step;  // b1 g_pass.y: a filter's step
    std::uint8_t last;  // b1 g_pass.z: 1 on a filter's last step
    bool reference = false;  // a node of the reference picture's frame alone
    bool indirect = false;   // a node of the sky and bounce light (planned where its part is on)
    bool reflect = false;    // a node of the reflections (planned where their part is on)
    bool clear = false;      // a node of the clear layer: t6 is its visibility buffer, g_pass.x 1 (planned with RtPlan::clear)
    bool volume = false;     // a node of the light in the air (planned with RtPlan::volume)
    bool paths = false;      // a node of the path-traced reference's frame alone (RtPlan::paths)
    bool guides = false;     // a node of an outside denoiser's frame alone (RtPlan::guides): its guides
    bool raw = false;        // a node of the raw signals' composite (RtPlan::raw)
    bool denoised = false;   // a node of the built-in denoiser's frame alone (RtPlan::denoised)
};
// The shader of a node that is the denoiser plug-in's (rt::NrdPass): none of this build's.
inline constexpr RtShader kRtByPlugin = RtShader::Count;

// The frame graph in its order. A resource read must be written by an earlier node, be a `Before`, or be the blue noise
// (rt_walk_tests.cpp checks it for every node).
inline constexpr RtNode kRtNodes[] = {
    {RtShader::PrimaryVis, "primary-vis", {}, {RtRes::ItemMap}, RtCache::None, RtGrid::Tiles, 0u, 0u},
    // The clear layer's surfaces before the opaque layer's: the ground water hides whole is named no surface (rt_surface.hlsl).
    {RtShader::PrimaryVis, "primary-vis-clear", {}, {RtRes::ItemMap2, RtRes::ClearTiles, RtRes::Guide2}, RtCache::None, RtGrid::Tiles, 0u, 0u, false, false, false, true},
    {RtShader::Surface, "surface-clear", {},
     {RtRes::Guide2, RtRes::Normals2, RtRes::Motion2, RtRes::Material2, RtRes::Base2, RtRes::LayerItem, RtRes::Shape2}, RtCache::None,
     RtGrid::ClearTiles,
     0u, 0u, false, false, false, true},
    {RtShader::Surface, "surface", {RtRes::Guide2, RtRes::Material2}, {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material, RtRes::Base, RtRes::None, RtRes::None, RtRes::SurfaceGroups},
     RtCache::None, RtGrid::Pixels, 0u, 0u},
    {RtShader::Sun, "sun", {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material}, {RtRes::SunRaw}, RtCache::None, RtGrid::Tiles, 0u, 0u},
    // The same where the built-in denoiser follows: with the frame before's shadow, which says where a second ray is worth it, and the two forms that denoiser takes.
    {RtShader::Sun, "sun-shade", {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material, RtRes::SunOut, RtRes::GuideBefore},
     {RtRes::SunRaw, RtRes::NrdSoftEdge, RtRes::NrdShade}, RtCache::None, RtGrid::Tiles, 0u, 1u, false, false, false, false, false, false, false, false, true},
    // The glowing lines before the lamps, whose pass casts their shadow ray (not dispatched on a frame without one: rt_optional_read).
    {RtShader::Lines, "lines", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Base}, {RtRes::LineTiles}, RtCache::None, RtGrid::Tiles, 0u, 0u},
    {RtShader::LineLight, "line-light", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::None, RtRes::LineTiles},
     {RtRes::LineLight, RtRes::LineTry}, RtCache::None, RtGrid::TilePairs, 0u, 0u},
    {RtShader::LineShine, "line-shine", {RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Base, RtRes::LineTiles, RtRes::LineTry},
     {RtRes::LineShine, RtRes::LinePick}, RtCache::None, RtGrid::TilePairs, 0u, 0u},
    {RtShader::Lights, "lights",
     {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::ReservoirsBefore, RtRes::GuideBefore, RtRes::Material, RtRes::Base, RtRes::LineLight,
      RtRes::LineShine, RtRes::LinePick, RtRes::LineTiles},
     {RtRes::LightsRaw, RtRes::Reservoirs, RtRes::LightsSpec, RtRes::LightsWhole}, RtCache::None, RtGrid::Pixels, 0u, 0u},
    // The sky and bounce light. The radiance cache: cleared where it is new or the stage (or its anchor) changed
    // (RtWalk::frame runs it then alone); the gather and the reflections read the table the frame before's resolve wrote.
    {RtShader::SharcClear, "sharc-clear", {}, {}, RtCache::Write, RtGrid::Cells, 0u, 0u, false, true},
    // Low's sky light: its rays look for the open sky alone, and no reservoir is kept (RtPlanInput::bounce).
    {RtShader::IndirectSky, "indirect-sky", {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material}, {RtRes::IndirectRaw}, RtCache::None,
     RtGrid::Pixels, 0u, 0u, false, true},
    // The bounce in three passes: the rays, the order of what they met, its light.
    {RtShader::IndirectTrace, "indirect-trace",
     {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material, RtRes::GiReservoirsBefore, RtRes::GiWeightsBefore, RtRes::None, RtRes::GuideBefore},
     {RtRes::IndirectHits}, RtCache::None, RtGrid::Pixels, 0u, 0u, false, true},
    {RtShader::HitOrder, "indirect-order", {RtRes::IndirectHits}, {RtRes::IndirectOrder}, RtCache::None, RtGrid::RaySquares, 0u, 0u, false, true},
    {RtShader::Indirect, "indirect",
     {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material, RtRes::GiReservoirsBefore, RtRes::GiWeightsBefore,
      RtRes::LightSeenBefore, RtRes::GuideBefore, RtRes::SunRaw, RtRes::IndirectHits, RtRes::IndirectOrder},
     {RtRes::GiReservoirs, RtRes::GiWeights, RtRes::IndirectRaw}, RtCache::Read, RtGrid::Pixels, 0u, 0u, false, true},
    // The reflections, where their part is on: they shade what their rays meet (the shading frame and the radiance
    // cache, which run for them whatever the sky and bounce light's part). Three passes: the rays, the order of what they met, its light.
    {RtShader::ReflectTrace, "reflect-trace",
     {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material, RtRes::None, RtRes::None, RtRes::Base}, {RtRes::ReflectHits}, RtCache::None,
     RtGrid::Pixels, 0u, 0u, false, false, true},
    {RtShader::HitOrder, "reflect-order", {RtRes::ReflectHits}, {RtRes::ReflectOrder}, RtCache::None, RtGrid::RaySquares, 0u, 0u, false, false, true},
    {RtShader::Reflect, "reflect",
     {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::Material, RtRes::LightSeenBefore, RtRes::NormalsBefore, RtRes::Base, RtRes::None,
      RtRes::ReflectHits, RtRes::GuideBefore, RtRes::ReflectOrder},
     {RtRes::ReflectRaw, RtRes::ReflectHitInfo}, RtCache::Read, RtGrid::Pixels, 0u, 0u, false, false, true},
    // The built-in denoiser: this frame's rays in the forms it takes, then its own passes (rt::NrdPass), the sun's shadow's and the light's.
    {RtShader::NrdPack, "nrd-pack",
     {RtRes::LightsRaw, RtRes::LightsSpec, RtRes::IndirectRaw, RtRes::ReflectRaw, RtRes::Guide, RtRes::ReflectHitInfo, RtRes::Normals, RtRes::Material, RtRes::Motion,
      RtRes::LightsWhole, RtRes::LightsWholeBefore, RtRes::None, RtRes::GuideBefore, RtRes::NormalsBefore},
     {RtRes::NrdViewZ, RtRes::NrdSurface, RtRes::NrdDiffuse, RtRes::NrdSpecular, RtRes::NrdDiffuseTrust, RtRes::NrdSpecularTrust, RtRes::NrdMotion}, RtCache::None,
     RtGrid::Pixels, 0u, 0u, false, false, false, false, false, false, false, false, true},
    {kRtByPlugin, "denoise-sun", {RtRes::NrdViewZ, RtRes::NrdSurface, RtRes::NrdMotion, RtRes::NrdSoftEdge, RtRes::NrdShade}, {RtRes::SunOut}, RtCache::None, RtGrid::Pixels,
     0u, 0u, false, false, false, false, false, false, false, false, true},
    {kRtByPlugin, "denoise-light",
     {RtRes::NrdViewZ, RtRes::NrdSurface, RtRes::NrdMotion, RtRes::NrdDiffuse, RtRes::NrdSpecular, RtRes::NrdDiffuseTrust, RtRes::NrdSpecularTrust},
     {RtRes::DiffuseOut, RtRes::SpecularOut, RtRes::NrdShown}, RtCache::None, RtGrid::Pixels, 0u, 0u, false, false, false, false, false, false, false, false, true},
    // The raw signals' lone rays held, before the composite gives any pixel a ray of its neighbours; and the light on what the screen shows, for the next frame's rays.
    {RtShader::RawHold, "raw-hold",
     {RtRes::LightsRaw, RtRes::LightsSpec, RtRes::IndirectRaw, RtRes::ReflectRaw, RtRes::Guide, RtRes::ReflectHitInfo, RtRes::None, RtRes::None, RtRes::None,
      RtRes::None, RtRes::None, RtRes::None, RtRes::SurfaceGroups},
     {RtRes::LampsHeld, RtRes::ShineHeld, RtRes::BounceHeld, RtRes::MirrorHeld, RtRes::LightSeen}, RtCache::None, RtGrid::Pixels, 0u, 0u,
     false, false, false, false, false, false, false, true},
    // The cache's update rays. Their paths begin on what the screen shows, by the sun and the lamps as traced there, so they come
    // after the lamps, and nothing waits for them.
    {RtShader::SharcUpdate, "sharc-update", {RtRes::SunRaw, RtRes::LightsRaw}, {}, RtCache::Add, RtGrid::Sparse, 0u, 0u, false, true},
    // The path-traced reference (RtPlan::paths): the path tracer adds this frame's paths to the frame before's means
    // (none where the view moved or the frame before was not the reference's); its means as the composite's images. The
    // real-time ReflectOut and Apply follow.
    {RtShader::Reference, "paths",
     {RtRes::Guide, RtRes::Normals, RtRes::Motion, RtRes::PathVBefore, RtRes::PathDBefore, RtRes::PathIBefore, RtRes::PathRBefore},
     {RtRes::PathV, RtRes::PathD, RtRes::PathI, RtRes::PathR}, RtCache::None, RtGrid::Pixels, 0u, 0u, false, false, false, false, false, true},
    {RtShader::ReferenceOut, "paths-out", {RtRes::PathV, RtRes::PathD, RtRes::PathI, RtRes::PathR, RtRes::Guide},
     {RtRes::SunOut, RtRes::DiffuseOut, RtRes::SpecularOut}, RtCache::None, RtGrid::Pixels, 0u, 0u, false, false, false, false, false, true},
    // The opaque layer's specular picture, every frame: the specular signal by what the surface mirrors, and the sun's highlight; the diffuse share in alpha.
    // Where neither the lamps nor the reflections ran, the open sky's. And the light on what the screen shows, for the next frame's rays. The raw node: the picture of this
    // frame's rays, held.
    {RtShader::ReflectOut, "reflect-out",
     {RtRes::SpecularOut, RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Base, RtRes::None, RtRes::SunOut, RtRes::None, RtRes::None,
      RtRes::DiffuseOut},
     {RtRes::Mirror, RtRes::LightSeen}, RtCache::None, RtGrid::Pixels, 0u, 0u},
    {RtShader::ReflectOut, "reflect-out-raw",
     {RtRes::None, RtRes::Guide, RtRes::Normals, RtRes::Material, RtRes::Base, RtRes::ShineHeld, RtRes::SunRaw, RtRes::BounceHeld,
      RtRes::MirrorHeld},
     {RtRes::Mirror}, RtCache::None, RtGrid::Pixels, 0u, 0u, false, false, false, false, false, false, false, true},
    // The clear layer, where its part is on and the frame holds water or glass (RtPlan::clear): its visibility buffer
    // (rt_primary_vis.hlsl's second layer), its surfaces with the waves' normals (rt_surface.hlsl's), the sun on it
    // (rt_sun.hlsl's), T refracted and absorbed through it (rt_transmit.hlsl: the shading frame and the radiance cache),
    // then its colour: Fresnel's share of a mirror ray's light and the sun's glint, the rest T, in the display's range
    // (rt_clear.hlsl). The raster leaves those draws out (RenderCore::rt_hides_clear).
    // The light in the air, where its part is on and the frame has air, water about the eye or a beam (RtPlan::volume): the stage's light and the lamps'
    // in each froxel, averaged over frames (rt_volume.hlsl); then the air integrated front to back (rt_scatter.hlsl).
    {RtShader::Volume, "volume", {RtRes::VolumeBefore, RtRes::VolumeLightsBefore, RtRes::Material}, {RtRes::Volume, RtRes::VolumeLights}, RtCache::None,
     RtGrid::Froxels, 0u, 0u, false, false, false, false, true},
    // The path-traced reference's (RtPlan::paths where the stage has air): the same volume with the light every way at
    // each froxel's point by the path tracer's paths (rt_volume_ref.hlsl); the scatter pass after it as in real time.
    {RtShader::VolumeReference, "volume-paths", {RtRes::VolumeBefore, RtRes::VolumeLightsBefore, RtRes::Material}, {RtRes::Volume, RtRes::VolumeLights},
     RtCache::None, RtGrid::Froxels, 0u, 0u, false, false, false, false, true, true},
    {RtShader::Scatter, "scatter", {RtRes::Volume, RtRes::VolumeLights, RtRes::Material}, {RtRes::Scatter}, RtCache::None, RtGrid::FroxelColumns, 0u, 0u,
     false, false, false, false, true},
    {RtShader::Sun, "sun-clear", {RtRes::Guide2, RtRes::Normals2, RtRes::Motion2, RtRes::Material2}, {RtRes::SunRaw2}, RtCache::None,
     RtGrid::ClearTiles, 0u, 0u, false, false, false, true},
    {RtShader::SunSoft, "sun-soft-1", {RtRes::SunRaw2, RtRes::Guide2}, {RtRes::SunSoftRows2}, RtCache::None, RtGrid::ClearTiles, 1u, 0u, false, false, false, true},
    {RtShader::SunSoft, "sun-soft-2", {RtRes::SunSoftRows2, RtRes::Guide2}, {RtRes::SunSoft2}, RtCache::None, RtGrid::ClearTiles, 2u, 1u, false, false, false, true},
    // T's last hit through glass takes the light on the opaque layer where the frame before showed it, as a mirror's hit does (t15 that frame's guide,
    // t18 the light): this frame's kept the clear layer behind the lamps and the bounce, and nothing beside it. t17 the opaque
    // layer's item map: whether what stands behind the water moves.
    {RtShader::Transmit, "transmit",
     {RtRes::Guide2, RtRes::Normals2, RtRes::Motion2, RtRes::Shape2, RtRes::SunSoft2, RtRes::Base2, RtRes::GuideBefore, RtRes::None, RtRes::ItemMap,
      RtRes::LightSeenBefore},
     {RtRes::Transmit}, RtCache::Read, RtGrid::ClearTiles, 0u, 0u, false, false, false, true},
    // The path-traced reference's T (RtPlan::paths with the clear layer): the same paths through the layer, where they
    // land the path tracer's light, this frame's added to the frame before's mean (t12, u1) as the opaque layer's are.
    {RtShader::TransmitReference, "transmit-paths",
     {RtRes::Guide2, RtRes::Normals2, RtRes::Motion2, RtRes::PathTBefore, RtRes::SunRaw2, RtRes::Base2, RtRes::Shape2, RtRes::None, RtRes::ItemMap},
     {RtRes::Transmit, RtRes::PathT}, RtCache::Read, RtGrid::ClearTiles, 0u, 0u, false, false, false, true, false, true},
    {RtShader::Clear, "clear",
     {RtRes::Guide2, RtRes::Normals2, RtRes::Motion2, RtRes::Transmit, RtRes::None, RtRes::Material2, RtRes::Base2, RtRes::SunSoft2,
      RtRes::None, RtRes::Scatter},
     {RtRes::Clear, RtRes::ClearMirror},
     RtCache::Read, RtGrid::ClearTiles, 0u, 0u, false, false, false, true},
    // Its colour over time where the surface stayed the same (rt_clear_time.hlsl): one ray of each light a pixel and
    // frame left its stipple on shallow water, a bubble's film and a crystal's edges. (t16 how far its mirror's rays went.)
    {RtShader::ClearTime, "clear-time",
     {RtRes::Clear, RtRes::ClearAverageBefore, RtRes::Guide2, RtRes::Guide2Before, RtRes::Motion2, RtRes::Normals2, RtRes::Material2, RtRes::ClearMirror},
     {RtRes::ClearAverage, RtRes::ClearShown}, RtCache::None, RtGrid::ClearTiles, 0u, 0u, false, false, false, true},
    // An outside denoiser's guides, where one asks (RtPlan::guides), from the opaque layer's surfaces and the reflection
    // and bounce rays' lengths where those ran this frame, and the clear layer's surface where it covers (water, glass:
    // the denoiser takes the picture with that layer drawn in, so its guides there are the layer's), all where written
    // this frame (rt_optional_read): rt_rr_guides.hlsl.
    {RtShader::RrGuides, "rr-guides",
     {RtRes::Material, RtRes::Base, RtRes::Guide, RtRes::ReflectRaw, RtRes::Normals, RtRes::IndirectRaw, RtRes::Guide2, RtRes::Normals2,
      RtRes::Material2, RtRes::LayerItem, RtRes::Motion, RtRes::Motion2},
     {RtRes::RrDiffuse, RtRes::RrSpecular, RtRes::RrNormalRoughness, RtRes::RrHit, RtRes::RrDiffuseHit, RtRes::RrSpecularMotion,
      RtRes::RrRoughness},
     RtCache::None, RtGrid::Pixels, 0u, 0u, false, false, false, false, false, false, true},
    // The traced colour: the light on the body (t14), the specular picture (t17), the air (t18), each read where it was
    // written this frame (rt_optional_read). The raw node: this frame's rays, held (t13 the lamps', t16 the bounce's).
    {RtShader::Apply, "apply",
     {RtRes::Guide, RtRes::Normals, RtRes::SunOut, RtRes::Material, RtRes::None, RtRes::DiffuseOut, RtRes::Base, RtRes::None,
      RtRes::Mirror, RtRes::Scatter},
     {RtRes::Factor, RtRes::Added}, RtCache::Read, RtGrid::Pixels, 0u, 0u},
    {RtShader::Apply, "apply-raw",
     {RtRes::Guide, RtRes::Normals, RtRes::SunRaw, RtRes::Material, RtRes::LampsHeld, RtRes::None, RtRes::Base, RtRes::BounceHeld,
      RtRes::Mirror, RtRes::Scatter},
     {RtRes::Factor, RtRes::Added}, RtCache::Read, RtGrid::Pixels, 0u, 0u, false, false, false, false, false, false, false, true},
    // The cache's means, into the table every pass of this frame read: past them all.
    {RtShader::SharcResolve, "sharc-resolve", {}, {}, RtCache::Write, RtGrid::Cells, 0u, 0u, false, true},
    // The tracer's signals, each measured or shown alone (rt_signals.hlsl, its step the signal's number): planned only
    // under --diagnostics rt-signals or rt-signal-* (RtPlan::signals), where the signal's own passes run; a view goes in
    // place of the composite's picture, so after it.
    {RtShader::Signals, "signal-sun", {RtRes::SunRaw, RtRes::None, RtRes::Guide, RtRes::GuideBefore, RtRes::Motion},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 1u, 0u},
    {RtShader::Signals, "signal-lamps",
     {RtRes::LightsRaw, RtRes::None, RtRes::Guide, RtRes::GuideBefore, RtRes::Motion, RtRes::None, RtRes::None, RtRes::None, RtRes::Reservoirs, RtRes::ReservoirsBefore},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 2u, 0u},
    {RtShader::Signals, "signal-highlights", {RtRes::LightsSpec, RtRes::None, RtRes::Guide, RtRes::GuideBefore, RtRes::Motion},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 3u, 0u},
    {RtShader::Signals, "signal-reflections", {RtRes::ReflectRaw, RtRes::None, RtRes::Guide, RtRes::GuideBefore, RtRes::Motion},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 4u, 0u},
    {RtShader::Signals, "signal-bounce", {RtRes::IndirectRaw, RtRes::None, RtRes::Guide, RtRes::GuideBefore, RtRes::Motion},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 5u, 0u},
    {RtShader::Signals, "signal-denoiser", {RtRes::NrdShown, RtRes::None, RtRes::Guide}, {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 6u, 0u,
     false, false, false, false, false, false, false, false, true},
    {RtShader::Signals, "signal-clear",
     {RtRes::Clear, RtRes::None, RtRes::Guide2, RtRes::Guide2Before, RtRes::Motion2, RtRes::ClearAverage, RtRes::None, RtRes::ClearAverageBefore},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 7u, 0u},
    {RtShader::Signals, "signal-air",
     {RtRes::None, RtRes::None, RtRes::Guide, RtRes::None, RtRes::None, RtRes::None, RtRes::None, RtRes::None, RtRes::None, RtRes::None,
      RtRes::Scatter},
     {RtRes::Factor, RtRes::Added}, RtCache::None, RtGrid::Pixels, 8u, 0u},
    // The reference picture's (RtPlan::reference): after the sun pass of each sample, its mean; the first starts it in A,
    // then B and A by turns, so the last of an even count of samples is in B.
    {RtShader::Accumulate, "accumulate-first", {RtRes::SunRaw}, {RtRes::MeanA}, RtCache::None, RtGrid::Pixels, 0u, 0u, true},
    {RtShader::Accumulate, "accumulate", {RtRes::SunRaw, RtRes::MeanA}, {RtRes::MeanB}, RtCache::None, RtGrid::Pixels, 0u, 0u, true},
    {RtShader::Accumulate, "accumulate-back", {RtRes::SunRaw, RtRes::MeanB}, {RtRes::MeanA}, RtCache::None, RtGrid::Pixels, 0u, 0u, true},
    {RtShader::Apply, "apply-reference",
     {RtRes::Guide, RtRes::Normals, RtRes::MeanB, RtRes::Material, RtRes::None, RtRes::None, RtRes::Base}, {RtRes::Factor, RtRes::Added},
     RtCache::Read, RtGrid::Pixels, 0u, 0u, true},  // the cache: rt_apply.hlsl declares it (a thin sheet's far side)
};
inline constexpr std::size_t kRtNodeCount = std::size(kRtNodes);
// Stretches timed beside the nodes' own: transmit's and clear's further dispatches (rt_walk.cpp kFirst), each a line of its own in the
// pass times and the benchmark's table. "transmit" and "clear" are then the water, seen from over it or from under it.
inline constexpr const char* kRtTimedExtraNames[] = {"transmit-glass", "transmit-fall", "clear-glass", "clear-fall"};
inline constexpr std::size_t kRtTimedCount = kRtNodeCount + std::size(kRtTimedExtraNames);
inline constexpr const char* rt_timed_name(std::size_t n) {
    return n < kRtNodeCount ? kRtNodes[n].name : kRtTimedExtraNames[n - kRtNodeCount];
}
// The build of its shader a node takes this frame: a black hole's bent rays and the waves' normals are in builds of their own (rt_apply_lens.hlsl,
// rt_surface_clear.hlsl), so a frame or a layer without them runs the passes without them. `lens`: a black hole is in view. `clear_on`: the
// clear layer's part is on, which takes every water however the game draws it; off, water drawn opaque is the opaque layer's.
// A frame of halves (rt_frame.hlsli rt_eye_halves): the camera goes through the sea's face, and by the lens each pixel's look begins at, kRtEyeLens
// ahead of the eye, some look of the picture may begin on another side of it than another. By the corners of `viewport` (`ray`: rt_eye_ray's;
// `sea`: RtFrameInput::eye_sea), the wind's waves, which the card alone knows, kRtEyeWaves either way.
inline constexpr float kRtEyeLens = 25.0f, kRtEyeWaves = 15.0f;
[[nodiscard]] constexpr bool rt_eye_halves(const float (&sea)[4], const float (&ray)[4], const float (&viewport)[4]) noexcept {
    if (sea[0] == 0.0f && sea[1] == 0.0f && sea[2] == 0.0f) {
        return false;
    }
    bool over = false, under = false;
    for (unsigned corner = 0; corner < 4u; ++corner) {
        const float x = (viewport[0] + ((corner & 1u) != 0u ? viewport[2] : 0.0f)) * ray[0] + ray[1];
        const float y = (viewport[1] + ((corner & 2u) != 0u ? viewport[3] : 0.0f)) * ray[2] + ray[3];
        const float height = sea[3] + kRtEyeLens * (sea[0] * x + sea[1] * y - sea[2]);
        over = over || height > -kRtEyeWaves;
        under = under || height < kRtEyeWaves;
    }
    return over && under;
}
[[nodiscard]] constexpr RtShader rt_node_shader(const RtNode& node, bool lens, bool clear_on, bool under_water) noexcept {
    return node.shader == RtShader::Apply && lens                            ? RtShader::ApplyLens
           : node.shader == RtShader::Surface && (node.clear || !clear_on) ? RtShader::SurfaceClear
           : node.shader == RtShader::Transmit && under_water              ? RtShader::TransmitUnder
                                                                             : node.shader;
}
// What the benchmark is told besides the nodes (benchmark.h): the structures' builds, and the two queues' spans. Each
// name needs its bucket, as each node's does (gpu_pass_times.cpp kBucketOf; rt_walk_tests.cpp asks for them all).
inline constexpr const char* kRtBuildsName = "builds";
// The graphics queue's after the wait for the async work, the compute queue's, the graphics queue's before that wait, and the walk's own on the
// compute queue (RtSchedule::aside).
inline constexpr const char* kRtQueueNames[4] = {"tracer", "water async", "raster", "tracer async"};
// Whether a node measures or shows one signal alone (rt_signals.hlsl).
[[nodiscard]] constexpr bool rt_shows_signal(const RtNode& node) noexcept { return node.shader == RtShader::Signals; }
// Whether a node takes the denoised pictures: none of them is planned where the signals go out raw (RtPlan::raw); the composite's raw nodes run in their place.
[[nodiscard]] constexpr bool rt_takes_denoised(const RtNode& node) noexcept {
    for (const RtRes res : node.reads) {
        if (res == RtRes::DiffuseOut || res == RtRes::SpecularOut) {
            return true;
        }
    }
    return false;
}
// A read a node may go without where no pass wrote it this frame (its pass constants say so, and the shader reads
// none): a signal whose part is off, the specular picture where its pass was
// refused, the clear layer's colour on a frame without it, and the shadow a frame's own denoiser has yet to write over the frame before's. The denoised lights are never
// gone without: a frame whose denoiser did not run shows no traced picture.
[[nodiscard]] constexpr bool rt_optional_read(const RtNode& node, RtRes res) noexcept {
    const bool raw = res == RtRes::LightsRaw || res == RtRes::LightsSpec || res == RtRes::LightsWhole || res == RtRes::IndirectRaw || res == RtRes::ReflectRaw ||
                     res == RtRes::ReflectHitInfo;
    const bool held = res >= RtRes::LampsHeld && res <= RtRes::MirrorHeld;
    const bool sun = res == RtRes::SunOut || res == RtRes::SunRaw;
    return (node.shader == RtShader::Apply && (held || res == RtRes::Mirror || res == RtRes::Scatter || (sun && !node.reference))) ||
           (node.shader == RtShader::ReflectOut && (held || sun)) ||
           ((node.shader == RtShader::RawHold || node.shader == RtShader::NrdPack) && raw) || (node.shader == RtShader::Sun && res == RtRes::SunOut) ||
           (node.shader == RtShader::Clear && res == RtRes::Scatter) || (node.shader == RtShader::Indirect && res == RtRes::SunRaw) ||
           (node.shader == RtShader::SharcUpdate && res != RtRes::None) ||
           (node.shader == RtShader::Lights && (res == RtRes::LineLight || res == RtRes::LineShine || res == RtRes::LinePick || res == RtRes::LineTiles)) ||
           (node.shader == RtShader::Surface && (res == RtRes::Guide2 || res == RtRes::Material2)) ||
           (node.shader == RtShader::RrGuides && (res == RtRes::ReflectRaw || res == RtRes::IndirectRaw || res == RtRes::Guide2 ||
                                                  res == RtRes::Normals2 || res == RtRes::Material2 || res == RtRes::LayerItem ||
                                                  res == RtRes::Motion2));
}
// Whether the guides pass writes this image in the form asked for (rt::GuideForm::roughness_apart); every other image: yes.
// RrDiffuseHit holds the bounce ray's length, or in that form the mask of what the denoiser leaves alone (u4 in both).
[[nodiscard]] constexpr bool rt_guide_made(RtRes res, bool roughness_apart) noexcept {
    return res == RtRes::RrRoughness ? roughness_apart : res != RtRes::RrSpecularMotion || !roughness_apart;
}
// The signal that is the denoiser's own picture of what it takes.
inline constexpr std::uint32_t kRtSignalDenoiser = 6u;
// The reference picture's samples a pixel (even: the last mean is in MeanB).
inline constexpr std::uint32_t kRtReferenceSamples = 1024u;
static_assert(kRtReferenceSamples % 2u == 0u);
// The path-traced reference's paths a pixel each frame, and the most its means keep: a held view reaches kRtPathsMost
// in kRtPathsMost / kRtPathsEach frames, then stays.
inline constexpr std::uint32_t kRtPathsEach = 16u;
inline constexpr std::uint32_t kRtPathsMost = 4096u;
// rt-paths-held's count in a frame whose world moved from the frame before: its means are dropped, so it traces the least.
inline constexpr std::uint32_t kRtPathsMoving = 1u;
static_assert(kRtPathsMost % kRtPathsEach == 0u);

// An image the graph makes: its format, its size, and whether it is a pair (this frame's and the frame before's, by the
// frame's parity).
// Groups: a texel a group of 8 x 8 pixels.
// Blocks: full size, up to whole tiles of 16 pixels.
// Reference: full size, made only while the reference picture is asked for.
// Froxel: kRtFroxels, a volume. ClearTiles: a texel a tile of 16 x 16 pixels, once a kind (RtClearTiles).
// Guides: full size, made only while an outside denoiser asks for its guides.
enum class RtSize : std::uint8_t { Full, Groups, Tiles, Blocks, Noise, Reference, Froxel, Guides, ClearTiles };
struct RtResInfo {
    const char* name;
    rt::ImageFormat format;
    RtSize size;
    bool history;
};
[[nodiscard]] const RtResInfo& rt_res_info(RtRes res) noexcept;
// The resource a `Before` is the frame before's image of; the resource itself otherwise.
[[nodiscard]] constexpr RtRes rt_res_base(RtRes res) noexcept {
    return res == RtRes::GuideBefore         ? RtRes::Guide
           : res == RtRes::LightsWholeBefore ? RtRes::LightsWhole
           : res == RtRes::NormalsBefore     ? RtRes::Normals
           : res == RtRes::PathVBefore       ? RtRes::PathV
           : res == RtRes::PathDBefore       ? RtRes::PathD
           : res == RtRes::PathIBefore       ? RtRes::PathI
           : res == RtRes::PathRBefore       ? RtRes::PathR
           : res == RtRes::PathTBefore       ? RtRes::PathT
           : res == RtRes::ReservoirsBefore    ? RtRes::Reservoirs
           : res == RtRes::GiReservoirsBefore    ? RtRes::GiReservoirs
           : res == RtRes::GiWeightsBefore       ? RtRes::GiWeights
           : res == RtRes::LightSeenBefore       ? RtRes::LightSeen
           : res == RtRes::VolumeBefore          ? RtRes::Volume
           : res == RtRes::VolumeLightsBefore    ? RtRes::VolumeLights
           : res == RtRes::Guide2Before          ? RtRes::Guide2
           : res == RtRes::ClearAverageBefore    ? RtRes::ClearAverage
                                             : res;
}
inline constexpr unsigned kRtBlueNoiseSize = 1024u;  // 64 slices of 128 x 128, eight by eight (rt_noise_fill.hlsl)

// One instance of the frame's scene as the caller (RenderCore) knows it, all of it the frame's bookkeeping, none of it a
// pose: `rows_at` its draw matrix's first byte in the frame's rows (RtFrameInput::mesh[8]), `key` the mesh's key in the
// geometry (rt::Geometry::want), `id` its item (its row of the item table, below rt::kItemsMost).
// What water a draw is (RtInstanceIn, RtSkinIn water_body): none; 1 + the body's kind (water::FluidBodyKind) for a code-drawn sea
// of that kind (OceanBowl a bowl, OceanRing a ring, OceanSphere a sphere, WaterRoad a road); kRtWaterBodyModel for a model's
// water material (a pool, an area's water, a sea's own flat sheet). Which of the stage's bodies it is the surface of the walk
// finds from that and the draw's place (rt_water_scene.h rt_water_owner). Where the stage's water traces a body's displaced
// surface (water_gpu_pass.h TracedRing) its rings take the item of that body's first draw, a code-drawn one before a sheet, and
// that body's own flat copies are met by no ray that frame (mask 0, every index kept); another body's stay.
inline constexpr std::uint8_t kRtWaterBodyNone = 0u, kRtWaterBodyModel = 0xFFu;
// A traced water ring's structure key (rt::Geometry::move_refitted): never a mesh's, a skin's or a code-drawn part's.
inline constexpr std::uint64_t kRtWaterRingKey = std::uint64_t{1} << 62u | std::uint64_t{0x57A7Eu} << 32u;

struct RtInstanceIn {
    std::uint32_t rows_at = 0u;
    std::uint64_t key = 0u;
    std::uint32_t id = 0u;
    std::uint32_t mask = 0u;  // rt::kMask*
    std::uint32_t kind = 0u;  // rt::kKind*
    rt::Faces faces = rt::Faces::Both;
    bool mirror_view = false;  // the game's mirror-view copy (rt::kPlacedMirrorView): placed, met by no ray
    std::uint8_t water_body = kRtWaterBodyNone;
    std::array<float, 4> water_at{0.0f, 0.0f, 0.0f, -1.0f};  // a water's bound in the world: its middle, its radius (under 0: not known)
};

// The box every water face a ray can meet this frame lies in, in the tracer's world (rt_shade.hlsli rt_water_on_way): a ray clear of it sends no
// ray for water. Water of no known bound makes it everything; none placed, a point no ray comes by.
struct RtWaterBox {
    static constexpr float kAll = 1.0e12f, kMargin = 1.0f;  // units; the margin over what the matrices' floats lose
    float low[3] = {kAll, kAll, kAll}, high[3] = {-kAll, -kAll, -kAll};
    // Water within `from` to `to` in the stage's world, which the tracer's stands off by `origin` (RtFrameInput::wave_origin).
    void take(const float (&from)[3], const float (&to)[3], const float (&origin)[3]) noexcept {
        for (unsigned k = 0; k < 3u; ++k) {
            const bool known = std::isfinite(from[k]) && std::isfinite(to[k]) && from[k] <= to[k];
            low[k] = known ? std::min(low[k], from[k] - origin[k] - kMargin) : -kAll;
            high[k] = known ? std::max(high[k], to[k] - origin[k] + kMargin) : kAll;
        }
    }
    void take(const std::array<float, 4>& ball, const float (&origin)[3]) noexcept {  // its middle, its radius
        const float r = ball[3] >= 0.0f ? ball[3] : std::numeric_limits<float>::quiet_NaN();
        take({ball[0] - r, ball[1] - r, ball[2] - r}, {ball[0] + r, ball[1] + r, ball[2] + r}, origin);
    }
    void write(float (&to_low)[4], float (&to_high)[4]) const noexcept {
        const bool any = low[0] <= high[0];
        for (unsigned k = 0; k < 3u; ++k) {
            to_low[k] = any ? low[k] : kAll;
            to_high[k] = any ? high[k] : kAll;
        }
        to_low[3] = to_high[3] = 0.0f;
    }
};

// A draw whose vertices carry their own matrices (a skinned model: Mario, an enemy): posed on the GPU each frame by the
// skin pass (rt_skin.hlsl) from the mesh's vertices and the frame's rows into a buffer of the walk's, in the world's
// space, and its structure refitted from them (rt::Geometry::move); its instance takes the camera's view. Nothing of
// the pose passes through the CPU.
struct RtSkinIn {
    std::uint64_t key = 0u;          // its structure's name: the mesh, and which of the frame's draws of it
    gpu::Address positions = 0u;     // three floats a vertex
    gpu::Address matrices = 0u;      // one uint a vertex: its draw matrix in the block (0 with one_matrix: none read)
    gpu::Address indices = 0u;       // 0: the vertices in threes (code-drawn water's corners, rt_glue.cpp)
    std::uint32_t vertex_count = 0u, index_count = 0u, index_bytes = 4u;
    std::uint32_t rows_byte = 0u;    // the draw's first row, in bytes from the rows' view's first byte (mesh_at)
    bool one_matrix = false;         // every vertex through the first matrix, whatever it names (NEBULA_ITEM_ONE_MATRIX)
    std::uint32_t id = 0u;
    std::uint32_t mask = 0u;         // rt::kMask*
    std::uint32_t kind = 0u;         // rt::kKind*
    rt::Faces faces = rt::Faces::Both;  // its material's (rt::faces_of_cull), as RtInstanceIn's
    // The pose pass's (render/rt/rt_pose_pass.h; rt_pose.hlsl): the registry mesh whose cooked pose streams it reads
    // (rt_pose_streams.h; ~0u none), its stream 1 (the normal), and its draw's joints in the eye's space (each joint's
    // eye_from_joint, 12 floats, at float `joints_at` of RtWalk::frame_pose_tables; the walk takes each through the joint's
    // inverse bind into the tracer's world for the palette). Without streams or joints it is posed by its draw matrices
    // (rt_skin.hlsl).
    std::uint32_t mesh = ~0u;
    gpu::Address attributes = 0u;
    std::uint32_t joints_at = 0u, joint_count = 0u;
    bool mirror_view = false;  // the game's mirror-view copy (rt::kPlacedMirrorView): placed, met by no ray
    std::uint8_t water_body = kRtWaterBodyNone;  // as RtInstanceIn's
    std::array<float, 4> water_at{0.0f, 0.0f, 0.0f, -1.0f};
};

struct ListData;
// A skinned draw's joints in the eye's space at the walk's moment `t` (A1.1), as the compose pass makes the draw's rows from
// them (compose_plan.cpp, compose_rows.hlsl), so a traced body stands where its raster draw does in every picture, the
// in-between ones included: calc mode 0 the camera at t by each joint at t; 2 the camera at t by the base at t (the paired
// step's base mixed in) by each joint at t; 1, and a block of no camera, each eye-space joint at t (eye_at, under the camera
// it holds still under at t). `cameras` are the walk's at t; `moving` is the compose pass's for the block (a pair and its
// motions ready, not a placed view's block). A joint of no motion, a block not moving, or a skeleton read as a teleport
// (pairing.cpp: no motion tables) takes the step's joints. Appends joint_count * 12 floats to `tables`; false (nothing
// appended) for a block posed by its draw matrices: no joints, calc mode above 2, centred on the camera, or a camera the
// walk did not see.
bool rt_pose_joints_at(const NebulaFrameBlock& block, std::uint32_t block_index, const ListData& now, const ListData* before,
                       bool moving, const std::vector<Affine34>& cameras, float t, std::vector<float>& tables);

// The key under which a draw that shows another model's material is told (RtWalk::material_told): its pipeline and
// its mesh, once each pair.
[[nodiscard]] constexpr std::uint64_t rt_material_told_key(std::uint32_t pipeline, std::uint32_t mesh) noexcept {
    return std::uint64_t{pipeline} << 32u | mesh;
}

// The item table's row (t1, rt_frame.hlsli kItemBytes): 32 words an item (word 28 its cutout states, 29 its ring of water, 30-31 the paint it
// is: rt_paint.h; a row of whole 16-byte steps).
inline constexpr std::size_t kRtItemWords = 32u;

// Fur (FurCtrl::drawFur): a fur's shells are drawn as its model's object (the item's slot), each layer a part past the
// model's own meshes' numbers, kRtFurPartFirst + shape x kRtFurPartStep + layer; the model's own draw of that shape is
// the part numbered by the shape (its mesh's index). The shape a fur draw's part names; false for a part no fur names.
inline constexpr std::uint32_t kRtFurPartFirst = 0x1000u, kRtFurPartStep = 64u;
// Item word 15 bit 31 (rt_frame.hlsli kLookFur): the skin of a shape the game draws fur over, lit by the sun as strands and
// the skin between them (rt_fur.hlsli). Set by rt_glue.cpp from the frame's fur draws, never by a material record (none of
// word 15's other bits: rt_record.h's looks, a clear thing's index and tint keep, a water's wave scale).
inline constexpr std::uint32_t kRtLookFur = 1u << 31u;
// Item word 1 bit 25 (rt_frame.hlsli kItemRinged): a water draw whose body the traced rings take this frame
// (RtWalk::find_water_items): the clear layer's visibility names the rings, never it (rt_water_vis.hlsli). A glass item
// marked so is an effect's bubbles (rt_glue.cpp): no raster draws them, the eye's ray finds their own triangles. Set by the
// walk on its copy of the table; the light set (bits 8-24) stays under it.
inline constexpr std::uint32_t kRtItemRinged = 1u << 25u;
// Item word 11's low byte: the item's class (rt_frame.hlsli kClassGlass, kClassWater, kClassWaterFoam; rt_transmit.hlsl transmit_takes).
inline constexpr std::size_t kRtItemClassWord = 11u;
inline constexpr std::uint32_t kRtItemClassGlass = 3u, kRtItemClassWater = 9u, kRtItemClassFall = 10u;
// Whether an item of the table is of a class: a gathered ray looks for water only where there is some (kRtHasWater).
[[nodiscard]] inline bool rt_items_hold(std::span<const std::uint32_t> items, std::uint32_t klass) noexcept {
    for (std::size_t at = kRtItemClassWord; at < items.size(); at += kRtItemWords) {
        if ((items[at] & 255u) == klass) {
            return true;
        }
    }
    return false;
}
// Whether an item of the table may be a shell of a mirror's look by its class (rt_shade.hlsli rt_look_shells_met: what adds light, glass,
// a translucent thing; paint is told by rt_items_hold_paint): a look walks the blended things only where there is some (kRtHasShells).
[[nodiscard]] inline bool rt_items_hold_shells(std::span<const std::uint32_t> items) noexcept {
    constexpr std::uint32_t adds = 1u << 27u, translucent = 8u;  // rt_glue.cpp kRtItemAdds; rt_frame.hlsli kClassTranslucent
    for (std::size_t at = 0; at + kRtItemWords <= items.size(); at += kRtItemWords) {
        const std::uint32_t klass = items[at + kRtItemClassWord] & 255u;
        if (klass == kRtItemClassGlass || klass == translucent || (items[at + 1u] & adds) != 0u) {
            return true;
        }
    }
    return false;
}
// Whether an item of the table takes some of the light that passes through it (rt_common.hlsli let_through_from): glass, water, a fall, a
// translucent thing. What only adds light takes none.
[[nodiscard]] inline bool rt_items_tint(std::span<const std::uint32_t> items) noexcept {
    constexpr std::uint32_t adds = 1u << 27u, translucent = 8u;  // rt_glue.cpp kRtItemAdds; rt_frame.hlsli kClassTranslucent
    for (std::size_t at = 0; at + kRtItemWords <= items.size(); at += kRtItemWords) {
        const std::uint32_t klass = items[at + kRtItemClassWord] & 255u;
        if ((items[at + 1u] & adds) == 0u && (klass == kRtItemClassGlass || klass == translucent || klass == kRtItemClassWater || klass == kRtItemClassFall)) {
            return true;
        }
    }
    return false;
}
// Item word 14 bit 25 (rt_glue.cpp rt_keep_glow_lamps): the item is the body of a lamp of this frame's list, whose own shadow rays pass it.
inline constexpr std::size_t kRtItemGlowWord = 14u;
inline constexpr std::uint32_t kRtItemGlowBody = 1u << 25u;
// How an instance of item `id` stands in the scene, by the frame's finished table: its mask, and whether the hits on it are candidates the
// ray's shader decides (rt::kInstanceNotOpaque). Water is met by the rays that look for water alone too (rt::kMaskWater). Blended draws are
// candidates, but those the eye's ray is to find (kRtItemRinged: rt_water_vis.hlsli culls the others); of the solid ones only a lamp's own body
// is, so every other lets the hardware end a shadow ray by itself (rt_common.hlsli shadow_walk).
struct RtPlacedAs {
    std::uint32_t mask = 0u;
    bool candidate = false;
};
[[nodiscard]] inline RtPlacedAs rt_placed_as(std::span<const std::uint32_t> items, std::uint32_t id, std::uint32_t mask) noexcept {
    const std::size_t at = std::size_t{id} * kRtItemWords;
    const bool known = at + kRtItemWords <= items.size();
    if ((mask & rt::kMaskBlended) != 0u) {
        const bool water = known && (items[at + kRtItemClassWord] & 255u) == kRtItemClassWater;
        return {mask | (water ? rt::kMaskWater : 0u), !known || (items[at + 1u] & kRtItemRinged) == 0u};
    }
    return {mask, known && (items[at + kRtItemGlowWord] & kRtItemGlowBody) != 0u};
}
// Whether an item of the table is a bubble (class glass): one no raster word names (kRtItemRinged: an effect's sphere, a cut bubble), or
// a body of air in water (item word 15 bits 12-19, the index's hundredths over 1: up to kRtAirMost, rt_common.hlsli).
[[nodiscard]] inline bool rt_items_hold_bubbles(std::span<const std::uint32_t> items) noexcept {
    for (std::size_t at = 0; at + kRtItemWords <= items.size(); at += kRtItemWords) {
        const std::uint32_t over_one = items[at + 15u] >> 12u & 255u;
        const bool film = over_one == 33u && (items[at + kRtItemClassWord] >> 16u & 255u) < 8u;  // a soap film's (itembubble)
        if ((items[at + kRtItemClassWord] & 255u) == kRtItemClassGlass &&
            ((items[at + 1u] & kRtItemRinged) != 0u || (over_one >= 1u && over_one <= 5u) || film)) {
            return true;
        }
    }
    return false;
}
// The flag of an item whose structure does not hold its drawn triangles under their numbers (`renumbered`: cut, or made
// anew as spheres): no raster word may name it, so the eye's ray finds it (rt_primary_vis.hlsl). Named by the raster's
// numbers, the big soap bubble cut in four was drawn as coloured shards.
[[nodiscard]] inline constexpr std::uint32_t rt_piece_flags(bool renumbered) noexcept { return renumbered ? kRtItemRinged : 0u; }
// The flags of a body of water by its draw's: water has no holes. The game leaves pixels of its water out by their alpha to draw ripples as
// lines (the Star Festival's moat between 40 and 160 of 255: patches of the night sky under the world stood in it), so no ray asks that test, and
// where the program makes one (`holed`) no raster word names the water: the eye's ray finds its whole face. A fall's torn edge and a
// froth's (kRtItemClassWaterFoam, or `froth`: water with a body of its own, laid over other water by its alpha) keep theirs.
[[nodiscard]] inline constexpr bool rt_water_whole(std::uint32_t look_class, bool froth) noexcept { return look_class == kRtItemClassWater && !froth; }
[[nodiscard]] inline constexpr std::uint32_t rt_holed_flags(std::uint32_t look_class, bool froth, bool holed, std::uint32_t tested) noexcept {
    return !rt_water_whole(look_class, froth) ? tested : holed ? kRtItemRinged : 0u;
}
// Whether any item is one no raster word names, so the eye's ray finds it (kRtItemRinged set before the walk: an
// effect's bubbles, which no raster draws as spheres).
[[nodiscard]] inline bool rt_items_ray_found(std::span<const std::uint32_t> items) noexcept {
    for (std::size_t at = 1u; at < items.size(); at += kRtItemWords) {
        if ((items[at] & kRtItemRinged) != 0u) {
            return true;
        }
    }
    return false;
}
// Item word 29 of such a draw: the first ring standing under it, from 1 (rt_common.hlsli rt_item_ring). Set by the walk too.
inline constexpr std::size_t kRtItemRingWord = 29u;
// The clear layer's visibility word for a pixel on the rings (rt_frame.hlsli kVisRingHit): y bit 31, the ray's distance
// in the rest.
inline constexpr std::uint32_t kRtVisRingHit = 1u << 31u;
inline bool rt_fur_shape(std::uint32_t part, std::uint32_t& shape) noexcept {
    if (part < kRtFurPartFirst) {
        return false;
    }
    shape = (part - kRtFurPartFirst) / kRtFurPartStep;
    return true;
}
// A furred shape's key: its object's slot and its shape.
inline std::uint64_t rt_fur_key(std::uint32_t slot, std::uint32_t shape) noexcept {
    return std::uint64_t{slot} << 32u | shape;
}

// Upload memory of this frame (the renderer's constant ring): written by the CPU, read by the GPU.
struct RtUpload {
    void* cpu = nullptr;
    gpu::Address gpu = 0u;
};
using RtAllocate = std::function<RtUpload(std::size_t bytes, std::size_t alignment)>;

// b0: the frame's constants, one for every pass: rt_frame.hlsli FrameConstants, field for field.
struct RtFrameConstants {
    float ray[4], depth[4], viewport[4];
    std::uint32_t at[4];    // items, sets, drops, tiles: each buffer's first byte in its view
    std::uint32_t more[4];  // y the frame's number; z the flags (bit 0 the sun is traced, 12 under water); w the parts
    std::uint32_t grid[4];
    float sun[4];           // xyz the direction to the sun in the eye's space; w the tangent of its half angle
    float stage[4], look[4];
    std::uint32_t glow[4];
    std::uint32_t mesh_at[12];  // each bound arena's first byte in its view; [8] the rows'
    float sky[4], up[4], ray_before[4];
    float before[3][4];
    std::uint32_t kept[4];  // z 1: the frame before's images are this frame's history; w the histories' factor (float bits)
    std::uint32_t clip[4];
    float sun_light[4], sky_light[4];
    float sky_faces[4];  // x 1: the sky picture is drawn; z the water rings' table's first byte (a uint's bits, 0 none)
    float world_from_eye[3][4];
    float sharc_anchor[4];
    std::uint32_t sharc[4];
    float water[4];
    float lens[4][4];  // g_lens: black holes' cores, centre in the eye's space and radius (0: none), the nearest first
    float water_absorb[4];  // g_water_absorb: the stage's water kind's absorption to green's, the share of its colour kept
    float water_body[4];    // g_water_body: what it sends back where deep, its particles' way
    float fall[4];          // g_fall: the kind's fall, sigma_a green and sigma_s a unit of its sheet (water_plan.h fall_absorb)
    float sky_glow[4], sky_up[4], sky_bright[4];  // g_sky_glow, g_sky_up, g_sky_bright: the lighting sky (rt_sky.hlsli)
    float sky_body[4], sky_body_way[4];           // g_sky_body, g_sky_body_way: the stage's second body in it
    float room[4];  // g_room: the light a closed room's own air carries
    float water_falls[8][4];  // g_water_falls: where water falls in (rt_sea.hlsli sea_falls)
    float sky_axis[4];  // g_sky_axis: the way the sky's mean is counted about, in the world
    float water_low[4], water_high[4];  // g_water_low, g_water_high: RtWaterBox; water_low[3]: rt_eye_sheet
    float eye_sea[4];                    // g_eye_sea: RtFrameInput::eye_sea on a frame of halves (rt_eye_halves), else 0
};

// The shading frame at the head of t4 for the passes that shade hits (rt_shade.hlsli RtShadeFrame, field for field),
// the world light grid after it.
struct RtShadeFrame {
    float ambient[4], key[4], fill[4], sky[4], gains[4];
    float axis[3][4];   // the world light grid's axes (RtEmitterList::grid_axis)
    float look[4];      // z 1 / the dome's mean luminance (0: not known yet)
    float authored[4];
    std::uint32_t grid[4];  // x the cells' first byte from the frame's, y the entries', z 1 when it holds any, w the frame's number
    float dome[4];          // rgb 1 / the dome's mean colour, w 1 when known
    float form[4];
    std::uint32_t spare[3][4];
};
static_assert(sizeof(RtShadeFrame) == 256u);
static_assert(sizeof(RtFrameConstants) == 55u * 16u);
// What the walk uploads a frame for the constants: the struct rounded up to a constant view's 256 bytes.
inline constexpr std::uint32_t kRtFrameConstantBytes = (sizeof(RtFrameConstants) + 255u) & ~255u;

// b1: a pass's own (rt_frame.hlsli PassConstants).
struct RtPassConstants {
    std::uint32_t pass[4];
    float value[3][4];
};
static_assert(sizeof(RtPassConstants) == 64u);

// The flags of RtFrameConstants::more.z the walk sets.
// kRtRawSignals: an outside denoiser takes the composite of the signals as traced (the guides are made).
inline constexpr std::uint32_t kRtSunTraced = 1u, kRtRawSignals = 1u << 11u, kRtUnderWater = 1u << 12u, kRtLandingCue = 1u << 13u,
                                 kRtViewShift = 16u, kRtWideScene = 1u << 19u, kRtCountItems = 1u << 20u, kRtFarGlow = 1u << 21u,
                                 kRtSunBothWays = 1u << 23u;  // 22: rt_tone.hlsli kRtSceneLinear
inline constexpr std::uint32_t kRtNoGlowLight = 1u << 24u;
// The frame before is longer ago than kRtIntervalLongest (RtFrameInput::long_gap; rt_frame.hlsli rt_revalidated).
inline constexpr std::uint32_t kRtLongGap = 1u << 25u;
// The frame's items hold water, or the water's rings stand in the scene: a gathered ray looks for it (rt_shade.hlsli rt_water_way).
inline constexpr std::uint32_t kRtHasWater = 1u << 26u;
// The frame's items hold paint of a surface (rt_paint.h): the surface pass and a mirror's look lay it (rt_shade.hlsli rt_paint_layers).
inline constexpr std::uint32_t kRtHasPaint = 1u << 27u;
// The frame's items hold a bubble only a ray finds (rt_items_hold_bubbles): a ray bent into water looks for one on its way.
inline constexpr std::uint32_t kRtHasBubbles = 1u << 28u;
// RtFrameInput::pass_counts (rt_common.hlsli kRtPassCounts).
inline constexpr std::uint32_t kRtPassCounts = 1u << 29u;
// The frame's items hold a shell of a mirror's look (rt_items_hold_shells, or paint).
inline constexpr std::uint32_t kRtHasShells = 1u << 30u;
// The frame's scene holds something a sun ray passes through and leaves with less light (rt_items_tint, or the water's rings).
inline constexpr std::uint32_t kRtHasTints = 1u << 31u;
// kRtNoGlowLight (--diagnostics rt-no-glow, the owner's matched captures 12-17): a ray that lights something takes no
// glowing surface's light (rt_shade.hlsli rt_hit_emission), and no glowing part or effect is a lamp; the eye and a mirror
// see every glow as before, and the white is the stage's, so the pictures differ by the light the glows give alone.
// How far a gathered ray of the scene's light reaches (rt_shade.hlsli kIndirectReach), units.
inline constexpr float kRtIndirectReach = 20000.0f;
// Ray tracing's parts as the player set them (rt_frame.hlsli rt_part: two bits a part, 0 off to 3 high: sun, lights,
// indirect, reflect, transmit, volume from the low bits), by its quality (RenderConfig::ray_tracing_quality):
//   Low     the sun traced at medium; the lamps, reflections and clear things at low: the lamps and the glowing lines light bodies alone, reflections up to
//           roughness 0.25, one turn in glass; the sky's light alone for the bounce, how open each place is to it (one short ray, no light at its hit);
//           no air, no light cache;
//   Medium  every part at medium: the same rays as High's, but four lamps tried at a pixel (rt_lights_reuse.hlsli kLampTriesFew), the glowing lines without
//           their highlights (rt_lines.hlsli line_mirrors), reflections up to roughness 0.45 (rt_reflect_ray.hlsli kTracedRoughMediumPreset) and no ray on from a metal they meet, no shadow ray for the lamps where a reflection or a
//           bounce lands, no lamp ray behind glass (its light is the cache's), fewer paths for the light cache, half the air's cells a frame;
//   High    every part at high: eight lamps tried at a pixel, reflections up to roughness 0.7, the lamps shadowed at their hits, two turns in glass and the two strongest lamps' rays
//           behind it; the reflections, the lamps, the glowing lines and the clear layer at half the pixels, the bounce at one in four;
//   Ultra   High, and the Ultra bit (kRtPartUltraShift + part: rt_frame.hlsli rt_part_ultra) of the sun (two rays to its
//           disc), the reflections (a second ray where the average over time is short of frames: kRtPartsTwoRays,
//           rt_reflect.hlsl second_ray_wanted; their wide lobes alone at half the pixels), the air (two sun rays), the glass (four turns), the lamps and
//           the glowing lines (every pixel), the bounce (half the pixels) and the clear layer: twice High's pixels, but where a half is still a whole
//           2560 x 1440 or more (kRtHalfIsPlenty).
inline constexpr std::uint32_t kRtPartsLow = 0x156u, kRtPartsMedium = 0xAAAu, kRtPartsHigh = 0xFFFu;
inline constexpr std::uint32_t kRtPartsTwoRays = 1u << 12u;
inline constexpr std::uint32_t kRtPartUltraShift = 16u;
inline constexpr std::uint32_t kRtPartsAllUltra = 0x3Fu << kRtPartUltraShift;
inline constexpr std::uint32_t kRtPartsUltra = kRtPartsHigh | kRtPartsTwoRays | kRtPartsAllUltra;
// A picture of as many pixels or more is still a whole 2560 x 1440 at half of them: Ultra too halves there.
inline constexpr std::uint64_t kRtHalfIsPlenty = 2u * 2560u * 1440u;
inline constexpr unsigned kRtPartCount = 6u;
// The four presets are the only qualities (v2: no fifth, path-traced one). A quality past Ultra is no preset: it traces
// no part (none is chosen for it in silence, Ultra or another), and the walk's request says it was refused.
inline constexpr unsigned kRtPresetCount = 4u;
[[nodiscard]] constexpr std::uint32_t rt_parts_of_quality(unsigned quality) noexcept {
    return quality == 0u ? kRtPartsLow : quality == 1u ? kRtPartsMedium : quality == 2u ? kRtPartsHigh : quality == 3u ? kRtPartsUltra : 0u;
}
// The parts by each one's level as the menu sets it (RenderConfig::ray_tracing_levels, the order of rt_frame.hlsli's
// kPartSun .. kPartVolume): 0 off, 1 low, 2 medium, 3 high, 4 ultra (high with the part's Ultra bit; the reflections'
// also two rays a pixel). Past 4 is 4.
[[nodiscard]] constexpr std::uint32_t rt_parts_of_levels(const unsigned (&levels)[kRtPartCount]) noexcept {
    std::uint32_t parts = 0u;
    for (unsigned p = 0; p < kRtPartCount; ++p) {
        const unsigned level = levels[p] > 4u ? 4u : levels[p];
        parts |= (level >= 3u ? 3u : level) << (p * 2u);
        if (level == 4u) {
            parts |= 1u << (kRtPartUltraShift + p);
            parts |= p == 3u ? kRtPartsTwoRays : 0u;
        }
    }
    return parts;
}
// The parts a request names: Custom's six levels, else its preset's parts. Both of the walk's entry points take this
// one word (rt_glue.cpp: the frame's input and the raster's stand-ins), so the two never read the settings apart.
// `valid` false: a preset past Ultra, or a level past 4 (ultra): no part is traced, rather than one chosen in silence.
struct RtPartsRequest {
    std::uint32_t parts = kRtPartsHigh;
    bool valid = true;
};
[[nodiscard]] constexpr RtPartsRequest rt_parts_of_request(bool custom, unsigned quality, const unsigned (&levels)[kRtPartCount]) noexcept {
    if (custom) {
        for (unsigned p = 0; p < kRtPartCount; ++p) {
            if (levels[p] > 4u) {
                return {0u, false};
            }
        }
        return {rt_parts_of_levels(levels), true};
    }
    return {rt_parts_of_quality(quality), quality < kRtPresetCount};
}
// A part's level in a parts word, as rt_parts_of_levels took it: 0 off to 3 high, 4 ultra (its Ultra bit).
[[nodiscard]] constexpr unsigned rt_part_level(std::uint32_t parts, unsigned part) noexcept {
    const unsigned level = (parts >> (part * 2u)) & 3u;
    return level == 3u && (parts & (1u << (kRtPartUltraShift + part))) != 0u ? 4u : level;
}
// The parts word with one part off (its level and its Ultra bit; the reflections' two rays with them).
[[nodiscard]] constexpr std::uint32_t rt_parts_without(std::uint32_t parts, unsigned part) noexcept {
    parts &= ~((3u << (part * 2u)) | (1u << (kRtPartUltraShift + part)));
    return part == 3u ? parts & ~kRtPartsTwoRays : parts;
}
// Whether the sky and bounce light's part bounces: Low's rays look for the open sky alone (rt_indirect_sky.hlsl).
[[nodiscard]] constexpr bool rt_light_bounces(std::uint32_t parts) noexcept { return rt_part_level(parts, 2u) >= 2u; }
// The radiance cache's update stride by the sky and bounce light's level (part 2): High and Ultra 6, Medium 8, and 10 where no bounce reads it
// (Low and off: the cache then serves the reflections and the clear layer alone).
[[nodiscard]] constexpr unsigned rt_sharc_stride(std::uint32_t parts) noexcept {
    const unsigned level = rt_part_level(parts, 2u);
    return level >= 3u ? kRtSharcWideStride : level == 2u ? kRtSharcMediumStride : kRtSharcLowStride;
}
// Whether the sky and bounce light's rays, or the reflections', are cast at every other pixel of a checkerboard a frame, by the part's own
// level (rt_indirect.hlsl, rt_reflect.hlsl; g_pass.z bit 3): the reflections below Ultra, the bounce light at every level, where its rays
// cost more than all of a denoiser and its light changes little from a pixel to the next.
// `raw`: another denoiser takes the signal as it is. It is given both at every pixel but on Low: pixels left out of the bounce are what it draws as grain on a
// moving body, and pixels left out of the mirrors beside a whole bounce as grain on a glossy one.
[[nodiscard]] constexpr bool rt_half_rays(std::uint32_t parts, unsigned part, bool raw) noexcept {
    const unsigned level = rt_part_level(parts, part);
    return level >= 1u && (raw ? level == 1u : part == 2u || level <= 3u);
}
// Whether the bounce light's are cast at one pixel in four (rt_indirect.hlsl, g_pass.z bit 5): below Ultra, whose bounce is at half the pixels of
// a picture of any size. `raw`: another denoiser takes the signal as it is.
[[nodiscard]] constexpr bool rt_quarter_bounce(std::uint32_t parts, bool raw) noexcept {
    const unsigned level = rt_part_level(parts, 2u);
    return !raw && level >= 1u && level <= 3u;
}
// Whether the lamps' and the glowing lines' light is worked out at every other pixel (rt_lines.hlsli lamps_left_out, g_pass.y): below Ultra, which has
// it at every pixel of a picture of any size. `raw`: another denoiser takes the signal as it is, and is given it at every pixel: what a pixel left out
// takes of its neighbours crawls over a body that moves.
[[nodiscard]] constexpr bool rt_half_lamps(std::uint32_t parts, bool raw) noexcept {
    const unsigned level = rt_part_level(parts, 1u);
    return !raw && level >= 1u && level <= 3u;
}
// Whether the reflections' wide lobes alone are (rt_mirror.hlsli kHalfRough; g_pass.z bit 5): at Ultra, whose smooth mirrors have a ray at
// every pixel. `raw`: another denoiser is given all of them.
[[nodiscard]] constexpr bool rt_half_wide_lobes(std::uint32_t parts, bool raw) noexcept { return !raw && rt_part_level(parts, 3u) >= 4u; }

// How the built-in denoiser runs: by the highest level of the lamps', the bounce's and the reflections' parts. Its two lights come on a board where the lamps and the
// reflections have half the pixels each (rt_nrd_pack.hlsl); a part that is off has none to leave out.
[[nodiscard]] constexpr rt::NrdPreset rt_denoise_preset(std::uint32_t parts) noexcept {
    const unsigned lamps = rt_part_level(parts, 1u), bounce = rt_part_level(parts, 2u), mirrors = rt_part_level(parts, 3u);
    const unsigned level = lamps > bounce ? (lamps > mirrors ? lamps : mirrors) : (bounce > mirrors ? bounce : mirrors);
    return rt::nrd_preset(level, lamps <= 3u && mirrors <= 3u);
}

// The clear layer's checkerboard (rt_checker.hlsli) a frame: with WATER, GLASS AND CRYSTALS (part 4, the clear layer's)
// below Ultra the light through water, glass and crystals (the transmit and clear passes) is traced at half the
// pixels, on a grid half the picture's width, alternating frame by frame, and its filter over time (clear-time) fills
// the rest. At Ultra so is a picture whose half is plenty (4K: its half 4.1 million pixels a frame, 1440p's whole 3.7).
// 0: every pixel (Ultra at 1440p and up to twice it, the path-traced reference, or a
// frame whose before did not run that filter, so a first frame, or one after the filter failed, is whole); else 1 or 2,
// the phase, by the frame's parity.
[[nodiscard]] constexpr std::uint32_t rt_clear_checker_phase(std::uint32_t parts, std::uint64_t pixels, bool paths,
                                                             bool filtered_before, std::uint64_t frame_index) noexcept {
    const unsigned level = rt_part_level(parts, 4u);
    const bool checkered = level != 0u && (level <= 3u || pixels >= kRtHalfIsPlenty);
    return checkered && !paths && filtered_before ? 1u + static_cast<std::uint32_t>(frame_index & 1u) : 0u;
}

// Glass the game draws opaque after the tracer's point, by what it is (RenderCore's walk of the frame's draws):
//   LeftOut: the game's own see-through art over the traced picture, no solid of the world. Met as one, Good Egg's
//            capsule (reversegravitytowerplanet IceMat_v, metal 0) shut the sun and the sky out of the tower inside it
//            (RTQA-005); left to the raster, it is drawn over the picture as the game draws it.
//   Clear:   a silvered sheet (metal over 0: Freezeflame's lake, iceringiceplanet BackFaceMat, which the game draws over
//            its mirror camera's picture of the world) or glass over a copy of the frame: a body of the clear layer,
//            traced as the clear layer's and its raster draw left out (frame_clear_draws), the layer's colour laid at
//            its place in the draws instead. Left to the raster, the lake laid the game's mirror picture over both the
//            real time and the path tracer: an upright Mario beside him, and no traced mirror under his boots (RTAAA-022).
//            The same for a `shell`: glass whose own material is opaque, a crystal's inner face that a screen-warp layer
//            draws over in the game. That layer is hidden while tracing, and left to the raster the face stood as a flat
//            lilac slab: Battlerock's bell over the caged star and the Gateway's capsule.
//   NotGlass: any other draw (before the point, blended, the dome, not glass): the walk's other rules.
enum class RtLaterGlass : unsigned { NotGlass, LeftOut, Clear };
[[nodiscard]] constexpr RtLaterGlass rt_later_glass(bool later, bool blended, bool dome, bool glass, std::uint32_t metal_byte,
                                                    bool framed, bool shell) noexcept {
    if (!later || blended || dome || !glass) {
        return RtLaterGlass::NotGlass;
    }
    return metal_byte != 0u || framed || shell ? RtLaterGlass::Clear : RtLaterGlass::LeftOut;
}

// A draw of the second layer the clear layer traces in its place (frame_clear_draws: its raster draw left out, its pixels
// the clear layer's first interface, rt_water_vis): water, falling water or glass of the clear classes that is blended,
// water drawn opaque, glass drawn opaque after the point that is the layer's (rt_later_glass Clear), or glass the game
// draws opaque over a copy of the frame. Without that last, a crystal cage's IndTex (the coin cages and Star Bit boxes)
// stayed the game's draw, the frame copy under its teal constant, before the tracer's point: no shader of the clear
// layer reached a pixel of it, and every cage read green (owner 12-17).
[[nodiscard]] constexpr bool rt_clear_layer_draw(bool second, bool blended, bool later_clear, bool water_body, bool framed,
                                                 bool clear_class) noexcept {
    return second && clear_class && (blended || later_clear || water_body || framed);
}

// A raster draw while the tracer draws (RenderCore::rt_review_hidden), by what the game draws it for:
//   MirrorView:    the game's own picture of the world from its mirror camera (GameScene::drawMirror: the mirror
//                  layer's draws into the "Indirect" capture, any draw under the mirror camera, a mirror object). The
//                  traced surfaces reflect the world itself and every material that read the capture is the tracer's
//                  (RtLook::hidden: Freezeflame's FaceMat, RTAAA-022), so the whole second scene was drawn for nothing.
//                  Only where the clear layer is traced (`clear_traced`): with it off (the setting, the reference) a
//                  silvered sheet of the clear class (Freezeflame's lake, BackFaceMat) is the raster's and reads the
//                  capture again.
//   ShadowCapture: a game shadow's draw into a texture target (CollisionShadow::drawAndCaptureTex: the player's
//                  silhouette from the sun into his shadow texture, and its circle's fade). Its readers are the alpha
//                  shadow (a game shadow, left out) and TrampleStar's darkening (trample_star.hlsl: 1 - the texture):
//                  the target, cleared and never drawn, is 0, so the star is not darkened a second time under the
//                  traced shadow.
//   GameShadow:    a game shadow drawn into the scene, but its fill (the phase that darkens where the player's mark
//                  stands behind a surface, L-SIL): the traced sun and lamps cast every caster's shadow.
//   WallShade:     the player's wall shade (MarioActor::drawWallShade: the mask texture's fan behind the wall he
//                  stands at, NEBULA_SHADER_TEX_VERTEX_ALPHA, drawn only where the wall is nearer, depth GREATER and
//                  unwritten): the traced wall's own light darkens the wall about him.
//   FloorCopy:     the player's copy in a shining floor (rt_floor_copy_draw), both its passes, whatever the parts: the
//                  floor's reflection is the traced one, faint and soft as the floor's roughness makes it (owner 12-20),
//                  never a second, painted Mario over it (the console's ice and water copies, modes 3 and 7, are left
//                  undrawn by LookChoices::reflectScreenBox in the same way). Its depth pass also left his mirrored depth
//                  under the floor for every later draw. The original and enhanced looks draw it as the console did.
//   WaterBall:     a ball of water's face (OceanSphere::draw) with the camera by it. It is the one sea the game draws before the
//                  tracer's point, too early to be left out with the clear layer's draws; that layer covered it whole. With each
//                  pixel on its own side of the sea it does not: Bonefin's sky over the traced waves showed the game's still ball
//                  from inside, a flat film.
//   None:          any other draw.
enum class RtStandsFor : unsigned { None, MirrorView, ShadowCapture, GameShadow, WallShade, FloorCopy, WaterBall };
struct RtRasterDraw {
    std::uint32_t layer = NEBULA_LAYER_SCENE;  // its pass's NEBULA_LAYER_*
    bool target = false;                       // its pass draws into a texture target
    std::uint8_t phase = 0u;                   // its pass's phase (NebulaFramePass.phase)
    std::uint32_t category = 0u;               // its NEBULA_CATEGORY_*
    bool mirror_camera = false;                // drawn under a camera of role NEBULA_CAMERA_MIRROR
    std::uint32_t site_shader = 0u;            // its site program's NEBULA_SHADER_*, 0 for a model's
    std::uint32_t state = 0u;                  // its pipeline's state word (NEBULA_STATE_* in nebula_model.h)
    bool clear_traced = false;                 // the tracer draws the clear layer this frame
    bool by_sea = false;                       // the camera is by the water's face, and the traced water stood in the frame before
};
// MR::DrawType_PlayerIndirect (30 the player's body, 31 its indirect draws: MarioActor::drawIndirectModel) as a category.
inline constexpr std::uint32_t kRtCategoryPlayerIndirect = NEBULA_CATEGORY_DRAW + 31u;
// Whether a draw is one of the player's copy in a shining floor (MarioActor::drawReflectModel, shadow mode 2: the floor
// codes 14 and 33 the game calls reflecting glass ground, Rosalina's observatory floor) by its category and state: his body
// under the reflected pose, front faces culled, first its depth written everywhere a hair farther with no colour
// (PlayerModel Pass_DepthOnly), then its texture at a quarter added (Pass_AddTexture). It is the console's mirror copy,
// met by no ray (rt::kPlacedMirrorView), as the mirror camera's draws are: placed, it stood an upside-down Mario under the
// floor in the world the rays meet. Its raster draw is left out too (RtStandsFor::FloorCopy).
[[nodiscard]] constexpr bool rt_floor_copy_draw(std::uint32_t category, std::uint32_t site_shader, std::uint32_t state) noexcept {
    if (category != kRtCategoryPlayerIndirect || site_shader != 0u || (state >> 15u & 3u) != NEBULA_CULL_FRONT) {
        return false;
    }
    // Blend op bits 0-1, its factors bits 2-5 and 6-9; colour written bit 17; depth test 10, function 11-13, write 14.
    const bool added = (state & 3u) == NEBULA_BLEND_ADD && (state >> 2u & 15u) == NEBULA_FACTOR_SRC_ALPHA &&
                       (state >> 6u & 15u) == NEBULA_FACTOR_ONE && (state >> 17u & 1u) != 0u;
    const bool depth_only = (state & 3u) == 0u && (state >> 17u & 1u) == 0u && (state >> 14u & 1u) != 0u && (state >> 10u & 1u) != 0u &&
                            (state >> 11u & 7u) == NEBULA_COMPARE_ALWAYS;
    return added || depth_only;
}
// The fill's phase (NebulaFramePass.phase: MotionSignal::ScenePhase_SilhouetteAndFillShadow).
inline constexpr std::uint8_t kRtFillPhase = 6u;
[[nodiscard]] constexpr RtStandsFor rt_stands_for(const RtRasterDraw& d) noexcept {
    if (d.layer == NEBULA_LAYER_MIRROR || d.mirror_camera || d.category == NEBULA_CATEGORY_MIRROR_MAP_OBJ) {
        return d.clear_traced ? RtStandsFor::MirrorView : RtStandsFor::None;
    }
    if (d.category == NEBULA_CATEGORY_GAME_SHADOW) {
        if (d.target || d.layer == NEBULA_LAYER_TARGET) {
            return RtStandsFor::ShadowCapture;
        }
        return d.phase == kRtFillPhase ? RtStandsFor::None : RtStandsFor::GameShadow;
    }
    // Depth tested (bit 10), GREATER (bits 11-13), unwritten (bit 14).
    const bool behind_wall = (d.state >> 10u & 1u) != 0u && (d.state >> 11u & 7u) == NEBULA_COMPARE_GREATER && (d.state >> 14u & 1u) == 0u;
    if (d.category == NEBULA_CATEGORY_DRAW_PLAYER && d.site_shader == NEBULA_SHADER_TEX_VERTEX_ALPHA && behind_wall) {
        return RtStandsFor::WallShade;
    }
    if (rt_floor_copy_draw(d.category, d.site_shader, d.state)) {
        return RtStandsFor::FloorCopy;
    }
    if (d.site_shader == NEBULA_SHADER_OCEAN_SPHERE && d.clear_traced && d.by_sea) {
        return RtStandsFor::WaterBall;
    }
    return RtStandsFor::None;
}

// A code-drawn prop while tracing (the eight the game builds itself: Flag, Creeper, PlantStalk, SpaceCocoon, SwingRope and
// Trapeze, NEBULA_SHADER_TEX_MODULATE; WaterPlant, WATER_PLANT; SpiderThread, SPIDER_THREAD; and a snow floor's layers,
// SNOW_SURFACE, each a sheet there where the snow stands above it: rt_snow_layer), by how the game draws it
// (`depth_written`: its state writes the depth; `before_point`: its pass is before the tracer's, so its depth is in the
// depth the tracer reads):
//   Lit:     written into that depth: a surface of the traced scene to every ray, the eye's too (rt::kMaskOpaque and
//            kMaskSolid), shaded by the tracer's closure under the traced sun, sky and lamps with its first map's colour
//            and its smooth normals, alpha-tested by that map; its raster draw made without its blend
//            (rt_solid_state), as a blended normal-mapped object's is: the tracer's first surface is the raster's
//            visibility buffer, and left out of it Peach's castle's banners were seen nowhere at all. Before W4 its pixels
//            were the raster's flat vertex-lit strip over the traced picture, which met it only as a shadow caster.
//   Shadow:  a thread drawn into no depth, or a prop drawn after the point: the raster's pixels stay (no traced pixel is
//            it), and the tracer's other rays meet it (kMaskSolid: shadows, the bounce, reflections).
//   None:    any other code-drawn mesh.
enum class RtSiteProp : unsigned { None, Shadow, Lit };
// Whether a blended draw made before the tracer's point is held and drawn over the traced picture: an overlay the review leaves to
// the raster (RtLook::raster), and fur's shells. The shells were not held: the traced picture covered them wherever it shaded
// a pixel, and of the Queen Bee's fur only the fringe past her outline was seen, over the sky. A warp pod's beam
// too (rt_site_light): the traced scene has the lamp it is, not the stream of light itself, and in the Observatory only the piece
// against the sky was seen. Not a launch star's path: the game draws it after the point, or, in the scene of a star's return, before
// the planets, that they cover it.
[[nodiscard]] constexpr bool rt_site_light(std::uint32_t site_shader) noexcept {
    return site_shader == NEBULA_SHADER_WARP_TUBE;
}
[[nodiscard]] constexpr bool rt_held_over(std::uint32_t site_shader, bool blended, bool depth_tested, bool coloured, bool left_to_raster) noexcept {
    return blended && depth_tested && coloured && (left_to_raster || site_shader == NEBULA_SHADER_FUR || rt_site_light(site_shader));
}
[[nodiscard]] constexpr RtSiteProp rt_site_prop(std::uint32_t shader, bool depth_written, bool before_point) noexcept {
    const bool modulated = shader == NEBULA_SHADER_TEX_MODULATE || shader == NEBULA_SHADER_WATER_PLANT || shader == NEBULA_SHADER_SNOW_SURFACE ||
                           shader == NEBULA_SHADER_WHIRLPOOL_ACCELERATOR;
    if (!modulated && shader != NEBULA_SHADER_SPIDER_THREAD) {
        return RtSiteProp::None;
    }
    if (depth_written && before_point) {
        return RtSiteProp::Lit;
    }
    return modulated && !depth_written ? RtSiteProp::None : RtSiteProp::Shadow;
}

// The programs whose bands (NEBULA_ITEM_BAND: ropes, trapezes, vines, stalks, the web, the cocoon, water plants) the tracer
// takes, blended or not. Their corners stand in no mesh, so before this every one of them was left out and its raster
// pixels, lit by nothing, lay on the traced picture (Beach Bowl's kelp shone orange in the dark by the eel, row 334).
[[nodiscard]] constexpr bool rt_site_band(std::uint32_t shader) noexcept {
    return shader == NEBULA_SHADER_TEX_MODULATE || shader == NEBULA_SHADER_WATER_PLANT || shader == NEBULA_SHADER_SPIDER_THREAD ||
           shader == NEBULA_SHADER_WHIRLPOOL_ACCELERATOR;
}

// A whirlpool stream's corner (WhirlPoolAccelerator, a column of turning water in Sea Slide and under Bonefin's tunnel) as its program
// places it (whirlpool_accelerator.hlsl material_band_offset): the record's last number is its point's, whose place on the spiral it is
// moved by; `spiral` the draw's third row (the map's scroll, the turn in degrees, the radius). Its draw wrote the depth and the tracer
// held nothing there: rays left a surface nobody described, and the columns stood black and torn (Sea Slide, 12-25).
inline void rt_spiral_corner(const float (&record)[12], const float (&spiral)[4], float (&out)[3]) noexcept {
    constexpr float kRadians = 3.14159265358979f / 180.0f;
    const float turn = (spiral[2] + 25.0f * record[11]) * kRadians;
    const float moved[3] = {std::sin(turn) * spiral[3], 0.0f, std::cos(turn) * spiral[3]};
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = record[c] + moved[c] + record[3u + c] * record[9] + record[6u + c] * record[10] + 0.0f;  // + 0: as rt_band_corner
    }
}

// A band's corner as the raster's vertex stage places it (native_material.hlsli, draw flag 4): `record` the point, its side,
// its front and the corner's numbers x, y and z (VertexBand's first twelve floats); `eye_from_draw` the view's three axes,
// in the draw's own space, for the bands that turn to the view.
inline void rt_band_corner(const float (&record)[12], const float (&eye_from_draw)[3][3], float (&out)[3]) noexcept {
    const auto unit = [](const float (&v)[3], float (&to)[3]) {
        const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (unsigned c = 0; c < 3u; ++c) {
            to[c] = n > 0.0f ? v[c] / n : 0.0f;
        }
    };
    float side[3] = {record[3], record[4], record[5]}, front[3] = {record[6], record[7], record[8]};
    if (record[11] == 0.0f) {  // the view's right, laid flat
        side[0] = eye_from_draw[0][0];
        side[1] = 0.0f;
        side[2] = eye_from_draw[0][2];
    } else if (record[11] == 3.0f) {  // the view's right and up
        unit(eye_from_draw[0], side);
        unit(eye_from_draw[1], front);
    } else if (record[11] == 2.0f) {  // along the band, the view's depth taken out, a quarter turned
        float z[3], across[3];
        unit(eye_from_draw[2], z);
        const float deep = -(front[0] * z[0] + front[1] * z[1] + front[2] * z[2]);
        for (unsigned c = 0; c < 3u; ++c) {
            z[c] = -z[c];
            across[c] = front[c] - z[c] * deep;
        }
        unit(across, across);
        front[0] = across[1] * z[2] - across[2] * z[1];
        front[1] = across[2] * z[0] - across[0] * z[2];
        front[2] = across[0] * z[1] - across[1] * z[0];
    }
    for (unsigned c = 0; c < 3u; ++c) {
        out[c] = record[c] + side[c] * record[9] + front[c] * record[10] + 0.0f;  // + 0: one zero, corners are matched bit for bit
    }
}

// The one colour of a band's corners (0xAABBGGRR), each channel's brightest: what is under it is light the game painted on
// the faces (a stalk's sides 100, 150 and 255 of 255), which the traced light gives.
inline void rt_band_colour(std::uint32_t corner, std::uint32_t& brightest) noexcept {
    std::uint32_t out = 0u;
    for (unsigned shift = 0; shift < 32u; shift += 8u) {
        out |= std::max(corner >> shift & 255u, brightest >> shift & 255u) << shift;
    }
    brightest = out;
}

// A code-drawn prop's corner colour as its traced surface takes it (item word 11's kRtLookVertexColour, read against the
// mid grey of rt_material.hlsli kVertexGrey, so halved). A grey corner is light the game painted (a flag's cloth by the
// wind), which the traced light gives: white. A coloured one is the prop's paint, which its map does not hold: a flag
// pole is one texel of its cloth's map times green corners, and drawn without them it was the cloth's blue.
inline constexpr std::uint32_t kRtLookVertexColour = 8u << 8u;  // rt_material.hlsli kRtHitVertexColour
[[nodiscard]] constexpr std::uint32_t rt_prop_colour(std::uint32_t corner) noexcept {
    const std::uint32_t r = corner & 255u, g = corner >> 8u & 255u, b = corner >> 16u & 255u;
    const std::uint32_t paint = r == g && g == b ? 0x808080u : (r + 1u) / 2u | (g + 1u) / 2u << 8u | (b + 1u) / 2u << 16u;
    return (corner & 0xFF000000u) | paint;
}

// A snow floor's layer as the tracer reads it (SnowFloor, SnowFloorTile, snow_surface.hlsl), from its draw's table and its
// constants' rows as rt_normal_map_maps takes them: the layer's colour (row 0) on the floor's heights (texture 1: white,
// the height its alpha), cut where the height is not above the layer's threshold (row 1, 0 to 255). The raster cuts by the
// GPU's finer field, texture 0, a target no ray reads. Before this no ray met the snow, and Snow Cap's small planet was bare
// earth while tracing (row 651). `there` false: a map or a row is missing, and the layer is left out rather than traced whole.
struct RtSnowLayer {
    bool there = false;
    std::uint32_t map = 0xFFFFFFFFu;     // item words 8 and 20
    float cutoff = 0.0f;                 // item word 9
    std::uint32_t colour = 0x00FFFFFFu;  // item word 12
};
// Its class and roughness, item word 11: a plain dielectric as rough as snow.
inline constexpr std::uint32_t kRtSnowLook = 230u << 16u;
[[nodiscard]] inline RtSnowLayer rt_snow_layer(std::span<const std::uint32_t> pairs, std::uint32_t count, const float (*rows)[4], std::uint32_t row_count,
                                               bool coordinate, std::uint32_t target_bit) noexcept {
    RtSnowLayer out;
    if (!coordinate || count < 2u || pairs.size() < 4u || (pairs[2] & target_bit) != 0u || rows == nullptr || row_count < 2u) {
        return out;
    }
    out.there = true;
    out.map = pairs[2];
    out.cutoff = (rows[1][0] + 0.5f) / 255.0f;
    out.colour = 0u;
    for (unsigned c = 0; c < 3u; ++c) {
        const float v = rows[0][c] > 0.0f ? (rows[0][c] < 1.0f ? rows[0][c] : 1.0f) : 0.0f;
        out.colour |= static_cast<std::uint32_t>(v * 255.0f + 0.5f) << (c * 8u);
    }
    return out;
}

// The state of a fur shell held over the traced picture: it multiplies what is under it, twice the shader's number
// (materials/fur.hlsl fur_over_traced), and leaves the target's alpha. Its depth, culling and stencil stand. One word
// for every renderer: each reads the factors from these bits.
[[nodiscard]] constexpr std::uint32_t rt_fur_over_state(std::uint32_t state) noexcept {
    constexpr std::uint32_t kBlend = 0x3FFu;
    return (state & ~(kBlend | static_cast<std::uint32_t>(NEBULA_STATE_ALPHA_WRITE | NEBULA_STATE_ALPHA_PASS))) |
           static_cast<std::uint32_t>(NEBULA_BLEND_ADD) | static_cast<std::uint32_t>(NEBULA_FACTOR_DST_COLOR) << 2u |
           static_cast<std::uint32_t>(NEBULA_FACTOR_SRC_COLOR) << 6u;
}

// A normal-mapped object's maps as the tracer reads them (NormalMapBase, normal_map.hlsl), from its draw's table
// (`pairs`: two words a map, its texture first, `target_bit` set for a target's; `count` maps) and its constants' rows:
//   colour: texture 2 (the shape's colour map), read through coordinate matrix 2 (MaterialConstants::coord rows 16 and
//           17: the material's texture matrix, the identity where it has none), item words 8 and 20;
//   relief: texture 0, an object-space normal map read at the mesh's own coordinate (the game sets no matrix for it:
//           params3.x stays 0), item word 16 with kRtObjectRelief (rt_shade.hlsli rt_object_relief).
// A map that is missing or a target is none; with no coordinate in its vertices (`coordinate` false) neither is read.
// Before W4 the tracer read neither: a normal-mapped object (Snow Cap's island) traced as a flat vertex-coloured shell.
inline constexpr std::uint32_t kRtObjectRelief = 1u << 31u;
inline constexpr std::uint32_t kRtNormalMapColourRow = 16u;
struct RtNormalMapMaps {
    std::uint32_t colour = 0xFFFFFFFFu;  // item word 8 (all ones: none)
    std::uint32_t relief = 0u;           // item word 16: kRtObjectRelief | its texture; 0 none
    float rows[2][4]{};                  // the colour map's coordinate rows (s, t), where `moved`
    bool moved = false;
};
[[nodiscard]] RtNormalMapMaps rt_normal_map_maps(std::span<const std::uint32_t> pairs, std::uint32_t count, const float (*rows)[4],
                                                 std::uint32_t row_count, bool coordinate, std::uint32_t target_bit) noexcept;

// The reactive pass's call (RtWalk::reactive), at the scene's end: the frame's commands and the renderer's reactive
// mask in the tracer's write use (u7: Direct3D 12 its resource and format; Vulkan a storage view, general layout).
struct RtReactiveInput {
    void* commands = nullptr;
    void* descriptors = nullptr;
    unsigned frame_slot = 0u;
    std::uint64_t frame_index = 0u;
    rt::TextureView mask{};
    RtAllocate allocate;
};

// One frame of the warming (RtWalk::warm), in the raster's frame: what the first traced frame will be asked for.
struct RtWarmInput {
    void* commands = nullptr;
    void* descriptors = nullptr;
    void* graphics_queue = nullptr;
    unsigned frame_slot = 0u;
    std::uint64_t frame_index = 0u;
    std::uint64_t device = 0u;  // the device's generation
    unsigned width = 0u, height = 0u;
    std::uint32_t parts = 0u;
    bool guides = false;
    rt::GuideForm guide_form{};
    bool lamps = true;   // the frame has emitters: the lights' images
    bool air = false;    // the stage has air, or the camera is under water: the light volume's images
    bool clear = false;  // the list draws water or glass: the clear layer's images (the stage's traced water asks for them too)
    bool water = false;  // the stage's water is traced
    water::Vec3 eye{};   // the camera, in the world
    std::uint64_t budget_triangles = 0u;
    double share_ms = kRtWarmMsMost;
    RtAllocate allocate;
};

// The light boundary's calls (RtWalk::light_to_denoiser and light_to_scene), around an outside denoiser that takes light.
struct RtLightInput {
    void* commands = nullptr;
    void* descriptors = nullptr;
    unsigned frame_slot = 0u;
    std::uint64_t frame_index = 0u;
    rt::ScenePicture scene{};
    RtAllocate allocate;
};

// Whether the stage's water moves on in a frame. Played, it follows the display's clock. In a run of fixed steps, and in
// the references, it follows the stage's: a reference adds up frames for as long as the stage's time stands
// (RtWalk's path means), so water moving under it would be averaged over its waves, and water left out of it, as it once
// was, made the reference a picture of another scene.
[[nodiscard]] constexpr bool rt_water_moves(bool fixed_steps, bool reference, float stage_seconds, float stage_seconds_before) noexcept {
    return (!fixed_steps && !reference) || stage_seconds != stage_seconds_before;
}

// The primary visibility's table (t3 of rt_primary_vis.hlsl from g_pass.w): the items the frame's table holds, the water
// slots given, each slot's item, the frame list's items mapped, then by list item the tracer's item from 1 (0: none). A
// list longer than the raster's words can name (kVisListMost) is mapped to that many: a word past them names nothing.
inline constexpr std::size_t kVisListMost = kVisListItemsMost;  // vis_buffer.hlsl kVisItemsMost: a word's x at most
[[nodiscard]] inline std::span<const std::uint32_t> rt_vis_list_map(const std::vector<std::uint32_t>& frame_vis_items) noexcept {
    return {frame_vis_items.data(), std::min(frame_vis_items.size(), kVisListMost)};
}
[[nodiscard]] constexpr std::size_t rt_vis_table_bytes(std::size_t water_slots, std::size_t list_items) noexcept {
    return (3u + water_slots + list_items) * 4u;
}
inline void rt_vis_table_write(std::uint32_t items, std::span<const std::uint32_t> water, std::span<const std::uint32_t> list_map,
                               void* at) noexcept {
    auto* const out = static_cast<std::uint8_t*>(at);
    const std::uint32_t head[2] = {items, static_cast<std::uint32_t>(water.size())};
    std::memcpy(out, head, sizeof(head));
    std::size_t put = sizeof(head);
    if (!water.empty()) {
        std::memcpy(out + put, water.data(), water.size_bytes());
        put += water.size_bytes();
    }
    const auto list_count = static_cast<std::uint32_t>(list_map.size());
    std::memcpy(out + put, &list_count, 4u);
    put += 4u;
    if (!list_map.empty()) {
        std::memcpy(out + put, list_map.data(), list_map.size_bytes());
    }
}

// Everything one frame hands the walk.
struct RtFrameInput {
    void* commands = nullptr;      // ID3D12GraphicsCommandList* or VkCommandBuffer, no pass open
    void* descriptors = nullptr;   // Direct3D 12: the renderer's DescriptorRing*
    unsigned frame_slot = 0u;
    std::uint64_t frame_index = 0u;
    unsigned width = 0u, height = 0u;  // the scene's picture in pixels
    // The size the scene's targets are made at, the picture in their corner where dynamic resolution draws less (0: the
    // picture's own). The walk's images are made at it, so a step of the resolution makes none and drops no history.
    unsigned image_width = 0u, image_height = 0u;
    // Added to a map's level (g_fall.z): the raster's frame bias, negative under an upscaler that shows more pixels
    // than are traced.
    float texture_level = 0.0f;
    rt::TextureView depth{};           // the renderer's scene depth (t5)
    rt::TextureView sky{};             // the sky picture (t7, RenderCore::rt_sky_capture); texture null: none this frame
    // t8: Matter Splatter's blurred edge picture (FallOutFieldDraw's, rt_glue.cpp rt_scene_items), whose alpha rt_apply
    // lays the edge glow by; texture null: none this frame
    rt::TextureView edge{};
    // The visibility buffer the raster wrote (galaxy/render/rt/vis_buffer.h): every opaque pixel's item from 1 (its row
    // of `items`, RtWalk::frame_vis_items by the draw) and triangle (kVisFormat), and the clear layer's first interface
    // (kWaterVisFormat, the nearest water or glass draw's list item and triangle). The primary visibility is their lookup (t8 of
    // rt_primary_vis.hlsl); texture null: the raster wrote none this frame, and no pixel is named.
    rt::TextureView vis{};
    rt::TextureView water_vis{};
    // t8 of the clear layer's passes in edge's place (rt_transmit.hlsl, rt_clear.hlsl: rt_waves.hlsli g_falls): the
    // stage's falls from its fluid pak, three RGBA32F texels a row (galaxy/render/water/water_pak.h rt_fall_texels:
    // the lip's ends with the drop and the aeration length, the fall's way down with its width); texture null: none
    // (a fall's aeration then its mean, one aeration length down).
    rt::TextureView falls{};
    // t21 up: the mesh arenas the items name (item word 2), then the frame's rows (the matrix ring from its base), each
    // with where its first byte is in its view (mesh_at, Backend::view_of's offset).
    rt::BufferView mesh[rt::kPassMeshBuffers]{};
    std::uint32_t mesh_at[rt::kPassMeshBuffers]{};
    std::span<const std::uint32_t> items;  // kRtItemWords an item, by the instances' ids
    std::span<const float> sets;           // t2: a light set's fill and lights (rt_glue.cpp rt_set_fills, kRtSetFloats); may be empty
    std::span<const RtInstanceIn> instances;
    std::span<const RtSkinIn> skins;
    // The frame's emitters, their tiles and their links to the frame before (rt_emitters.h), finished, binned and linked;
    // null or empty: none (the lights pass has nothing to do).
    const RtEmitterList* emitters = nullptr;
    RtAllocate allocate;
    float ray[4]{}, depth_terms[4]{}, viewport[4]{};
    float ray_before[4]{};
    float sun[4]{};                        // xyz 0: no sun traced
    bool sun_both_ways = false;            // its like stands across from it (rt_frame.hlsli rt_sun_about)
    float sun_light[4]{}, sky_light[4]{};  // light units: the sun's on a face square to it, the lighting sky's mean
    // The lighting sky past the drawn one (rt_sky.hlsli): rgb the soft glow, w the drawn picture's share; the world's up
    // and the sky's brightest part in the eye's space.
    float sky_glow[4]{0.0f, 0.0f, 0.0f, 1.0f}, sky_up[4]{}, sky_bright[4]{};
    float sky_body[4]{}, sky_body_way[4]{0.0f, -1.0f, 0.0f, 1.0f};
    float room[4]{};  // a closed room's own light (rt_room.hlsli rt_room_light), light units
    float water_falls[8][4]{};  // where water falls in, the nearest first: the centre (the world) and the reach (0: none)
    float water_falls_phase = 0.0f;  // their rings' phase, radians
    float sky_axis[4]{};  // RtSkyAxis::way
    float up[4]{};
    float world_from_eye[3][4]{}, eye_from_before[3][4]{};
    // The frame before's eye space from this frame's (rt_eye_motion's before_from_eye): the frame's g_before, which the
    // passes that find where a point of this frame stood the frame before read (rt_frame.hlsli). eye_from_before is its
    // inverse (rt_indirect.hlsl's reuse, which carries the frame before's points into this frame).
    float before_from_eye[3][4]{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    float eye_from_world[3][4]{};          // the camera's view: a skinned instance's transform (its vertices are the world's)
    float history_scale = 1.0f;
    float stage_seconds = 0.0f;            // the stage's time, wrapped at an hour (rt_stage_seconds; g_stage.z)
    std::uint32_t parts = kRtPartsHigh;
    bool cut = false;                      // the camera cut or the stage changed: no history
    bool long_gap = false;                 // the tracer's frame before began over kRtIntervalLongest ago (a pause, a hitch)
    bool no_history = false;               // no history whatever the camera did (--diagnostics rt-no-history)
    bool reference = false;                // the reference picture: kRtReferenceSamples of the sun, no filter
    bool paths = false;                    // the path-traced reference (--diagnostics rt-paths): every signal traced
    bool paths_held = false;               // with it, kRtPathsEach only while the world is held (--diagnostics rt-paths-held)
    bool guides = false;                   // an outside denoiser asks for its guides (rt_denoiser.h: DLSS Ray Reconstruction)
    rt::GuideForm guide_form{};            // and in what form
    bool under_water = false;              // the eye is in water, by the surface as it is drawn
    float eye_sea[4]{};                    // the way out of the water by the eye, in its space, and its height over the surface; 0: no water by it
    float water_clear = 1770.0f;           // green's 1/e way under water, units (the stage's row, g_look.w)
    float wave_scale = 1.0f;               // the code-drawn water's waves (the stage's row, g_water.x)
    float water_hue = 1.0f;                // the share of the water's own hue in its loss (the stage's row, g_water_absorb.w)
    water::WaterKind water_kind = water::WaterKind::Sea;  // the stage's water (its row; g_water_absorb, g_water_body)
    // The stage's water medium from its fluid pak (water_pak.h rt_water_medium: sigma_a and g, sigma_s and the index,
    // per unit), the clear layer's passes' g_pass_value[1] and [2] (rt_transmit.hlsl water_medium; zero: the calibrated
    // water).
    float water_medium[2][4]{};
    float wave_origin[3]{};
    // Black holes' cores the rays bend about (rt_apply.hlsl rt_lens): centre in the eye's space, radius; radius 0 none.
    float lens[4][4]{};                // the anchor world_from_eye is taken from (g_look.xyz: the waves' world)
    float air = 0.0f;                      // the stage's air: its extinction per unit (the stage's row; 0 none: no light in the air)
    float air_colour[3] = {1.0f, 1.0f, 1.0f};  // the share of each colour its particles scatter (the stage's row)
    bool clear = false;                    // the scene holds water or glass of the second layer (the clear layer's nodes)
    bool beams = false;                    // a lamp's beam shines this frame: the light volume runs for its dust (no air needed)
    // The radiance cache's world (rt_sharc.hlsli): `world_from_eye` from the anchor near the camera; the camera in it,
    // w the near cells' size; the key of the stage and the anchor (a new one: the cache is cleared).
    float sharc_anchor[4]{};
    std::uint32_t sharc_key = 0u;
    // The dome as the bounce rays see it (the counters' running mean, RtWalk::note_dome): its mean luminance and colour
    // (0: not known yet).
    float dome_mean = 0.0f;
    float dome_colour[3]{};
    // The landing cue under the player (rt_apply.hlsl landing_cue), in the eye's space: the feet and the body's radius
    // across the drop; the drop's way (unit) and how far it falls from the feet; where the cue starts (from the feet
    // along the drop: less than 0, above them); the player's own shadow's strength (core::rt_player_shadow), and its strength
    // in a shade that is not his. Read where landing_cue.
    float cue[3][4]{};
    bool landing_cue = false;
    // A developer's view of the composite (rt_apply.hlsl; NEBULA_RT_VIEW): 0 the picture, 1 what each pixel is shaded
    // from, 2 the surface's colour, 3 its light, 4 the sun's.
    std::uint32_t view = 0u;
    // The scene's target keeps light past white (the wide scene: HDR output): the traced colour goes as it is;
    // else it bends into the display's range by the shoulder that keeps its hue (rt_tone.hlsli rt_tone).
    bool wide = false;
    // The census of items (--diagnostics rt-items): rt_apply.hlsl counts each item's pixels and their place in the
    // counters' bins.
    bool count_items = false;
    // The passes' log-only counters (--diagnostics rt-frame-counts, and with rt-items): the named and the sky's pixels, the
    // clear layer's, the darkened, the record's colour and the landing cue's (rt_primary_vis, rt_surface, rt_apply). Without
    // it no pass counts them: at native 4K they cost 0.4 to 0.7 ms a picture (audit S2).
    bool pass_counts = false;
    // The tracer's signals measured (--diagnostics rt-signals), and one shown alone (rt-signal-*: its number, rt_signals.hlsl
    // kSignal*; 0 none) at a stage. Neither: no pass of theirs is planned.
    bool signals = false;
    std::uint32_t signal = 0u, signal_stage = 0u;
    // rt-no-glow (kRtNoGlowLight): the glows light nothing.
    bool no_glow = false;
    // A glowing surface too wide to be an emitter (an area light: a lava sea, a lava sun) reaches past
    // kRtIndirectReach from the eye: a gathered ray that meets nothing nearer looks on for it (rt_indirect.hlsl).
    bool far_glow = false;
    // The clip areas' volumes (rt_frame.hlsli g_clip, rt_common.hlsli clip_shows): their first byte in the item table,
    // how many, and what shows of a clipped map part: 1 inside some volume, 2 outside every one (0: no clipping); then
    // the mirror sprites' block (rt_reflect.hlsl mirror_sprites): its first byte in the item table, 0 none.
    std::uint32_t clip[4]{};
    // The surfaces' decals (W4d: NebulaFrameList.surface_decals, sixteen words each in the item table; rt_surface.hlsl
    // puts them on before any light): their first byte there and how many (rt_frame.hlsli g_stage.xy).
    std::uint32_t decals[2]{};
    std::uint64_t budget_triangles = 0u;   // structures' builds this frame (0: no limit; rt::Geometry::frame)
    // The stage's water (rt_water_scene.h; its pak read when the host names another stage, rt_fluid_stage.h): recorded
    // by the walk after the structures' builds, its async work beside the visibility, the graphics queue's wait
    // (Direct3D 12: `graphics_queue`, its ID3D12CommandQueue*; Vulkan: the renderer's next submission waits on
    // Backend::async_semaphore) before the top-level build; its falls and medium in place of `falls` and
    // `water_medium`. False: no water this frame.
    bool water = false;
    rt::RtWaterView water_view{};
    void* graphics_queue = nullptr;
    // The renderer's commands so far sent at the async wait (rt::RtWaterFrame::submit_so_far): Direct3D 12's, so the
    // frame's graphics work before the wait overlaps the water's async work, and the walk's own passes aside (RtSchedule::aside) have
    // the graphics queue's beside them. Empty elsewhere: there the walk's passes are all on the graphics queue.
    std::function<void*()> submit_so_far;
};

// The eye stands where it stood the frame before (eye_from_before the identity: its turn to 1e-4, its move to 1e-4 and a
// millionth of the eye's distance from the origin, past a still view's float drift): the path tracer's means go on and
// the radiance cache's cells do not age.
[[nodiscard]] bool rt_view_held(const RtFrameInput& in) noexcept;

// The histories' length factor (RtFrameInput::history_scale, g_kept.w: a history holds as many seconds at any rate as
// at 60 frames a second) from the mean time between the frames the tracer ran: the frame rate over 60, 0.5 to 4; 1
// before a mean is known. rt_frame_interval_mean moves the mean a tenth of the way to a frame's interval; an interval
// over kRtIntervalLongest (a pause, a load, a hitch) or not positive leaves it (C2: the scale was never set, and at
// 120 to 240 frames a second every history held a half to a quarter of its time).
// The frames past which the walk before's results are no history: the tracer was off, or the look another, for that long.
// Fewer are pictures a machine short of time left out.
inline constexpr std::uint64_t kRtMostFramesApart = 32u;
inline constexpr float kRtIntervalLongest = 0.50f;
[[nodiscard]] float rt_frame_interval_mean(float mean, float interval) noexcept;
[[nodiscard]] float rt_history_scale_of(float mean_interval) noexcept;

// The traced water's time (RtFrameInput::stage_seconds, g_stage.z: the falls' flow, the sea's waves, the caustics) for a
// picture at `t` between two lists (1: the later), from the steps the stage's world had moved at each (NebulaFrameList
// world_steps): it goes on evenly at any frame rate, stands while the world is held, and starts again with a stage.
// Wrapped at an hour, a whole count of the falls' periods, where a float still holds a step.
[[nodiscard]] float rt_stage_seconds(std::uint32_t steps_before, std::uint32_t steps, float t) noexcept;

// The way the sky's mean is counted about (g_sky_axis; rt_shade.hlsli rt_count_dome_directions), in the world: one for a stage, the
// ground's up where the stage began, taken once its world has moved kRtSkyAxisSteps steps (its first lists may still name the last
// stage's; steps, not frames, so it is the same at every frame rate). Until then it is the up as named. What a sky gives is the sky's:
// about the player's up as it stood, all light of the sky changed as he ran round a planet, by a fifth on Ghostly.
struct RtSkyAxis {
    float way[3]{};  // unit; 0: none named yet
    std::uint32_t stage = 0xFFFFFFFFu, steps = 0u, gone = 0u;
    bool held = false;
};
inline constexpr std::uint32_t kRtSkyAxisSteps = 30u;
void rt_sky_axis_step(RtSkyAxis& axis, std::uint32_t stage, std::uint32_t world_steps, const float (&up)[3]) noexcept;

// The camera's move between two frames' views (each the eye from the world): this frame's eye space from the frame
// before's (eye_from_before, a point the frame before saw carried into this frame) and its inverse, the frame before's
// from this frame's (before_from_eye, where a point of this frame stood for the frame before's eye). Both the identity
// when the frame before's view is not known or either view has no inverse (C1: g_before took eye_from_before, the
// wrong way, and every pass that reprojects by the camera alone looked twice the camera's move away from the point).
// A draw's state drawn again over its own depth (the player's stencil-zero form, rt_zero_pipeline): its depth test passes
// on equal (LESS to LEQUAL, GREATER to GEQUAL; bits 11-13, NEBULA_COMPARE_*), every other test and bit as it was.
[[nodiscard]] constexpr std::uint32_t rt_zero_depth_func(std::uint32_t state) noexcept {
    constexpr std::uint32_t kTest = 1u << 10u, kFunc = 7u << 11u;
    const std::uint32_t func = (state & kFunc) >> 11u;
    const std::uint32_t equal_too = func == 1u ? 3u : func == 4u ? 6u : func;  // LESS, GREATER
    return (state & kTest) == 0u ? state : (state & ~kFunc) | equal_too << 11u;
}

struct RtEyeMotion {
    Affine34 eye_from_before = affine_identity();
    Affine34 before_from_eye = affine_identity();
};
[[nodiscard]] RtEyeMotion rt_eye_motion(const Affine34& view_now, const Affine34& view_before, bool before_known) noexcept;

// The path tracer's means go on while the eye stays within a tenth of a pixel of the view they began at (`began`, its
// world_from_eye; RTQA-052): turned by at most kRtPathsHeldShare of a pixel's angle (|ray[0]|), moved by at most that
// share of a pixel's footprint at kRtPathsNearest units (the nearest a surface stands to the game's camera), and a
// millionth of the eye's distance from the origin for a float's drift. Measured from where the means began, not from
// the frame before: a still camera's spring (a ten-thousandth of a unit each frame, lk-pol-late) started them again on
// every frame by the frame-to-frame rule, and no picture ever converged; a real move, or drift that adds up past a
// tenth of a pixel, still starts them again. What the means blur by is under a tenth of a pixel.
inline constexpr float kRtPathsNearest = 50.0f, kRtPathsHeldShare = 0.1f;
[[nodiscard]] bool rt_view_held_since(const float (&began)[3][4], const RtFrameInput& in) noexcept;

// What a frame did.
struct RtFrameReport {
    std::uint32_t recorded = 0u;     // passes recorded
    std::uint32_t refused = 0u;      // passes the back end did not record (no shader in this build, or the driver)
    std::uint32_t aside = 0u;        // of the recorded ones, those on the async compute queue (RtSchedule::aside)
    std::uint32_t instances = 0u;    // in the scene
    std::uint32_t waiting = 0u;      // instances whose mesh has no structure yet
    std::uint32_t skinned = 0u;      // skinned draws posed this frame (in the scene once their structure is built)
    std::uint32_t pose_skipped = 0u; // of the skinned draws, held: the pose pass found their palette as last posed
    std::uint32_t pose_posed = 0u;   // of them, posed by the pose pass (the rest by their draw matrices)
    std::uint32_t particles = 0u;    // particle quads in the particles' structure this frame
    std::uint32_t water_remade = 0u;  // of them, those built anew for other triangles than the frame before's
    std::uint32_t water_rings = 0u;  // the water's displaced rings refitted this frame (water_gpu_pass.h TracedRing)
    std::uint32_t water_placed = 0u; // of them, in the scene under their body's water item
    std::uint32_t water_hidden = 0u; // the water draws whose flat copies no ray meets (their rings stand in for them)
    bool scene = false;              // the top-level structure was built
    bool history = false;            // the passes read the walk before's results
    bool cut = false;                // the histories began again because the view was cut to another shot
    bool factor = false;             // the Apply pass wrote the factor: the renderer may multiply by it
    void* factor_texture = nullptr;  // with `factor`: the factor image in the use the draws' programs sample (ID3D12Resource*)
    void* added_texture = nullptr;   // with `factor`, on a frame lit by lamps: what the renderer adds after the factor (null: none)
    void* clear_texture = nullptr;   // with `factor`: the clear layer's colour (RtRes::Clear: rgb the display's, a 1 where it
                                     // covers) in the use the draws' programs sample, which the renderer draws over the scene
                                     // where the game's first water or glass was (null: no clear layer this frame)
    // With `guides`: an outside denoiser's guides (RtRes::RrDiffuse, RrSpecular, RrNormalRoughness, RrHit, RrDiffuseHit,
    // RrSpecularMotion), in the use the draws' programs sample (rt_denoiser.h DenoiseGuides).
    bool guides = false;
    void* guide_textures[6]{};  // with the roughness apart: [4] what the denoiser leaves alone, [5] null
    void* guide_roughness = nullptr;
    const char* why = nullptr;       // the frame recorded no pass: why (null: it did)
    std::array<std::uint8_t, kRtNodeCount> ran{};  // per node: 1 recorded
};

struct RtPlan;
struct RtPlanInput;
// An image's life over a plan's schedule (rt_image_lives, below).
struct RtImageLife {
    RtRes res = RtRes::None;
    std::uint32_t first = 0u, last = 0u;
    bool shared = false;
};

// An image whose use changes over levels that do not touch it (rt_changes_ahead, below).
struct RtChangeAhead {
    RtRes res = RtRes::None;  // the image as the later node names it, a `Before` where that is another image
    bool write = false;       // how that node uses it
    std::uint8_t level = 0u;  // the level whose barriers may begin the change
};

// The GPU's time of the walk's passes (--diagnostics rt-pass-times): each frame's passes timed between two marks of
// their own (rt::kTimedPassFirst + node) and the walk's whole stretch from its first pass to its last (rt::kTimedWalk),
// summed over a window of frames at one size and one parts word; RtWalk::frame logs the window's means every
// kRtPassTimesFrames frames ("[rt] pass times") and starts the next. A pass's time is from the end of the work before
// its first mark to the end of its own, so passes of one level that overlap share the time between them: the sum of a
// level's passes is the level's, and the walk's stretch is the whole. A pass on the async compute queue (RtSchedule::aside) has its own time, which
// is in no other's: the walk's stretch holds what the graphics queue waited for it, in the first pass after the wait.
inline constexpr std::uint32_t kRtPassTimesFrames = 300u;
struct RtPassTimes {
    std::array<double, kRtTimedCount> ms{};             // summed over the frames that timed the node (or extra stretch)
    std::array<std::uint32_t, kRtTimedCount> frames{};  // frames that timed it
    double walk_ms = 0.0;
    std::uint32_t walk_frames = 0u;
    unsigned width = 0u, height = 0u;
    std::uint32_t parts = 0u;
    std::uint32_t levels = 0u, passes = 0u;  // the last scheduled frame's
    std::uint32_t aside = 0u;                // of them, on the async compute queue
    std::uint32_t window = 0u;               // frames since the window began
};

// A number for each of a list's blocks that stays with its object: the filters over time tell a pixel's surface by it
// (rt_surface.hlsl guide), a lamp its body (RtLamp::slot). The block's place in the list is no such name: all after one that
// comes, goes or changes places would lose their light's history. Blocks of one object that are alike are told apart in
// order, as they pair (pairing.cpp). An object that comes back has its number again; a new stage begins with none.
struct RtBlockNumbers {
    static constexpr std::uint32_t kCount = 1u << 21u;  // what the guide's two half floats hold whole
    static constexpr std::uint32_t kKeptLists = 1024u;  // how long one no list draws is kept
    std::vector<std::uint32_t> of;                      // by the list's block

    void take(const NebulaFrameList& list, std::uint32_t serial, std::uint32_t stage);

private:
    struct Object {
        std::uint32_t seen = 0u, taken = 0u;  // the last list that drew it, how many of its blocks that one had
        std::vector<std::uint32_t> numbers;
    };
    std::unordered_map<std::uint64_t, Object> objects_;
    std::uint32_t serial_ = 0u, stage_ = 0u, next_ = 0u;
};

class RtWalk {
public:
    RtWalk() noexcept;
    RtWalk(const RtWalk&) = delete;
    RtWalk& operator=(const RtWalk&) = delete;
    ~RtWalk();

    // Starts the back end and makes the cache's buffers. False, with nothing made, when rt_start_allowed refuses (the
    // setting is off, the device cannot trace, the build holds no shaders) or the device has no memory for the cache.
    [[nodiscard]] bool start(gpu::Device* device, void* texture_layout);
    // The GPU has finished with everything recorded (the caller waited): frees all, stops the back end.
    void stop() noexcept;
    [[nodiscard]] bool started() const noexcept { return backend_.started(); }
    // The tracer cannot go on: the back end failed, or its images could not be made for kGiveUpAfter frames in a row.
    [[nodiscard]] bool gave_up() const noexcept { return backend_.failed() || image_failures_ >= kGiveUpAfter; }
    // The back end's start's pipelines all made (rt::Backend::poll): the tracer runs from then. `wait_ready`: until
    // they are made or refused.
    [[nodiscard]] bool ready() noexcept { return backend_.poll(); }
    // A hidden start's wait (RenderCore::rt_hold_for_start): until the tracer runs (poll) or cannot (failed). Bounded
    // (RtHoldWatch): false when no pass has been made for `still_most`, the wait given up.
    [[nodiscard]] bool wait_ready(std::chrono::milliseconds still_most = kRtStartStillMost) noexcept {
        RtHoldWatch watch;
        watch.since = std::chrono::steady_clock::now();
        watch.seen = g_rt_pipelines_made.load(std::memory_order_acquire);
        while (!backend_.poll() && !backend_.failed()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (watch.still_too_long(g_rt_pipelines_made.load(std::memory_order_acquire), std::chrono::steady_clock::now(), still_most)) {
                return false;
            }
        }
        return true;
    }

    // A mesh of the renderer's wants a structure of its vertices as they lie, and goes (RenderCore's registry). Cheap and
    // harmless while not started.
    void want(std::uint64_t key, const rt::TriangleInput& input);
    void forget(std::uint64_t key);
    // The cook's opacity micromap for mesh `key`'s structure (rt_omm_upload.h choose_cooked_micromap): a Give choice is
    // uploaded and given once the structure is built (frame()), any other leaves it none. The key stays decided until it
    // is forgotten, wanted again in another form (want()) or every micromap is dropped. Nothing while not started.
    void want_micromap(std::uint64_t key, const rt::CookedMicromapChoice& choice);
    [[nodiscard]] bool micromap_decided(std::uint64_t key) const noexcept { return micromaps_.decided(key); }
    // Every cooked micromap goes, from the queue and from the structures (rebuilt without them): what they were made from
    // no longer holds (a texture pack now replaces maps). The number taken from built or given structures.
    std::uint32_t drop_micromaps();
    [[nodiscard]] const rt::MicromapUploads& micromap_uploads() const noexcept { return micromaps_; }
    // The texture store's pack key the cooked micromaps were last decided under (TextureStore::texture_pack_replace_key,
    // RenderCore's: a change decides every mesh's again).
    std::uint64_t micromap_pack_key = 0u;

    // Ray tracing turned on in play (rt_warming.h): begun once the back end's passes are made, then once a frame while the raster
    // draws, in place of frame(); true once the next frame can be traced. cancel_warming: the setting went off.
    void begin_warming() noexcept { warming_.begin(); }
    void cancel_warming() noexcept {
        warming_.cancel();
        (void)backend_.heap_ready(0u);  // one made ahead goes
    }
    [[nodiscard]] const RtWarming& warming() const noexcept { return warming_; }
    bool warm(const RtWarmInput& in);

    // Once a frame, where the scene's depth is final. Nothing, no allocation, no call into the back end, when rt_active()
    // is false. The back end's commands are ended when it returns.
    RtFrameReport frame(const RtFrameInput& in);
    // The frame's first draw comes next in `commands` (while the benchmark times the queues; nothing otherwise): where the
    // graphics work ahead of the async wait begins (rt::kTimedAhead). Once a frame.
    void mark_first_draw(void* commands, unsigned frame_slot, void* descriptors, std::uint64_t frame_index);
    // Once a frame, at the scene's end where a temporal upscaler reads the reactive mask (after the blended draws wrote
    // their alpha into it): raises it where this frame's lamps' light or reflections moved by more than a quarter from
    // their history, and on falling water's foam (rt_reactive.hlsl). False where this frame's walk left none of that
    // (frame_index another frame's, or none of the three ran) or the pass was not recorded.
    bool reactive(const RtReactiveInput& in);
    // The scene's target (read in shaders) as light, whole, in an image of the tracer's: `guides` takes it and the image the
    // denoiser's answer goes to (rt_light_boundary.hlsl). False where it was not recorded: the guides name neither.
    bool light_to_denoiser(const RtLightInput& in, rt::DenoiseGuides& guides);
    // The denoiser's answer shown in the scene's output target (`in.scene`, in storage use), right after it ran.
    bool light_to_scene(const RtLightInput& in);

    [[nodiscard]] rt::Backend& backend() noexcept { return backend_; }
    [[nodiscard]] const rt::RtWaterScene& water() const noexcept { return water_scene_; }
    // Whether the frame before `frame_index` had every body of water in view traced by its rings, none still at its first build: what the
    // walk's start may leave of the game's own (RtStandsFor::WaterBall), the tracer's point being later in the frame.
    [[nodiscard]] bool water_stood(std::uint64_t frame_index) const noexcept { return water_stood_ + 1u == frame_index; }
    // This frame is one of halves (rt_eye_halves): where the sea's rings are traced or the stage's own model draws water (Deep Dark's pools), and
    // in no reference.
    [[nodiscard]] bool eye_halves(const RtFrameInput& in) const noexcept {
        return (rings_placed_ || sheet_drawn_) && !in.reference && !in.paths && rt_eye_halves(in.eye_sea, in.ray, in.viewport);
    }
    [[nodiscard]] const rt::Geometry& geometry() const noexcept { return geometry_; }
    [[nodiscard]] const rt::Scene& scene() const noexcept { return scene_; }
    // The placed water rings' table (water_table_), as the last frame made it.
    [[nodiscard]] std::span<const std::uint32_t> water_table() const noexcept { return water_table_; }
    [[nodiscard]] std::uint32_t skin_buffer() const noexcept { return skin_buffer_; }
    [[nodiscard]] std::uint32_t posed_buffer() const noexcept { return posed_buffer_; }
    [[nodiscard]] const rt::PoseSchedule& pose_schedule() const noexcept { return pose_schedule_; }
    [[nodiscard]] const rt::ParticleQuads& particle_quads() const noexcept { return particles_; }
    [[nodiscard]] std::uint32_t sharc_hash() const noexcept { return sharc_hash_[sharc_rest_]; }
    [[nodiscard]] std::uint32_t sharc_data() const noexcept { return sharc_data_[sharc_rest_]; }
    [[nodiscard]] std::uint32_t instance_buffer() const noexcept { return instance_buffer_; }
    // The pass times' window so far (--diagnostics rt-pass-times; all zero without).
    [[nodiscard]] const RtPassTimes& pass_times() const noexcept { return pass_times_; }
    // The transient heap's packing as made last (empty heap_bytes: none, every image committed on its own).
    [[nodiscard]] const rt::TransientHeapPlan& transient_heap_plan() const noexcept { return alias_plan_; }
    // The frames whose queues' spans went to the benchmark (bench::note_queue_spans).
    [[nodiscard]] std::uint64_t queue_spans_told() const noexcept { return queue_spans_told_; }
    // The image `res` is made as, in this frame's parity (kNoImage: not made).
    [[nodiscard]] std::uint32_t image(RtRes res) const noexcept;

    // The scene camera's world-to-eye matrix and eye-ray terms of the frame before (the caller keeps them here).
    Affine34 view_before{};
    float ray_before[4]{};
    bool view_before_known = false;
    // When the tracer's frame before began and the mean time between its frames (rt_frame_interval_mean; 0 not known).
    std::chrono::steady_clock::time_point frame_clock{};
    bool frame_clock_known = false;
    float frame_interval = 0.0f;
    // The caller's lists of a frame (RtFrameInput::items, instances), kept here so a frame allocates nothing new.
    std::vector<std::uint32_t> frame_items;
    // The census's names (--diagnostics rt-items): each item's material, by its row, this frame's and those of the
    // frame each frame slot last ran (whose counts the slot's counters hold).
    std::vector<std::string> frame_item_names;
    std::string later_told;  // the opaque draws after the tracer's point last named (rt-items)
    std::string later_reads_told;  // what a ray reads on them, last named (rt-items)
    std::string left_names_told;   // the scene's draws left out, last named (rt-items)
    std::array<std::vector<std::string>, 8u> slot_item_names;
    std::vector<std::uint32_t> frame_program_live;  // rt_glue.cpp rt_program_live: the values the draws give their colours
    RtRecordList frame_records;                     // the draws' surface records, after the items (rt_records.h)
    std::vector<std::uint32_t> frame_environments;  // rt_glue.cpp rt_coordinates: the blocks, after the records
    std::vector<std::uint32_t> frame_seas;          // rt_glue.cpp rt_sea_block: code-drawn seas' paint, after the coordinates
    std::vector<std::uint32_t> frame_fogs;          // rt_glue.cpp rt_fog: the draws' fog, after the seas
    std::vector<std::uint32_t> frame_sea_items;     // the items whose word 17 names one of them
    std::vector<RtInstanceIn> frame_instances;
    std::vector<RtSkinIn> frame_skins;
    // The skinned draws' joints in the eye's space (RtSkinIn::joints_at), 12 floats a joint.
    std::vector<float> frame_pose_tables;
    // The visibility buffer's names (vis_buffer.h): by the frame list's item, the tracer's item it is from 1 (0: the
    // tracer holds no item for it), what the raster writes as the draw's item (vis_buffer.hlsl g_vis_item); and the frame's
    // water and glass items in the order their first interface names them (vis_buffer.hlsl g_vis_water_slot).
    std::vector<std::uint32_t> frame_vis_items;
    rt::WaterSlots frame_water_slots;
    std::unordered_map<std::uint32_t, std::uint32_t> frame_skin_draws;  // mesh: its skinned draws so far this frame
    std::unordered_set<std::uint64_t> frame_seen;  // mesh and row of the instances placed
    std::unordered_map<std::uint64_t, std::uint32_t> frame_seen_items;  // mesh and row: the item placed for them
    std::vector<float> frame_set_fills;            // each light set's fill for the shaders (t2; rt_glue.cpp rt_set_fills)
    RtBlockNumbers block_numbers;                  // the walk's list's (rt_takes_lamps)
    std::vector<RtLamp> frame_lamp_input;          // the game's lamps of this walk, in the world (rt_takes_lamps)
    // rt-lamps (launch_args.h kRtDiagnoseLamps): the lamp ids last told, and how the game's record kept up with the frame
    // lists over the window (walks, records not new since the walk before, records more than one ahead, failed reads).
    std::vector<std::uint64_t> lamps_told;
    std::uint32_t lamps_record_frame = 0u, lamps_list_frame = 0u;
    std::uint32_t lamps_walks = 0u, lamps_same = 0u, lamps_ahead = 0u, lamps_failed = 0u, lamps_list_same = 0u, lamps_taken = 0u, lamps_held = 0u;
    std::uint32_t histories_begun = 0u, histories_cut = 0u;  // walks with no history, and those of them a cut asked for
    // The Observatory's star core's own glow draw this walk (rt_glue.cpp rt_scene_items): its live colour (0-1, the
    // display's), its body in the world (radius in [3]) and its candela by its luminance and size. The landmark lamp
    // takes them as the frame's lamps are finished; cleared by rt_takes_lamps.
    bool frame_core_found = false;
    RtLandmarkLight core_light;  // as last drawn: it stands while the core is not (rt_landmark_light)
    bool core_out = false;       // the log's last word: not drawn
    float frame_core_colour[3]{};
    float frame_core_body[4]{};
    float frame_core_candela = 0.0f;
    float core_told[4]{-1.0f, -1.0f, -1.0f, -1.0f};  // the colour and candela last logged
    // The game's lamp beams of this walk (rt_light_volumes): as lights, and the slots of their volumes' draws, sorted.
    std::vector<RtLamp> frame_beam_lamps;
    std::vector<std::uint32_t> frame_hidden_lights;
    // The game's drop shadows this walk: the slots of the volumes' draws the raster leaves out (sorted: the tracer draws
    // those shadows), and the landing cue's line in the world (the feet, the body's radius; the drop's way, its length).
    // The models the game holds switched off, this list's record (RtSignals.h NebulaRtDarkPart): slot and how much of it is
    // off, 1 to 255, by slot.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> frame_dark_parts;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> frame_off_draws;  // the game's draws over the picture on them: constants, how much is off
    std::vector<std::uint32_t> frame_hidden_volumes;
    // The second layer's water and glass draws this walk (their items' places in the frame's list, their structures'
    // keys), and of them those the raster leaves out after the tracer's point (sorted: the clear layer's colour stands for
    // them, rt_clear.hlsl), those whose structure is built.
    std::vector<std::pair<std::uint32_t, std::uint64_t>> frame_clear_draws;
    // The solids the game draws after the tracer's point (its indirect bucket: a tunnel's wall, a reactor's inside), by their places in
    // the frame's list. The depth the tracer reads does not hold them, so the first interface does: they hide the glass behind them.
    std::vector<std::uint32_t> frame_later_solids;
    bool frame_water_clear = false;  // one of them is water of any kind: a sea, falls, drops (rt_water_vis)
    bool frame_water_drawn = false;  // one of them is water: the stage's waves run for it (rt_water_scene.h water_drawn)
    std::vector<std::array<float, 5>> frame_falls;  // falling water drawn as drops: centre, reach, way from the eye
    float falls_phase = 0.0f;
    // The draws the review hides while tracing (RtLook::hidden, blended), left out of the raster with the clear layer's;
    // and black holes' cores as lenses (RtLook::lens): their bound in the world, x y z and the core's radius.
    std::vector<std::uint32_t> frame_hidden_traced;
    // The shapes the game draws fur over this walk (rt_fur_key, sorted): their skins are lit as strands (kRtLookFur), and
    // how many items were.
    std::vector<std::uint64_t> frame_fur_shapes;
    std::uint32_t frame_furred = 0u;
    std::vector<std::array<float, 4>> frame_lenses;
    std::uint32_t frame_lens_draws = 0u;
    std::uint32_t frame_lens_why = 0u;  // the last core's: bit 0 the walk bounded it, bits 1-2 its calc mode, bit 3 joints given  // black holes' cores drawn (RtLook::lens), a lens or not
    float frame_lens_told[4]{};  // the first lens as the frame input has it (the summary)
    std::vector<std::uint32_t> frame_hidden_clear;
    // The blended overlays the review leaves to the game (RtLook::raster), by their draws: the clear layer's colour is
    // drawn over the scene no later than the first of them, so the game draws them over it (a crystal cage's painted
    // highlight drawn before Freezeflame's lake, the first hidden clear draw, was covered by the lake's picture).
    std::vector<std::uint32_t> frame_raster_over;
    // The census of those overlays as the walk meets them: with the clear layer's colour still to draw (drawn first, then
    // they over it), after it was drawn, and before the tracer gave it (drawn under it: covered); the last walk's, and how
    // many it listed. frame_clear_laid: the clear layer's colour drawn over the scene this walk.
    std::uint32_t frame_overlays[3]{}, last_overlays[3]{}, last_overlays_listed = 0u;
    // The passes holding those overlays as the walk took them: replayed, recorded to replay, drawn at once, recorded for
    // workers; and of those walked, the draws not of the scene's own picture.
    std::uint32_t frame_overlay_passes[5]{}, last_overlay_passes[5]{};
    // Those drawn before the tracer's point, held back by the walk until the clear layer's colour is drawn
    // (RenderCore::rt_draw_held_overlays), in the list's order; whether they were drawn this walk; the last walk's count.
    std::vector<std::uint32_t> frame_held_overlays;
    // The player's visible draws drawn again before the held fill, the stencil set to 0 (RenderCore::rt_zero_pipeline).
    std::vector<std::uint32_t> frame_zero_items;
    // The game's fill draws (held, RenderCore::rt_fill_pipeline); whether this walk parked their bit at their place.
    std::vector<std::uint32_t> frame_fill_items;
    bool frame_fill_parked = false;
    bool frame_held_drawn = false;
    std::uint32_t last_held = 0u;
    bool frame_clear_laid = false;
    // Every blended draw of the list the review hides (rt_review_hidden), from the walk's start: left out before the
    // tracer's point too, so its depth never stands where the tracer's scene holds nothing.
    std::vector<std::uint32_t> frame_hidden_review;
    // Code-drawn stand-ins the tracer replaces, left out in whatever layer the game draws them (RenderCore::rt_hides_site,
    // rt_glue.cpp rt_review_hidden): a water sphere's painted inside, the underwater screen filter, a sea's bloom.
    std::vector<std::uint32_t> frame_hidden_site;
    // The blended code-drawn surfaces the tracer shades (a flag, a vine, a normal-mapped object: rt_review_hidden), and the
    // surfaces blended only so that the game can fade them while they are whole (rt_paint.h rt_fade_drawn), drawn
    // by the raster with no blend (RenderCore::rt_solid_pipeline), so their depth and their visibility word are there for
    // the tracer to read.
    std::vector<std::uint32_t> frame_solid_site;
    // Those of them the game draws after the tracer's point (rt_paint.h RtFadeDraw::Early): drawn just before it, and there alone
    // (RenderCore::rt_draw_early).
    std::vector<std::uint32_t> frame_early_items;
    // The draws of materials blended for a fade alone (GpuMesh::fades), for the log: taken as solids; those of them after the tracer's point;
    // another's by their class or row; fading now; not such a draw by their state.
    std::uint32_t frame_fades[5]{};
    // The clear layer's colour (RtFrameReport::clear_texture) until the renderer draws it over the scene, at the first
    // hidden clear draw's turn in the walk (RenderCore::rt_clear_over): the blended draws the game made before its water
    // stay under it, those after it over it. Null once drawn, or with none this walk.
    void* frame_clear_picture = nullptr;
    unsigned frame_clear_size[2]{};
    std::vector<std::uint32_t> frame_drawn_slots, frame_player_slots;  // the scene's opaque draws' slots, the player's
    float frame_cue[2][4]{};
    bool frame_cue_on = false;
    std::uint32_t water_game_frame = 0xFFFFFFFFu;  // the game frame the water last stepped at (RtWaterView::game_step)
    bool paths_full_told = false;  // the path-traced means were whole at the last frame (rt-paths' log line)
    float water_stage_seconds = -1.0f;  // the stage's time at the water's last frame (a run of fixed steps: whether it moved)
    double water_seconds = 0.0;         // the water's time (RtWaterView::time)
    bool frame_on_ground = false;  // the player stands on ground (NEBULA_RT_LANDING_ON_GROUND, rt_glue.cpp rt_drops)
    bool sun_traced = false;                       // the last frame traced a sun (the drops it shadows itself)
    float sun_traced_world[3]{};                   // the last frame's traced sun, toward it in the stage's world
    std::uint32_t frame_drops_taken = 0u;          // drop shadows the tracer draws in place of the game's
    RtEmitterList frame_lamps;                     // and as the lights pass reads them
    std::uint32_t stage_told = 0xFFFFFFFFu;        // the stage whose row the log last named
    // The player's scene draws this frame (its categories, NEBULA_CATEGORY_PLAYER and its parts): all, and those placed.
    std::uint32_t frame_player_draws = 0u, frame_player_placed = 0u;
    std::uint32_t frame_cutouts = 0u;  // instances placed as cutouts (an alpha test their maps decide)
    std::uint32_t frame_blended = 0u;  // instances of the second layer (blended draws: glass, water, a translucent sheet)
    std::uint32_t frame_site_water = 0u;  // of them, code-drawn water (rt_glue.cpp rt_site_water) posed by the skin pass
    std::uint32_t frame_site_solid = 0u;  // code-drawn meshes drawn into the depth, posed by the skin pass (opaque)
    // Bubble effects' particles traced as spheres (rt_glue.cpp rt_scene_items): the draws, the spheres, and the bubbles
    // left as the game's sprites (no room in the arena).
    std::uint32_t frame_bubble_draws = 0u, frame_bubbles = 0u, frame_bubbles_left = 0u;
    // The unit spheres a bubble is drawn as, by its cuts (rt_sphere.h rt_bubble_cuts), their corners in threes; made once.
    std::array<std::vector<std::array<float, 3>>, 3> bubble_spheres;
    std::uint32_t frame_framed_glass = 0u;  // of the second layer, glass drawn opaque over the frame's copy (rt_glue.cpp)
    // Code-drawn water's corners this frame in the tracer's layout (positions, attributes, a list), gathered draw by draw
    // and sent in one piece as an arena of their own; each part's item, skin entry and first byte there.
    struct SiteWaterPart {
        std::uint32_t id = 0u, skin = 0u, at = 0u;
    };
    std::vector<std::uint32_t> frame_water_words;
    std::vector<float> frame_smooth_normals;  // a normal-less clear mesh's smooth normals, 3 a corner (reused)
    std::vector<SiteWaterPart> frame_water_parts;
    // The scene's draws the tracer leaves out this frame, by why (the audit's coverage, G1): not a surface of the world
    // (a dome, a glow, a drawn shadow); another camera's or no rows; blended or not in the depth; a mesh with no
    // structure; drawn after the tracer's point in the list (in the depth the apply sees, not in the scene).
    std::uint32_t frame_left[5]{};
    // Draws whose mesh lies in an arena past the kPassMeshArenas the passes bind: traced, but their surface is the depth's
    // facet (kMeshNone: no vertex normal, colour or map). Logged by the frame, never silent.
    std::uint32_t frame_arena_full = 0u;
    // Opaque draws whose review row leaves them to the game (RtLook::raster): the row acts on a blended draw alone, so
    // these are traced as solids and the row does nothing. Counted and named, never silent (an invariant refuses any).
    std::uint32_t frame_raster_opaque = 0u;
    // The frame's other lights (rt_scene_items), in the world: the particle effects' draws that are lights
    // (RtEffects.tsv), and the glowing parts with a bound (their candela; the list is finished at the stage's white); with
    // how many of each the scene drew and how many the list took (the audit's G6).
    std::vector<RtLamp> frame_effect_lamps, frame_glow_lamps;
    // The game's record as the picture takes it: the stage's last whole one held where a read is lost (rt_game_bridge.h).
    RtSignalsReader signals_reader;
    // The particles a mirror shows (rt_glue.cpp rt_mirror_sprites; rt_reflect.hlsl mirror_sprites), every one the scene
    // draws: each its place in the eye's space, its half side, its colours, its colour mode and blend, its sprite map,
    // the light it takes and gives (rt_particles.h RtSpriteLight).
    struct MirrorSprite {
        std::uint32_t words[12];
    };
    std::vector<MirrorSprite> frame_sprites;
    // Those of the draws that may be spheres instead, each with its draw; `keep_left_sprites`: the ones whose draw was not taken as spheres
    // (`traced`: frame_clear_draws) join the mirrors' after all: left as sprites they were in the picture and in no mirror.
    std::vector<std::pair<std::uint32_t, MirrorSprite>> frame_bubble_sprites;
    struct WhiteDraw {
        std::uint32_t constants;
        std::array<float, 3> middle;  // in the eye's space
        std::uint8_t mist;  // core/rt_particles.h kRtMistSpray, kRtMistVeil
    };
    std::vector<WhiteDraw> frame_white;  // the draws of water in air
    float light_sun[3]{}, light_sky[3]{};    // the last frame's traced sun and lighting sky
    static void keep_left_sprites(std::vector<MirrorSprite>& sprites, const std::vector<std::pair<std::uint32_t, MirrorSprite>>& bubbles,
                                  const std::vector<std::pair<std::uint32_t, std::uint64_t>>& traced);
    // The block the mirrors read (rt_mirror_sprites.hlsli): kSpriteHeadWords of head, then each sprite's words. The head: how many, the
    // largest half side, two spare, then the box every square lies in however it turns (its corner stands sqrt 2 half sides off):
    // its low corner, a spare, its high one, a spare. A ray clear of the box meets none, and asks nothing of the structure.
    static constexpr std::size_t kSpriteHeadWords = 12u;
    static constexpr float kSpriteCorner = 1.4142137f;
    static std::array<std::uint32_t, kSpriteHeadWords> sprite_head(const std::vector<MirrorSprite>& sprites) noexcept;
    // The item the particles' structure is placed as (rt_glue.cpp rt_scene_items: one of its own, no mesh the tracer
    // reads), kNoParticlesItem where the frame has no sprites.
    static constexpr std::uint32_t kNoParticlesItem = 0xFFFFFFFFu;
    std::uint32_t frame_particles_item = kNoParticlesItem;
    // The glowing parts that may be lamps, before the frame keeps the kRtGlowLampsMost that light the view most
    // (rt_glue.cpp rt_keep_glow_lamps): each with its item and its light at the eye.
    struct GlowCandidate {
        RtLamp lamp;
        std::uint32_t item = 0u;
        float score = 0.0f;
        float row_candela = 0.0f;  // the row's candela for the whole thing, which its parts share (rt_share_candela)
    };
    std::vector<GlowCandidate> frame_glow_candidates;
    std::vector<std::array<float, 4>> frame_glow_bodies;  // every glowing draw's bound (rt_drop_owned)
    std::uint32_t frame_glow_left = 0u;  // candidates past kRtGlowLampsMost, made area lights
    // The glowing parts' lamps as last drawn (rt_hold_unseen_lamps: one the game stops drawing as it leaves the view is kept
    // there), and the particle effects' as their light follows their particles (rt_steady_lamps); the stage each is of, and
    // the world step it was at; this frame's held glows and fading effects.
    std::vector<RtHeldLamp> held_glows, held_spots;
    std::vector<RtSteadyLamp> steady_effects;
    std::uint32_t held_glow_stage = 0xFFFFFFFFu, held_glow_steps = 0u, steady_effect_stage = 0xFFFFFFFFu, steady_effect_steps = 0u;
    std::uint32_t frame_world_steps = 0u, frame_glow_held = 0u, frame_effects_fading = 0u;
    // The placed meshes by their forms' programs (core::FormMap vertex and pixel hashes, mixed: rt_glue.cpp
    // rt_material_mesh), built again when the count of meshes changes or an entry no longer holds; and each pipeline
    // drawn with another model's material, told once for each pipeline and mesh (rt_material_told_key): a pipeline many
    // meshes share was told again at every change of mesh, 160,000 lines a benchmark.
    std::unordered_multimap<std::uint64_t, std::uint32_t> material_forms;
    std::size_t material_forms_meshes = 0u;
    bool material_forms_stale = true;
    std::unordered_set<std::uint64_t> material_told;
    // Each model's resource hash (ModelData.cpp setResourceName), by its id, from its draws of its own materials: sure
    // once two of its materials give the same; `model_check` its material count and first name hash, so an id given
    // to another model starts afresh (rt_glue.cpp rt_learn_resource).
    struct ModelResource {
        std::uint32_t hash = 0u, from_material = 0xFFFFFFFFu, model_check = 0u;  // from_material: none yet
        bool sure = false;
    };
    std::vector<ModelResource> model_resource;
    std::uint32_t frame_cutout_states = 0u;  // cutout items that carry the cook's states (item word 28)
    bool frame_far_glow = false;         // an area light past the gathered rays' reach (RtFrameInput::far_glow)
    // This frame's clip areas (Matter Splatter's paint, FallOutFieldDraw): the game fills over the clipped map parts
    // where its volumes say; 16 words a volume (rows from the eye's space to the unit shape's, then the shape).
    bool frame_clip_active = false;
    std::vector<std::uint32_t> frame_clip_words;
    // The clip areas' edge glow (rt_scene_items): the target its blurred edge picture is (0: none this frame) and the
    // colour the game lays it in (rgba, 0 to 1).
    std::uint64_t frame_clip_edge_key = 0u;
    // The targets the frame's items read as their maps (a Mii head's drawn face), each once: held as the tracer reads a
    // target from the scene's items to its last pass (Renderer::rt_target_read_begin).
    std::vector<std::uint64_t> frame_target_reads;
    float frame_clip_edge[4]{};
    std::uint32_t frame_area_lights = 0u;  // glowing draws made area lights (kRtItemArea)
    float hot_white = 100.0f;              // the white a hot body's luminance is shown at, cd/m2 (the frame before's)
    float frame_area_reach = 0.0f;         // the farthest side of their bounds from the eye, units (-1: none bound)
    std::uint32_t frame_effect_draws = 0u, frame_effect_particles = 0u, frame_glow_draws = 0u, frame_glow_skinned = 0u;
    std::uint32_t frame_glow_chains = 0u;  // glowing draws made chains of lamps (rt_glue.cpp rt_glow_chain)
    std::uint32_t frame_lamps_game = 0u, frame_lamps_glows = 0u, frame_lamps_effects = 0u, frame_lamps_beams = 0u;
    std::uint32_t frame_domes = 0u;  // the sky's dome draws placed for the rays that look for the sky (rt::kMaskSky)
    std::uint32_t frame_looks = 0u;    // items with their material's record (core::RtLook known)
    std::uint32_t frame_painted[3]{};  // items whose record names a painted reflection, whose draw has its map, that have its block
    const char* sun_told = nullptr;                // the sun's source last logged
    // The dome's running mean as the bounce rays counted it (rt_shade.hlsli rt_count_dome), and the radiance cache's
    // anchor (a point near the camera on a coarse grid, moved only when the camera goes far).
    float dome_mean = 0.0f, dome_colour[3]{};
    core::RtSkyAxis sky_axis{};                    // the way it is counted about
    std::uint32_t dome_stage = 0xFFFFFFFFu;        // the stage the dome's mean is of
    // The map parts (draw slot << 32 | mesh) whose rows this stage has seen: a hash of each one's rows as last seen, and
    // those whose rows have changed since the stage began (a turning planet, a lift, a door): dynamic for the radiance
    // cache (rt_sharc.hlsli kItemDynamic), so a moving part leaves no light behind in the cache's cells.
    std::uint32_t frame_effect_sprites = 0;   // particle lamps coloured by their sprite's mean (TextureStore::mean_colour)
    std::uint32_t frame_glow_unshadowed = 0;  // glowing bodies this frame that cast no shadow (kMaskGlow)
    std::uint32_t frame_glow_cones = 0;       // glowing parts shaped as cones of light made spotlights (core::rt_cone_of)
    int denoiser_told = -1;
    std::uint32_t parts_told = ~0u;  // the parts word last named in the log (rt_glue.cpp)
    std::array<unsigned, 9> plan_told{~0u};  // the plan last named in the log (rt_glue.cpp): parts, sizes, denoiser, generation, preset
    std::uint64_t toggle_spell_told = ~0ull;  // rt-toggle: the spell whose parts the log last named  // the denoiser last named in the log: 0 the tracer's own filters, 1 DLSS Ray Reconstruction
    std::uint32_t moved_stage = 0xFFFFFFFFu;
    std::unordered_map<std::uint64_t, std::uint64_t> part_rows;
    std::unordered_set<std::uint64_t> moved_parts;
    core::RtItemChanges item_changes;  // which of the stage's things change by themselves
    float sun_world[3]{};                          // the game's sun as it last named it, in the world (rt_sun)
    std::uint32_t sun_world_stage = 0xFFFFFFFFu;   // the stage it named it on
    float sky_sun[3]{};                            // the dome's brightest part, in the world (rt_count_dome_directions)
    float sky_sun_weight = 0.0f;                   // its running weight (0: none seen)
    std::uint32_t sky_sun_stage = 0xFFFFFFFFu;     // the stage it is of
    std::uint32_t sky_sun_wait = 0u;               // frames on the stage before its counts are its own (rt_glue.cpp)
    float room[3]{};                               // the closed rooms' light, eased (rt_glue.cpp rt_room)
    std::uint32_t room_stage = 0u;                 // the stage it is of; 0 none yet
    float room_told = -1.0f;                       // its luminance last logged
    float sun_told_world[3]{};                     // the traced sun's way last logged, in the world
    double sharc_anchor[3]{};
    bool sharc_anchored = false;
    std::uint64_t next_summary = 0u;               // the frame of the next summary line (rt_glue.cpp)

    static constexpr std::uint32_t kGiveUpAfter = 30u;
    // The particles' structure: the frame's mirror sprites, as many as there are; the room it starts with.
    static constexpr std::uint32_t kParticleQuadsLeast = 128u;
    static constexpr std::uint64_t kParticlesKey = std::uint64_t{1} << 62u;  // no mesh's, skin's or site's key

private:
    // The images the plan's nodes name, at this size: those it does not name go (freed once nothing recorded reads
    // them), those it names and lacks are made. False when one could not be made.
    bool ensure_images(unsigned width, unsigned height, const RtPlan& plan, std::uint64_t frame_index,
                                     const std::chrono::steady_clock::time_point* until = nullptr);
    // The plan the images are laid out for: the frame's, with the clear layer, the air, the lamps and the glowing lines once a frame of
    // this stage and these parts had them. Laid out for each frame's own plan, water leaving the view or a beam or a line coming into it
    // made the heap and its images anew (12 to 21 ms at 3840x2160 on Direct3D 12) and began every signal's history again.
    [[nodiscard]] RtPlan layout_plan(const RtPlanInput& in, std::uint32_t parts) noexcept;
    std::uint32_t layout_parts_ = 0u;
    std::uint64_t layout_stage_ = 0u;  // water_changes_
    bool layout_clear_ = false, layout_lamps_ = false, layout_lines_ = false;
    bool images_left_ = false;  // ensure_images stopped at its `until`: some are still to make
    double image_ms_per_byte_ = 0.0;  // the slowest so far: what the next one may take
    [[nodiscard]] bool follow_water_stage();
    RtWarming warming_;
    bool first_told_ = false;   // the first traced frame's parts, told once a start
    // The radiance cache's buffers while a planned pass reads them (made again, and cleared, when a part needs them
    // back); retired when none does.
    bool ensure_cache(bool wanted, std::uint64_t frame_index);
    bool ensure_instance_buffer(std::uint32_t count, std::uint64_t frame_index);
    bool ensure_skin_buffer(std::uint64_t bytes, std::uint64_t frame_index);
    // The posed buffer of `capacity` bytes at least: grown (the old one retired, every draw placed and posed anew).
    bool ensure_posed_buffer(std::uint64_t bytes, std::uint64_t frame_index);
    // A mesh's cooked pose streams in a buffer of the tracer's (SKN4, then TANG and BNRM on 256 bytes), made once; the
    // offsets of the tangents and the bent normals (0: none).
    struct PoseStreamBuffer {
        std::uint32_t buffer = rt::kNoBuffer;
        std::uint32_t tangents_at = 0u, normals_at = 0u;
        std::uint32_t vertices = 0u;
        rt::PoseStreams streams;   // its model's bind tables
        std::vector<float> binds;  // each draw matrix's bind_from_draw (rt::pose_bind_table)
    };
    const PoseStreamBuffer* pose_stream_buffer(std::uint32_t mesh, std::uint64_t frame_index);
    // One skinned draw through the pose pass; false where it could not be (no streams, upload memory full): the caller
    // poses it by its draw matrices.
    bool pose_draw(const RtFrameInput& in, std::size_t index, RtFrameReport& report);
    // The frame's mirror sprites in the particles' structure (rt::ParticleQuads; built anew each frame).
    void pose_particles(const RtFrameInput& in, RtFrameReport& report);
    // The skinned draws posed into the skin buffer and named to the geometry as moving meshes; false when none could be.
    bool pose_skins(const RtFrameInput& in, RtFrameReport& report);
    void free_images(std::uint64_t frame_index) noexcept;
    void retire_heap(std::uint64_t frame_index) noexcept;  // the transient heap and its placed images, as retired
    void release_retired(std::uint64_t frame_index) noexcept;
    bool bind_node(const RtNode& node, rt::PassBinds& binds, const RtPlan& plan) const;
    // The denoiser plug-in's node: its own passes over the frame's pictures.
    bool record_denoiser(const RtNode& node, const RtFrameInput& in, const RtPlan& plan);
    [[nodiscard]] rt::NrdPass::Retire retiring(std::uint64_t frame_index) {
        return [this, frame_index](std::uint32_t image) { retired_.emplace_back(frame_index, image); };
    }
    bool fill_noise(const RtFrameInput& in, const rt::PassBinds& common);

    rt::Backend backend_;
    rt::Geometry geometry_{backend_};
    rt::Scene scene_{backend_};
    rt::MicromapUploads micromaps_{backend_, geometry_};
    rt::RtWaterDevice water_device_{backend_};  // the stage's water on this back end (RtFrameInput::water)
    rt::RtWaterScene water_scene_;
    std::uint64_t water_changes_ = 0u;          // rt_fluid_stage's count the scene was loaded at
    bool water_programs_ = false;
    std::string water_told_;                  // the last refusal of the water's told (once until it changes)
    // This frame's traced water rings (water_gpu_pass.h TracedRing): their structure key, the water-body value of the
    // draws whose item they take (RtInstanceIn::water_body), and their translation in the world.
    struct WaterRing {
        std::uint64_t key = 0u;
        std::uint32_t body = 0u;  // the stage's
        std::uint8_t owner = 0u;  // 1 + body, as WaterItems names the draws'
        float translation[3]{};
        float low[3]{}, high[3]{};  // the box it lies in, in the stage's world (TracedRing)
    };
    std::vector<WaterRing> water_rings_;
    std::unordered_map<std::uint64_t, std::uint64_t> ring_triangles_;  // by its key, the triangles a ring's structure was last built over (TracedRing::revision)
    // The frame's water draws by the body each is the surface of (find_water_items): 1 + the body, 0 no body of the stage's (its own
    // water, or past kRtWaterOwners). By owner: whether it has rings this frame, its first draw's item (the rings'), and whether
    // its draws are met by no ray (the rings stand in for them).
    static constexpr std::size_t kRtWaterOwners = 256u;
    struct WaterItems {
        std::array<bool, kRtWaterOwners> wanted{}, found{}, hidden{};
        std::array<bool, kRtWaterOwners> ready{};  // every ring of the body built at least once
        std::array<std::uint32_t, kRtWaterOwners> id{};
        std::vector<std::uint8_t> instances, skins;  // each draw's owner, in the frame's order
    };
    void refit_water(RtFrameReport& report);
    [[nodiscard]] WaterItems find_water_items(const RtFrameInput& in) const;
    // This frame's: the water draws the rings take (their item and owner), the owners with a ring in the
    // scene, and whether any ring stands there (the clear layer's visibility then meets them: g_pass.y of
    // primary-vis-clear). A draw is marked kRtItemRinged on the table's copy only where a ring of its body stands: a body
    // whose rings wait for their first build keeps its drawn water.
    std::vector<std::pair<std::uint32_t, std::uint8_t>> ringed_items_;
    std::array<bool, kRtWaterOwners> ring_bodies_placed_{};
    std::array<std::uint32_t, kRtWaterOwners> item_rings_{};  // by owner: its first ring in the table, from 1 (kRtItemRingWord)
    std::array<rt::TextureView, rt::kPassSea> sea_now_{};  // this frame's sea (t32 up)
    bool rings_placed_ = false;
    bool sheet_drawn_ = false;    // no ring, but water in the frame's items as the stage's model draws it, and no ring of it still to come
    std::uint64_t water_stood_ = ~std::uint64_t{0} - 1u;  // the last frame of water_stood; before the first none
    RtWaterBox water_box_{};  // this frame's
    void place_water(const WaterItems& items, const RtFrameInput& in, RtFrameReport& report);
    // This frame's table of the placed rings, sent after the items (rt_common.hlsli rt_hit_triangle): the scene's instance
    // the first is and how many there are, two words a ring, then their bodies' rows in the eye's space. A row's byte in
    // it is the table's own; the upload adds where the table lies. Empty with no ring.
    std::vector<std::uint32_t> water_table_;
    rt::TextureView falls_now_{};             // this frame's t8 of the clear layer: the water's falls, else in.falls
    float water_medium_now_[2][4]{};          // and its g_pass_value[1], [2]
    // The radiance cache's two tables, so that no pass reads the one being written (rt_sharc.hlsl): the update reads the table
    // at rest and adds to the other; the resolve reads that and writes the one at rest, which every later pass reads. They
    // change places after each resolve, so the bounce and the reflections, which come before the update, read the other.
    std::uint32_t sharc_hash_[2] = {rt::kNoBuffer, rt::kNoBuffer}, sharc_data_[2] = {rt::kNoBuffer, rt::kNoBuffer};
    std::uint32_t sharc_rest_ = 0u;
    std::uint32_t clear_counts_ = rt::kNoBuffer;  // the clear tiles' groups (RtClearTiles)
    std::uint32_t instance_buffer_ = rt::kNoBuffer;
    std::uint32_t instance_capacity_ = 0u;
    std::uint32_t skin_buffer_ = rt::kNoBuffer;  // the skinned draws' posed vertices (12 bytes each), rewritten each frame
    std::uint64_t skin_capacity_ = 0u;
    std::array<std::uint32_t, kRtResCount> images_[2];
    unsigned images_width_ = 0u, images_height_ = 0u;
    // The picture's size in the last walk, and the walks still to dispatch over the images' whole size: two from a change of
    // it or from new images (one for each of a history's two), so what lies past the picture's edge names no surface.
    unsigned drawn_width_ = 0u, drawn_height_ = 0u;
    std::uint32_t whole_walks_ = 0u;
    // The transient heap: the images rt_image_lives lets share memory, placed in one heap by rt::pack_transient_heap,
    // with the aliasing barriers due before each level (alias_at_); the lives it was packed for (a plan whose lives
    // differ packs it again) and the packing (transient_heap_plan). Heaps retired as images are.
    std::uint32_t alias_heap_ = rt::kNoHeap;
    std::array<bool, kRtResCount> aliased_{};
    struct AliasAt {
        std::uint32_t level = 0u;
        RtRes image = RtRes::None;
    };
    std::vector<AliasAt> alias_at_;
    std::vector<RtChangeAhead> changes_ahead_;  // the frame's (rt_changes_ahead), and what one level begins of them, kept so a frame allocates nothing new
    std::vector<rt::ImageUse> image_uses_;
    std::array<std::array<bool, kRtTimedCount>, kFramesInFlight> timed_aside_{};  // by frame slot: the passes timed on the async compute queue
    std::vector<RtImageLife> alias_lives_;
    rt::TransientHeapPlan alias_plan_;
    bool heap_refused_told_ = false;  // the device's refusal of that heap, told once
    std::vector<std::pair<std::uint64_t, std::uint32_t>> retired_heaps_;  // frame, heap
    // The walks traced so far: which of a history's two images is this walk's (parity_), the noise's slice and the
    // checkerboards' phase (g_more.y). By the walks, not the renderer's frames: a frame with no walk (dropped, or its list
    // left undrawn) moves none of them, so the next walk finds the one before it where it lies.
    std::uint32_t walk_count_ = 0u;
    std::uint32_t parity_ = 0u;
    bool history_ = false;
    bool lamps_before_ = false;  // the frame before ran the lights pass: its reservoirs are there
    bool guides_before_ = false;      // the frame before's signals went to an outside denoiser (RtPlan::guides)
    bool seen_before_ = false;        // the frame before kept the light on what it showed (LightSeen)
    bool shade_before_ = false;       // and its built-in denoiser the sun's shadow (SunOut)
    bool whole_before_ = false;       // and its lamps' pass their unshadowed light (LightsWhole)
    rt::NrdPass denoiser_;            // the built-in one
    // The walks in a row in which the pass that holds the raw signals ran in these images, up to two: from two on both images of each of its pairs hold what an empty pixel has, and the groups that show no surface may be left
    // (rt_surface_groups.hlsli). `groups_left_`: so in this walk.
    std::uint32_t emptied_walks_ = 0u;
    bool groups_left_ = false;
    bool clear_before_ = false;       // the frame before ran the clear layer's filter: its average and guide are its
    bool indirect_before_ = false;  // the frame before ran the sky and bounce light: its reservoirs are there
    bool volume_before_ = false;    // the frame before ran the light volume: its volumes are its history
    bool paths_before_ = false;     // the frame before ran the path tracer: its means are its history
    float paths_began_[3][4]{};     // the view (world_from_eye) the path tracer's means began at (rt_view_held_since)
    float paths_seconds_ = -1.0f;   // the stage's time of the last frame (stage_seconds; -1 none yet)
    bool paths_whole_ = false;      // the frame before's paths were kRtPathsEach a pixel
    std::uint32_t paths_frame_ = 0u;  // the frames since the means began: the path tracer's seeds (g_more.y)
    // What the reactive pass reads, from the walk of frame reactive_frame_ (none: ~0): the frame's constants and item
    // table, the lamps' moments (t9), the reflections' change (t10), the clear layer's items (t6); g_pass.w its bits.
    rt::PassBinds reactive_binds_{};
    std::uint64_t reactive_frame_ = ~std::uint64_t{0};
    std::uint32_t reactive_bits_ = 0u;
    float reactive_clear_ = 0.0f;  // rt::GuideForm::clear_reactive, this frame's
    unsigned reactive_size_[2]{};
    bool reactive_told_ = false;  // the log has said once what the reactive pass takes
    // The light boundary's images (rt_light_boundary.hlsl), kept while an outside denoiser takes light: 0 what it takes, 1 what
    // it gives.
    struct LightImage {
        std::uint32_t image = rt::kNoImage;
        unsigned width = 0u, height = 0u;
    };
    LightImage light_images_[2]{};
    // What the tracer put in the frame's picture (Added) and the clear layer's over it, which the way to light holds effects to; and
    // the guides' diffuse albedo, whose open sky that way fills.
    std::uint32_t traced_[3] = {rt::kNoImage, rt::kNoImage, rt::kNoImage};
    std::uint64_t traced_frame_ = ~std::uint64_t{0};
    [[nodiscard]] bool light_image(LightImage& image, unsigned width, unsigned height, const char* name, std::uint64_t frame_index);
    void free_light_images(std::uint64_t frame_index) noexcept;
    [[nodiscard]] bool light_pass(const RtLightInput& in, bool back, const rt::PassBinds& images, unsigned width, unsigned height);
    bool sharc_clear_ = true;       // the radiance cache is cleared before its next update (new, or a new stage or anchor)
    std::uint32_t sharc_key_ = 0u;
    bool noise_filled_ = false;
    std::uint64_t last_frame_ = 0u;
    std::uint32_t image_failures_ = 0u;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> retired_;          // frame, image
    std::vector<std::pair<std::uint64_t, std::uint32_t>> retired_buffers_;  // frame, buffer
    std::vector<std::uint8_t> posed_;  // per RtFrameInput::skins of the frame: 1 posed and named to the geometry
    bool vis_missing_told_ = false;    // said once: the renderer gave no visibility buffer
    // The pose pass: the posed buffer (each draw's two slots: rt::PoseSchedule) and the meshes' stream buffers.
    rt::PoseSchedule pose_schedule_;
    rt::PoseHold pose_hold_;  // each draw's pose identity, through the camera's rounding (RB-15)
    std::uint32_t posed_buffer_ = rt::kNoBuffer;
    std::unordered_map<std::uint32_t, PoseStreamBuffer> pose_streams_;
    std::vector<float> pose_palette_scratch_, pose_tracer_scratch_;
    // The particles' bodies (rt::ParticleQuads) and the index buffer their structure reads, made again where their room
    // changes.
    rt::ParticleQuads particles_{kParticleQuadsLeast};
    std::uint32_t particle_indices_ = rt::kNoBuffer;
    std::uint32_t particle_index_room_ = 0u;
    bool particles_live_ = false;
    const char* told_ = nullptr;  // the last `why` logged
    // The pass times (rt-pass-times): this frame times its passes; the window's sums. read_pass_times takes the frame
    // slot's last finished frame's into the window and logs a full window.
    bool timing_ = false;
    std::uint64_t ahead_frame_ = ~std::uint64_t{0};  // the frame mark_first_draw marked last
    // The walk's frame on the CPU by its parts (rt-pass-times, RB-18): the structures' builds, the skins, the water, the
    // scene's instances, the tables, the passes recorded; their means every kFrames frames.
    struct CpuParts {
        static constexpr std::uint32_t kFrames = 600u;
        std::array<double, 6> ms{};
        std::uint32_t frames = 0u;
        std::chrono::steady_clock::time_point last{};
        void start() noexcept { last = std::chrono::steady_clock::now(); }
        void mark(std::size_t part) noexcept;
        void end() noexcept;
    } cpu_parts_;
    RtPassTimes pass_times_{};
    void read_pass_times(unsigned frame_slot, unsigned width, unsigned height, std::uint32_t parts, void* graphics_queue);
    std::uint64_t queue_spans_told_ = 0u;  // frames whose queues' spans went to the benchmark
};

// The passes of a frame in the order they run, or none: false rt_active(), or a frame with nothing to trace. Pure, so a
// test plans without a GPU.
// The reference picture's plan lists each of its nodes once, in kRtNodes' order: RtWalk::frame runs the sun pass and an
// accumulate kRtReferenceSamples times between Surface and Apply.
struct RtPlanInput {
    bool scene = false;
    bool depth = false;
    bool rows = false;
    bool reference = false;
    bool paths = false;  // the path-traced reference (over `reference`)
    bool guides = false;  // an outside denoiser's guides (the real-time graph alone)
    bool roughness_apart = false;  // rt::GuideForm::roughness_apart
    bool signals = false;      // the signals' measure: every signal whose passes run (--diagnostics rt-signals)
    std::uint32_t signal = 0u;  // one signal shown alone (rt-signal-*), 0 none
    bool lamps = false;  // the frame has emitters and the lights' part is on: the lights pass
    bool lines = false;  // a glowing line is among them: the lines' two passes
    bool indirect = false;  // the sky and bounce light's part is on: the gather
    bool bounce = true;     // and it is above Low (rt_light_bounces): what its rays meet is lit, not the open sky counted alone
    bool reflect = false;   // the reflections' part is on: R traced
    bool clear = false;     // the frame holds water or glass and the clear layer's part is on
    bool volume = false;    // the frame has air, water about the eye or a beam, and the volume's part is on
    // The sun's part is on: its rays over the opaque layer. Off, the apply and the specular picture take the
    // sun unshadowed and the passes are not planned. Each part plans its own passes alone:
    // the radiance cache and the shading frame run wherever any part that shades hits does (RtPlan::cache).
    bool sun = true;
    // The built-in denoiser is there (rt::nrd_library): without it, and with no outside one, nothing is traced, for no picture is shown as its rays leave it.
    bool denoiser = false;
    rt::NrdPreset preset{};  // and how it runs (rt_denoise_preset)
};
struct RtPlan {
    std::array<std::uint8_t, kRtNodeCount> nodes{};  // the nodes' indices in kRtNodes, in order
    std::uint32_t count = 0u;
    bool reference = false;
    bool paths = false;
    bool guides = false;
    // Raw signals: the composite takes this frame's rays as they are, for a denoiser that follows it.
    bool raw = false;
    bool denoised = false;  // the built-in denoiser's frame
    bool shows = false;     // and its picture of what it takes is asked for (kRtSignalDenoiser)
    rt::NrdPreset preset{};
    bool roughness_apart = false;
    bool lamps = false;
    bool lines = false;
    bool indirect = false;
    bool reflect = false;
    bool clear = false;
    bool volume = false;
    bool sun = false;    // the sun's rays over the opaque layer
    bool cache = false;  // the radiance cache's passes (cleared, updated, resolved): the gather, the reflections or the clear layer read it
    const char* why = nullptr;  // count 0: why
};
[[nodiscard]] RtPlan rt_plan(const RtPlanInput& in) noexcept;
// Whether a frame of this plan makes an image a node of it writes.
[[nodiscard]] constexpr bool rt_image_made(RtRes res, const RtPlan& plan) noexcept {
    return res == RtRes::NrdShown ? plan.shows : rt_res_base(res) == RtRes::LightsWhole ? plan.denoised : rt_guide_made(res, plan.roughness_apart);
}

// Whether node `later` must be recorded after node `earlier` when both are in a frame's plan: it reads an image the
// earlier one writes (a `Before` only where its pair is one image), it writes an image the earlier one reads or writes,
// both touch the radiance cache and one of them writes it, it reads the visibility buffer of the layer the earlier one
// makes (t6: every node after the opaque layer's, every clear node after the clear layer's).
[[nodiscard]] bool rt_node_needs(const RtNode& later, const RtNode& earlier) noexcept;
// The real-time plan in the order RtWalk::frame records it: by levels of the frame graph, each node one level past the
// last node it needs (rt_node_needs); within a level those that cast rays first, else in the plan's order. The nodes of a level need nothing of each
// other: they are prepared with one batch of barriers (rt::Backend::prepare) and run side by side, so the frame waits
// once a level, not once a pass. The reference's and the path tracer's plans keep their own order (not scheduled).
//
// Some of the passes may run on the async compute queue instead (`aside`: rt_runs_aside), in their order, beside the graphics queue's levels
// from `aside_from` to the one before `aside_to`: past the last node of the graphics queue they need, and before the first that needs one of
// them. The frame then has one fork and one join, however many passes are aside. The method is Frostbite's (O'Donnell, "FrameGraph: Extensible
// Rendering Architecture in Frostbite", GDC 2017, https://www.gdcvault.com/play/1024612): the passes are named by hand, the sync point is the
// first use of what they made on the other queue, and the images they touch live over the whole of it (rt_image_lives). Where no pass
// of the graphics queue is between the two there is nothing to run beside: none is aside.
struct RtSchedule {
    std::array<std::uint8_t, kRtNodeCount> nodes{};  // the plan's nodes (kRtNodes indices) in recording order
    std::array<std::uint8_t, kRtNodeCount> level{};  // each one's level, by its place in `nodes`
    std::array<bool, kRtNodeCount> aside{};          // may run on the async compute queue, by its place in `nodes`
    std::uint32_t count = 0u;
    std::uint32_t levels = 0u;
    std::uint32_t aside_from = 0u, aside_to = 0u;    // the levels beside them (equal: none is aside)
};
// Whether a node is one for the async compute queue: the radiance cache's update, up to 1.6 ms of rays nothing in the frame waits for, beside the
// denoiser, the clear layer and the composite. (The air's two passes need as little of the frame but take 0.05 ms, less than a fork's two submissions.)
[[nodiscard]] constexpr bool rt_runs_aside(const RtNode& node) noexcept {
    // (Its shader does not read the raster's depth, t5: the use it is in there is the graphics queue's own.)
    return node.cache == RtCache::Add;
}
// Whether a node is there for the radiance cache's sake.
[[nodiscard]] constexpr bool rt_keeps_cache(const RtNode& node) noexcept { return node.cache == RtCache::Write || node.cache == RtCache::Add; }
[[nodiscard]] RtSchedule rt_schedule(const RtPlan& plan) noexcept;
// A plan's nodes at the levels they have in the schedule of `layout`, a plan that holds them all: what the images laid out for
// `layout` (rt_image_lives) need of the order, so a frame without its water or its air keeps the images and the heap.
[[nodiscard]] RtSchedule rt_schedule_in(const RtPlan& layout, const RtPlan& plan) noexcept;
// The images whose use changes over levels that do not touch them: last used in one way in a level, next in the other two levels on or later. The
// change of each may begin with the barriers of the schedule's next level (`level`) and need not end before that use (rt::Backend::prepare's
// `ahead`; Direct3D 12's split barriers, https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12).
// In the order of the levels. None of an image a pass takes past its node's own reads (rt_res_read_after_walk), and none of a pass that runs
// aside (`aside`: those do), whose queue has barriers of its own.
// (RtChangeAhead: above RtWalk.)
void rt_changes_ahead(const RtSchedule& schedule, bool aside, std::vector<RtChangeAhead>& out);

// The walk's images' lives over a real-time plan's schedule (rt_schedule's levels): each image the plan names (by its
// resource's base), the first and last level a node of the plan reads or writes it, and whether it may share memory in
// the walk's transient heap (rt::pack_transient_heap): not a history image, not one of those that are kept (rt_res_kept), and
// first touched this frame by a write (every read follows a write: rt_walk_tests checks the graph so). The images the
// renderer reads after the walk (the factor, the added colour, the clear layer's colour, an outside denoiser's guides,
// the reactive pass's reads) and the visibility buffers every later pass binds at t6 live to the frame's end (`last`
// the schedule's level count). What a node aside touches lives over all the levels beside it (RtSchedule::aside_from to aside_to), whether this
// frame runs it there or not. Empty for the reference's and the path tracer's plans: not scheduled, their images
// are committed each on its own.
// (RtImageLife: above RtWalk.)
[[nodiscard]] std::vector<RtImageLife> rt_image_lives(const RtPlan& plan);
// The renderer's and the later passes' reads past a node's own (rt_image_lives keeps them to the frame's end).
[[nodiscard]] bool rt_res_read_after_walk(RtRes res) noexcept;
// What an image holds from the frames before, though it is no pair: the noise, filled once; when each group last showed a surface; and the clear layer's picture (ClearShown), which the
// renderer draws over the whole scene while its pass writes the layer's own tiles alone (RtGrid::ClearTiles).
[[nodiscard]] bool rt_res_kept(RtRes res) noexcept;

// The window's line: "<width>x<height> parts 0x<parts>, mean of <n> frames: walk <ms> ms (<passes> passes in
// <levels> levels); <node> <ms> <node> <ms> ..." with the nodes in kRtNodes' order (those timed), "" with no frame timed.
[[nodiscard]] std::string rt_pass_times_line(const RtPassTimes& times);

// Smooth normals for a code-drawn clear mesh that gives none (OceanBowl, OceanRing, OceanRingPipeInside, WhirlPool: no
// NORMAL input): `places` 3 words a corner (its position's float bits), `corners` a list of triangles; `normals` 3
// floats a corner. Each corner takes the area-weighted sum of the faces about its position, matched bit for bit (a
// strip list repeats a shared vertex at the same place, so a corner's index alone left a crease at every strip's
// seam); {0, 0, 0} where the sum is degenerate. With no normal the clear layer shaded each triangle flat, the grid's
// facets shimmering on the sea.
void rt_smooth_corner_normals(const std::uint32_t* places, std::uint32_t corners, float* normals);

}  // namespace galaxy::render::core
