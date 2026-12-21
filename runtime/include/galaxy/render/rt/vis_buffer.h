// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The visibility buffer (audit 02 2.5, 8): primary visibility by construction. The raster writes, for every pixel it
// draws opaque, which surface it drew there: the tracer's item (the row of the frame's item table the draw is, from 1)
// and the triangle (SV_PrimitiveID: the structure is built from the same index range in the same order, so the raster's
// triangle number is the structure's), with its motion; and, for the first water or glass surface on the pixel (the
// clear layer the raster leaves to the tracer), that surface alone in a target of its own (R32UI, with a D32 depth of
// its own, so neither an opaque surface nor a sheet behind it can take its place or its precision).
//
// The tracer's primary visibility (rt_primary_vis.hlsl) is then a lookup of what the raster wrote: no camera ray, no
// comparison with the drawn depth, no slack. A pixel names exactly the surface the raster shows, so a curved surface's
// pixels can never name another one (the black diamonds and neon grass were the slack test's) and no "drawn but not
// held" pixel exists for an item the frame lists. vis_resolve.hlsl rebuilds the exact hit from that triangle: the camera
// ray met with the triangle's plane, its barycentrics and their screen derivatives in closed form (the texture
// gradients a raster's quad would take, exact rather than differenced), for skinned (posed) and curved meshes alike.
//
// This header is the contract both sides keep, and the CPU's form of every rule the shaders apply (vis_buffer.hlsl,
// vis_resolve.hlsl, rt_primary_vis.hlsl), which the tests hold them to.
//
// The raster's words (program.hlsli NATIVE_VIS, the walk's own draws, galaxy/render/program_table.h kProgramVis) name
// the frame list's item from 1, not the tracer's: the walk draws a pixel before the tracer has made the frame's items
// (rt_glue.cpp rt_scene_items runs at the scene's opaque end, after its opaque draws), so the word names what the walk
// knows as it draws (the draw's list item, each instance of a batched call the next) and the tracer takes it to its own
// item through the frame's list map (RtWalk::frame_vis_items, uploaded after the water slots: vis_list_lookup). The clear
// layer's first interface is drawn the same way (the clear draws' own programs in their visibility form, into a target of
// the opaque word's format with a D32 depth of its own: kWaterVisFormat), after the items are made.

#include "galaxy/render/rt/rt_backend.h"

#include <cstdint>
#include <span>
#include <vector>

