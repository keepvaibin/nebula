// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Step 3's engine on the render thread (FRAME-MODEL 2.11, R3.2d): a material form's block from its registered rows
// (CBLK, with what the game knew at registration) and CROW, with the values over them that the list carries: the
// instance's (a material written since its load, kept here by the list it took them in), the ambient pair in effect at
// the draw and the record's own (a draw's edits). Each row takes the value of the source its CROW entry names, the
// record's own first, then the instance's or the ambient pair, else the registered row. Between two steps a row moves
// only when its source took another value: a coordinate's matrix as a matrix (tex_matrix_at), the others component by
// component, as the walk moved whole blocks before. No GPU, no Windows: material_block_tests.cpp.

#include "galaxy/render/texture_sampler.h"

#include <nebula_frame_list.h>
#include <nebula_model.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace galaxy::render {
void tex_matrix_at(const float* a, const float* b, bool spatial, float t, float* out) noexcept;
[[nodiscard]] bool tex_matrix_spatial(const float* a, const float* b) noexcept;
}

namespace galaxy::render::core {

// A source by what CROW names it: NEBULA_SOURCE_* and its index.
[[nodiscard]] constexpr std::uint64_t source_key(std::uint32_t source, std::uint32_t index) noexcept {
    return std::uint64_t{source} << 32u | index;
}

// One value an instance holds: one row, or a coordinate matrix's three.
struct SourceValue {
    std::uint64_t key = 0u;
    std::uint32_t rows = 0u;
    float value[3][4] = {};
};

// An instance's values as they stand from list `serial` on.
struct InstanceValues {
    std::uint32_t serial = 0u;
    std::vector<SourceValue> values;  // by key

    [[nodiscard]] const SourceValue* find(std::uint64_t key) const noexcept {
        const auto at = std::lower_bound(values.begin(), values.end(), key,
                                         [](const SourceValue& v, std::uint64_t k) { return v.key < k; });
        return at != values.end() && at->key == key ? &*at : nullptr;
    }
    void write(std::uint64_t key, std::uint32_t rows, const float (*value)[4]) {
        rows = std::min<std::uint32_t>(rows, 3u);
        auto at = std::lower_bound(values.begin(), values.end(), key, [](const SourceValue& v, std::uint64_t k) { return v.key < k; });
        if (at == values.end() || at->key != key) {
            at = values.insert(at, SourceValue{});
            at->key = key;
        }
        at->rows = rows;
        std::memset(at->value, 0, sizeof(at->value));
        std::memcpy(at->value, value, std::size_t{rows} * sizeof(float[4]));
    }
};

// What a record's rows take over its form's registered block.
struct BlockValues {
    const InstanceValues* instance = nullptr;
    const float (*ambient)[4] = nullptr;  // the pair in effect: two rows
    const NebulaFrameSource* sources = nullptr;  // the record's own
    std::uint32_t source_count = 0u;
    const float (*source_values)[4] = nullptr;  // the list's
    std::uint32_t source_value_count = 0u;
};

// The row CROW entry `s` takes from `v`, or null when it keeps its registered row.
[[nodiscard]] inline const float* block_value(const NebulaModelRowSource& s, const BlockValues& v) noexcept {
    if (s.source == NEBULA_SOURCE_NONE || s.source == NEBULA_SOURCE_WARP) {
        return nullptr;  // fixed at the cook
    }
    const std::uint32_t part = s.rows == 3u ? std::min<std::uint32_t>(s.part, 2u) : 0u;
    for (std::uint32_t i = 0; i < v.source_count; ++i) {
        const NebulaFrameSource& own = v.sources[i];
        if (own.source == s.source && own.index == s.index && part < own.rows && own.value + part < v.source_value_count) {
            return v.source_values[own.value + part];
        }
    }
    if (s.source == NEBULA_SOURCE_AMBIENT) {
        return v.ambient != nullptr ? v.ambient[s.index & 1u] : nullptr;
    }
    if (v.instance != nullptr) {
        const SourceValue* value = v.instance->find(source_key(s.source, s.index));
        if (value != nullptr && part < value->rows) {
            return value->value[part];
        }
    }
    return nullptr;
}

// The colours of a draw on a part the game holds switched off (the Observatory's, before its light is back), over the traced picture: grey
// steel for the game's dim hue, as the part's traced faces are (rt_material.hlsli kItemOffHue, here in the display's encoding), by `off` of 1.
inline void slate_rows(const NebulaModelRowSource* sources, std::uint32_t count, float off, float (*rows)[4]) noexcept {
    if (sources == nullptr || !(off > 0.0f)) {
        return;
    }
    constexpr float kHue[3] = {0.94f, 1.0f, 1.15f};
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t source = sources[k].source;
        if (source != NEBULA_SOURCE_REGISTER && source != NEBULA_SOURCE_CONSTANT && source != NEBULA_SOURCE_MATERIAL_COLOR) {
            continue;
        }
        const float grey = 0.2126f * rows[k][0] + 0.7152f * rows[k][1] + 0.0722f * rows[k][2];
        for (unsigned c = 0; c < 3u; ++c) {
            rows[k][c] += (grey * kHue[c] - rows[k][c]) * std::min(off, 1.0f);
        }
    }
}

