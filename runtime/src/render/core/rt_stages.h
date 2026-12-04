// SPDX-License-Identifier: GPL-3.0-only
// Each stage's ray tracing numbers: the pak's NebulaData/RtStages.tsv, cooked from crates/nebula-import/data/
// rt_stages.tsv (a mod's pack may lay rows of its own over it; nebula-import cook/rt_data.rs checks every cell).
// Tab-separated, '#' lines are notes, a header row names the columns (any case, '_' as ' '); an empty cell keeps the
// default:
//   stage          the stage's name as the game names it (any case)
//   sun            auto (the game's visible sun, else the key light), object (the game's sun alone), key (the key
//                  light alone), none (no sun traced: the scene keeps its own light), or three numbers: the
//                  direction toward the sun in the stage's world
//   sun gain       multiplies the key light's share (0 to 4)
//   sun size       the tangent of the sun disc's half angle (0 to 0.2)
//   ambient gain   multiplies the ambient's share (0 to 4)
//   sky gain       multiplies the sky dome as light (0 to 4)
//   exposure low, exposure high   the stage's exposure's limits, lux (the lamps' strength against the scene)
//   air            the extinction of the air that scatters light toward the eye, per unit (0 to 0.01; none: space)
//   water clear    green's 1/e way under water, units
//   shadow sets    keep: the light sets' own shadows stay drawn
#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace galaxy::render::core {

struct RtStage {
    enum class Sun : std::uint8_t { Auto = 0, Object = 1, Key = 2, None = 3, Fixed = 4 };
    Sun sun = Sun::Auto;
    float direction[3] = {0.0f, 1.0f, 0.0f};  // Fixed: toward the sun in the stage's world, unit length
    float sun_gain = 1.0f;
    float sun_size = 0.00698f;  // 0.4 degrees: a soft edge the filter keeps
    float ambient_gain = 1.0f;
    float sky_gain = 1.0f;
    float exposure_low = 40.0f;
    float exposure_high = 150.0f;
    float air = 0.0f;
    float water_clear = 1770.0f;
    bool shadow_sets_kept = false;
};
inline constexpr RtStage kRtStageDefaults{};

class RtStageTable {
public:
    // Replaces the rows with the text's; returns how many were read. A cell out of its range is held to it.
    std::size_t read(std::string_view text);
    // The stage's row, or null for a stage without one.
    [[nodiscard]] const RtStage* find(std::uint32_t hash) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return rows_.size(); }

private:
    std::unordered_map<std::uint32_t, RtStage> rows_;
};

// A stage's name as the rows are found by: FNV-1a over its letters in lower case, 32 bits; 0 for no name.
[[nodiscard]] std::uint32_t rt_stage_hash(std::string_view name) noexcept;

// The stage being played (rt/rt_stage.h note_rt_stage) and its row from the pak's table (set_rt_stage_table); the
// defaults where it has none.
[[nodiscard]] std::uint32_t rt_stage_now() noexcept;
[[nodiscard]] const RtStage& rt_stage_row(std::uint32_t hash) noexcept;

}  // namespace galaxy::render::core