namespace galaxy::render::rt {

// The targets. The opaque visibility: two uints (the item from 1, the triangle). The clear layer's first interface: the
// same two uints (the nearest water or glass draw's list item from 1, its triangle), its depth a 32-bit float of its own.
// The motion: two halves, the pixel's move since the frame before in pixels (vis_motion).
inline constexpr ImageFormat kVisFormat = ImageFormat::Rg32ui;
inline constexpr ImageFormat kWaterVisFormat = ImageFormat::Rg32ui;
inline constexpr ImageFormat kVisMotionFormat = ImageFormat::Rg16f;
inline constexpr std::uint32_t kVisNoPrimitive = 0xFFFFFFFFu;  // what a pixel no surface was drawn on holds (with item 0)

struct VisSample {
    std::uint32_t item = 0u;                 // the item from 1; 0 none
    std::uint32_t primitive = kVisNoPrimitive;
    friend bool operator==(const VisSample&, const VisSample&) = default;
};

// The pixel the raster drew item `item` (its row of the item table, below kItemsMost) and triangle `primitive` on.
[[nodiscard]] constexpr VisSample vis_pack(std::uint32_t item, std::uint32_t primitive) noexcept { return {item + 1u, primitive}; }
// The item and triangle a pixel names; false for a pixel no surface was drawn on (item 0) or an item past the table.
[[nodiscard]] bool vis_unpack(VisSample sample, std::uint32_t& item, std::uint32_t& primitive) noexcept;

// The clear layer's first interface, one uint: the water or glass item's slot in the frame's list of them (WaterSlots)
// from 1 in the top kWaterSlotBits, its triangle in the rest. 0: none. A slot or triangle past its bits is refused, never
// wrapped onto another surface's number.
inline constexpr std::uint32_t kWaterSlotBits = 11u, kWaterPrimitiveBits = 32u - kWaterSlotBits;
inline constexpr std::uint32_t kWaterSlotsMost = (1u << kWaterSlotBits) - 1u;  // slots 0 .. kWaterSlotsMost - 1
inline constexpr std::uint32_t kWaterPrimitivesMost = 1u << kWaterPrimitiveBits;
[[nodiscard]] bool water_vis_pack(std::uint32_t slot, std::uint32_t primitive, std::uint32_t& word) noexcept;
[[nodiscard]] bool water_vis_unpack(std::uint32_t word, std::uint32_t& slot, std::uint32_t& primitive) noexcept;

// The frame's water and glass items in the order they were given slots: what the clear layer's first interface names.
class WaterSlots {
public:
    void clear() noexcept { items_.clear(); }
    // Item `item`'s slot (an item given twice keeps its first); false once kWaterSlotsMost are given (counted).
    bool add(std::uint32_t item, std::uint32_t& slot);
    [[nodiscard]] bool item_of(std::uint32_t slot, std::uint32_t& item) const noexcept;
    [[nodiscard]] std::span<const std::uint32_t> items() const noexcept { return items_; }  // by slot: the table t3 holds
    [[nodiscard]] std::uint64_t refused() const noexcept { return refused_; }

private:
    std::vector<std::uint32_t> items_;
    std::uint64_t refused_ = 0u;
};

// The frame's list map as the visibility table holds it after the water slots (rt_walk.cpp, rt_primary_vis.hlsl
// list_item): by the frame list's item, the tracer's item it is from 1 (0: the tracer holds none for it).
// A raster word (the list item from 1 and the triangle) taken to the tracer's item and triangle: false for a pixel no
// surface was drawn on, a list item past the map, or one the tracer holds no item for (never another item's).
[[nodiscard]] constexpr bool vis_list_lookup(VisSample sample, std::span<const std::uint32_t> list_map, std::uint32_t& item,
                                             std::uint32_t& primitive) noexcept {
    item = 0u;
    primitive = kVisNoPrimitive;
    if (sample.item == 0u || sample.item > list_map.size()) {
        return false;
    }
    const std::uint32_t mapped = list_map[sample.item - 1u];
    if (mapped == 0u) {
        return false;
    }
    item = mapped - 1u;
    primitive = sample.primitive;
    return true;
}

// What the tracer's primary visibility makes of a pixel the raster wrote (rt_primary_vis.hlsl).
enum class VisLookup : std::uint8_t {
    Named,       // the item and triangle the raster drew
    Undrawn,     // no surface drawn there (or the pixel outside the viewport)
    PastItems,   // an item the frame's table does not hold: refused, never another item's
    NoMesh,      // an item whose mesh the tracer cannot read (no arena): its pixel keeps the frame's own light
};
// `item_has_mesh`: by item, whether the tracer can read its triangles (item word 2 below kPassMeshArenas).
[[nodiscard]] VisLookup vis_lookup(VisSample sample, std::span<const std::uint8_t> item_has_mesh, std::uint32_t& item,
                                   std::uint32_t& primitive) noexcept;

// The exact hit on the triangle a pixel names (vis_resolve.hlsl): the camera ray o + t d met with the triangle's plane;
// the barycentrics b1, b2 of the hit (b0 = 1 - b1 - b2); and their derivatives across the screen in closed form, from
// the ray's own derivatives (`ddx`, `ddy`: the direction's change a pixel to the right and down), so the point's and the
// texture coordinates' gradients are exact where a quad's would be differences. The triangle's corners and its ray in
// one space (the eye's, the camera at the origin).
struct VisTriangle {
    float p[3][3]{};
    float uv[3][2]{};
};
struct VisRay {
    float origin[3]{};
    float direction[3]{};
    float ddx[3]{};
    float ddy[3]{};
};
struct VisResolved {
    float t = 0.0f;
    float b1 = 0.0f, b2 = 0.0f;
    float db_dx[2]{}, db_dy[2]{};  // (b1, b2) a pixel right and down
    float dpdx[3]{}, dpdy[3]{};    // the hit point a pixel right and down
    float uv[2]{}, duv_dx[2]{}, duv_dy[2]{};
    bool inside = false;  // the hit lies on the triangle (its barycentrics in [0, 1] within kVisInsideTolerance)
};
// A pixel's centre may land just past its triangle's edge (the raster's coverage is a sampling rule, the barycentrics
// a real number's): taken as the triangle's by up to this much of a barycentric.
inline constexpr float kVisInsideTolerance = 1.0e-3f;
// False (out cleared) for a ray parallel to the triangle's plane, a degenerate triangle, or a hit behind the origin.
bool vis_resolve(const VisTriangle& triangle, const VisRay& ray, VisResolved& out) noexcept;

// The motion a pixel's surface made since the frame before, in pixels (the target's x right, y down), from its clip
// position now and then (the same vertex through this frame's and the last's rows, or a posed mesh's two slots).
// False for a position behind the eye (w not above 0) either time: no motion is written.
bool vis_motion(const float now[4], const float before[4], std::uint32_t width, std::uint32_t height, float out[2]) noexcept;

}  // namespace galaxy::render::rt