// `count` rows: the registered `base` (vertex rows, then pixel rows) with `v`'s values where `sources` names them.
// A billboard's rows (R3.7): each row CROW marks NEBULA_SOURCE_EYE_ON_BILLBOARD turned by `view` (eye from world, three
// rows of four) as the game turned it by the step's view before R3.7: a row of the coordinate's matrix times the view's
// rotation, and the view's translation too where the game marked the coordinate a position (NEBULA_SOURCE_EYE_POSITION).
// A coordinate the draw gives its own matrix (`own`, the record's sources) is that matrix as given, never turned.
inline void turn_eye_rows(const NebulaModelRowSource* sources, std::uint32_t count, const float (*view)[4], float (*rows)[4],
                          const NebulaFrameSource* own = nullptr, std::uint32_t own_count = 0u) noexcept {
    if (sources == nullptr) {
        return;
    }
    for (std::uint32_t k = 0; k < count; ++k) {
        if ((sources[k].flags & NEBULA_SOURCE_EYE_ON_BILLBOARD) == 0u) {
            continue;
        }
        bool given = false;
        for (std::uint32_t i = 0; i < own_count && !given; ++i) {
            given = own[i].source == NEBULA_SOURCE_COORD && own[i].index == sources[k].index;
        }
        if (given) {
            continue;
        }
        float* out = rows[k];
        const float a0 = out[0], a1 = out[1], a2 = out[2];
        for (unsigned c = 0; c < 3u; ++c) {
            out[c] = a0 * view[0][c] + a1 * view[1][c] + a2 * view[2][c];
        }
        if ((sources[k].flags & NEBULA_SOURCE_EYE_POSITION) != 0u) {
            out[3] += a0 * view[0][3] + a1 * view[1][3] + a2 * view[2][3];
        }
    }
}

// A record's anchored fog (NEBULA_SOURCE_FOG_ANCHOR: x, y, z, strength), or null.
[[nodiscard]] inline const float* fog_anchor(const NebulaFrameSource* own, std::uint32_t own_count, const float (*values)[4],
                                             std::uint32_t value_count) noexcept {
    for (std::uint32_t i = 0; i < own_count; ++i) {
        if (own[i].source == NEBULA_SOURCE_FOG_ANCHOR && own[i].rows != 0u && own[i].value < value_count) {
            return values[own[i].value];
        }
    }
    return nullptr;
}

// R5.6 (P-239's fog part): the start and end of each NEBULA_SOURCE_FOG row from the anchor's depth in `view` (eye from
// world, three rows of four), by MR::calcFogStartEnd's rule (ModelUtil.cpp) in the same order of operations, so a picture
// of the step's view has the step's values to the bit.
inline void resolve_fog_rows(const NebulaModelRowSource* sources, std::uint32_t count, const float (*view)[4],
                             const float anchor[4], float (*rows)[4]) noexcept {
    if (sources == nullptr) {
        return;
    }
    const float x = anchor[0], y = anchor[1], z = anchor[2], strength = anchor[3];
    const float depth = -((view[2][0] * x + view[2][2] * z) + (view[2][1] * y + view[2][3]));
    float start = 100.0f, end = 100000.0f;
    if (strength == 0.0f) {
        start = depth;
    } else {
        end = 100.0f + ((depth - 100.0f) / strength);
        if (end > 100000.0f) {
            end = 100000.0f;
            start = depth - (100000.0f - depth) * (strength / (1.0f - strength));
        }
    }
    for (std::uint32_t k = 0; k < count; ++k) {
        if (sources[k].source == NEBULA_SOURCE_FOG) {
            rows[k][0] = start;
            rows[k][1] = end;
        }
    }
}

inline void build_block(const float (*base)[4], const NebulaModelRowSource* sources, std::uint32_t count, const BlockValues& v,
                        float (*out)[4]) noexcept {
    for (std::uint32_t r = 0; r < count; ++r) {
        const float* value = sources != nullptr ? block_value(sources[r], v) : nullptr;
        std::memcpy(out[r], value != nullptr ? value : base[r], sizeof(float[4]));
    }
}

// `now`'s rows at `t` from `before`'s: a row the same in both stays as it is; the others as the walk moves a whole
// block: a coordinate matrix (its first row in `coord_rows`) by tex_matrix_at, the rest component by component where
// both are finite.
inline void mix_block(const float (*before)[4], const float (*now)[4], std::uint32_t count, const std::uint32_t* coord_rows,
                      std::uint32_t coord_row_count, float t, float (*out)[4]) noexcept {
    for (std::uint32_t r = 0; r < count; ++r) {
        if (std::memcmp(before[r], now[r], sizeof(float[4])) == 0) {
            std::memcpy(out[r], now[r], sizeof(float[4]));
            continue;
        }
        for (unsigned c = 0; c < 4u; ++c) {
            const float a = before[r][c], b = now[r][c];
            out[r][c] = std::isfinite(a) && std::isfinite(b) ? a + (b - a) * t : b;
        }
    }
    for (std::uint32_t i = 0; i < coord_row_count; ++i) {
        const std::uint32_t row = coord_rows[i];
        if (row + 3u > count || std::memcmp(before[row], now[row], 3u * sizeof(float[4])) == 0) {
            continue;
        }
        const float* ma = before[row];
        const float* mb = now[row];
        tex_matrix_at(ma, mb, tex_matrix_spatial(ma, mb), t, out[row]);
    }
}

// The instances' values by the list that wrote them (render thread). A list's sources are taken as it arrives, in
// order, whether or not it is walked; a walk between two lists reads each instance as it stood at each.
class MaterialInstances {
public:
    // `list`, number `serial`: its sources written, and the instances it names kept. Instances no list named for
    // NEBULA_INSTANCE_FORGET_LISTS lists go; their ids are added to `forgotten`.
    void arrive(const NebulaFrameList& list, std::uint32_t serial, std::vector<std::uint32_t>& forgotten) {
        for (std::uint32_t c = 0; c < list.constants_count; ++c) {
            const std::uint32_t id = list.constants[c].instance;
            if (list.constants[c].rows == nullptr && list.constants[c].slot != NEBULA_NONE32 && id != NEBULA_NONE32) {
                instances_[id].named = serial;
            }
        }
        for (std::uint32_t s = 0; s < list.source_count; ++s) {
            const NebulaFrameSource& source = list.sources[s];
            if (source.value + source.rows > list.source_value_count || source.rows == 0u) {
                continue;
            }
            Instance& instance = instances_[source.instance];
            instance.named = serial;
            InstanceValues* newest = instance.versions.empty() ? nullptr : instance.versions.back().get();
            if ((source.flags & NEBULA_FRAME_SOURCE_FIRST) != 0u) {
                if (newest != nullptr && newest->serial == serial) {
                    newest->values.clear();
                } else {
                    newest = push(source.instance, instance, serial, nullptr);
                }
            } else if (newest == nullptr || newest->serial != serial) {
                newest = push(source.instance, instance, serial, newest);
            }
            newest->write(source_key(source.source, source.index), source.rows, list.source_values + source.value);
        }
        if (serial >= sweep_at_) {
            sweep_at_ = serial + 64u;
            for (auto it = instances_.begin(); it != instances_.end();) {
                if (serial - it->second.named > NEBULA_INSTANCE_FORGET_LISTS) {
                    forgotten.push_back(it->first);
                    it = instances_.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }

    // Values older than what list `oldest` reads go (the oldest list a walk can still read).
    void keep_from(std::uint32_t oldest) {
        for (std::size_t i = 0; i < several_.size();) {
            const auto found = instances_.find(several_[i]);
            if (found == instances_.end()) {
                several_[i] = several_.back();
                several_.pop_back();
                continue;
            }
            auto& versions = found->second.versions;
            std::size_t keep = 0u;  // the newest version at or before `oldest`
            while (keep + 1u < versions.size() && versions[keep + 1u]->serial <= oldest) {
                ++keep;
            }
            versions.erase(versions.begin(), versions.begin() + static_cast<std::ptrdiff_t>(keep));
            if (versions.size() <= 1u) {
                found->second.listed = false;
                several_[i] = several_.back();
                several_.pop_back();
            } else {
                ++i;
            }
        }
    }

    // Instance `id` as it stood at list `serial`, or null: none known, or none written by then.
    [[nodiscard]] const InstanceValues* at(std::uint32_t id, std::uint32_t serial) const {
        const auto found = instances_.find(id);
        if (found == instances_.end()) {
            return nullptr;
        }
        const auto& versions = found->second.versions;
        for (std::size_t i = versions.size(); i != 0u; --i) {
            if (versions[i - 1u]->serial <= serial) {
                return versions[i - 1u].get();
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::size_t count() const noexcept { return instances_.size(); }
    void clear() noexcept {
        instances_.clear();
        several_.clear();
    }

private:
    struct Instance {
        std::vector<std::unique_ptr<InstanceValues>> versions;  // oldest first
        std::uint32_t named = 0u;
        bool listed = false;  // in several_
    };
    InstanceValues* push(std::uint32_t id, Instance& instance, std::uint32_t serial, const InstanceValues* from) {
        auto next = std::make_unique<InstanceValues>();
        next->serial = serial;
        if (from != nullptr) {
            next->values = from->values;
        }
        instance.versions.push_back(std::move(next));
        if (instance.versions.size() > 1u && !instance.listed) {
            instance.listed = true;
            several_.push_back(id);
        }
        return instance.versions.back().get();
    }

    std::unordered_map<std::uint32_t, Instance> instances_;
    std::vector<std::uint32_t> several_;  // instances holding more than one version
    std::uint32_t sweep_at_ = 0u;
};

// What a draw of the look reads of a map whose levels the cook made (texture_store.h's generated_mips; most of the game's
// textures have one level on the disc, so the game's own sampler for them reads the first only). Original keeps to the
// first level, as the console's draws did. Enhanced and Ray Traced read a tiling picture (repeating or mirrored along
// both axes, filtered linear: ground, walls, water) between its levels, anisotropic as the settings ask, so what is far
// off does not shimmer. A picture held at an edge is placed by its coordinates (eyes, toon ramps, highlights, decals):
// it and a point-sampled one stay as the game asks. Levels the game authored are sampled in every look.
inline constexpr float kMadeLevelsMaxLod = 16.0f;  // past any texture's last level, which the view holds the read to
constexpr void take_made_levels(TextureSampler& mode, bool generated_mips, bool native_look) noexcept {
    if (!generated_mips) {
        return;
    }
    if (!native_look) {
        mode.min_lod = 0.0f;
        mode.max_lod = 0.0f;
    } else if (mode.wrap_s != TexWrap::Clamp && mode.wrap_t != TexWrap::Clamp && mode.min_linear && mode.mag_linear) {
        mode.mip = 2u;
        mode.min_lod = 0.0f;
        mode.max_lod = kMadeLevelsMaxLod;
    }
}
// A game map's own level bias as a look takes it. The console sharpened some maps with a negative bias (-1 to -2) for its
// 480-line picture; at a modern resolution that samples finer than a pixel's footprint, and the map shimmers as the camera
// moves. The original look keeps the game's bias; the enhanced and the traced looks take none below 0 (rt_glue.cpp
// rt_map_bias and rt_common.hlsli rt_map_bias do the same for the tracer's reads). But a map whose levels are the
// picture (`painted`: levels_are_the_picture) keeps it: it is read at the level the game showed, the frame's lines added
// (SamplerFrameBias::lines), so there it sharpens nothing but says which picture shows.
[[nodiscard]] constexpr float game_lod_bias(float bias, bool native_look, bool painted) noexcept {
    return native_look && !painted && bias < 0.0f ? 0.0f : bias;
}
// Whether a map's levels, drawn by hand, are the picture its draw shows. On a sky (`sky_only`: TextureTable::sky_only) in
// every look: Melty Molten's two suns (vrsandwichsun), read 2.2 levels coarser, lost their clouds. A picture of lava while the
// game's own draws are the picture: at a bias of 0 the lava of Melty Molten and Freezeflame was its last levels' flat
// yellow in the Enhanced look. Ray tracing (`traced`) shows lava by a picture of its own (rt_thick_lava.hlsli), and its
// draws read the game's as they did. No other draw's: water's waves have such levels too, and their look stands as it is.
template <class Handle>
[[nodiscard]] constexpr bool levels_are_the_picture(const Handle& handle, bool sky_only, bool traced) noexcept {
    return (handle.lod_arbitrary || handle.authored_levels) && (sky_only || (handle.lava && !traced));
}
// A renderer's sampler generation with the look in its lowest bits: samplers made for one look are stale in the others.
[[nodiscard]] constexpr std::uint32_t sampler_generation_in(std::uint32_t generation, bool native_look, bool traced) noexcept {
    return generation << 2u | (traced ? 2u : 0u) | (native_look ? 1u : 0u);
}

}  // namespace galaxy::render::core
