// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What a benchmark run measures, step by step (benchmark.cpp runs it): the stage list, read from the built-in one or a
// benchmark.tsv, and the steps made of it. Kept apart from the run so it is tested on its own (benchmark_tests.cpp).

#include "galaxy/render/galaxy_select.h"

#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace galaxy::bench {

// Stage, scenario, kind and measured seconds per window. Kinds: stage, measured at the player's settings; grand6, the
// same with the Observatory's six Grand Stars, so all its domes are built; probe, the stage the probe measures each
// configuration on (right after that stage's own window, else after the last); again, the first stage measured once
// more at the end for the heat check. In this order: the Comet Observatory whole (the hub), Gusty Garden (open
// planets), Beach Bowl (water), Dusty Dune (sand and particles), Buoy Base (water, far view), Freezeflame (ice and
// lava), Battlerock (the most objects; the probe's), Honeyhive (foliage) last. The probe's row is measured only by a run
// that asks for the probe (plan_steps).
inline constexpr const char* kBuiltInStages =
    "AstroGalaxy\t1\tgrand6\t13\n"
    "CosmosGardenGalaxy\t1\tstage\t13\n"
    "HeavenlyBeachGalaxy\t1\tstage\t13\n"
    "SandClockGalaxy\t1\tstage\t13\n"
    "OceanFloaterLandGalaxy\t1\tstage\t13\n"
    "IceVolcanoGalaxy\t1\tstage\t13\n"
    "BattleShipGalaxy\t1\tstage\t13\n"
    "HoneyBeeKingdomGalaxy\t1\tstage\t12\n"
    "BattleShipGalaxy\t1\tprobe\t3\n";
// The stages of the built-in list, each measured once at the player's settings.
inline constexpr unsigned kBuiltInStageCount = 8u;

struct Stage {
    std::string id;
    std::uint32_t scenario = 1u;
    bool grand = false;
    std::uint32_t seconds = 15u;  // each window's measured time
};

[[nodiscard]] inline bool same_scene(const Stage& a, const Stage& b) {
    return a.id == b.id && a.scenario == b.scenario && a.grand == b.grand;
}

// What a list names: the stages in order; the probe's stage (`probe`, empty where the list has no probe row); whether
// the first stage is measured again at the end.
struct StageList {
    std::vector<Stage> stages;
    Stage probe;
    bool again = false;
    [[nodiscard]] bool has_probe() const noexcept { return !probe.id.empty(); }
    // At least one stage to measure: anything less is no list.
    [[nodiscard]] bool usable() const noexcept { return !stages.empty(); }
};

// The rows. Those naming no stage the galaxy select knows, and those not written as a row is, are left out. A list without
// a probe row is whole: its run measures no probe.
[[nodiscard]] inline StageList parse_stages(const std::string& text) {
    const auto known = [](const std::string& id, std::uint32_t scenario) {
        for (const render::GalaxyStage& stage : render::kGalaxyStages) {
            if (id == stage.id) return scenario >= 1u && scenario <= stage.stars;
        }
        return false;
    };
    StageList list;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        Stage s;
        std::string kind;
        if (!(row >> s.id >> s.scenario >> kind >> s.seconds) || !known(s.id, s.scenario) || s.seconds < 1u || s.seconds > 120u) {
            continue;
        }
        if (kind == "probe") {
            list.probe = s;
        } else if (kind == "again") {
            list.again = true;
        } else if (kind == "stage" || kind == "grand6") {
            s.grand = kind == "grand6";
            list.stages.push_back(s);
        }
    }
    return list;
}

// A run's list: the built-in one, or the file beside game.pak where the run takes it (Options::stage_file) and it names at
// least one stage. `file` is that file's text, none where there is no file.
struct ChosenList {
    StageList list;
    bool from_file = false;
    bool file_refused = false;  // the run takes the file, and no row of it names a stage
};
[[nodiscard]] inline ChosenList choose_stages(bool takes_file, const std::optional<std::string>& file) {
    ChosenList chosen;
    if (takes_file && file) {
        if (StageList own = parse_stages(*file); own.usable()) {
            chosen.list = std::move(own);
            chosen.from_file = true;
            return chosen;
        }
        chosen.file_refused = true;
    }
    chosen.list = parse_stages(kBuiltInStages);
    return chosen;
}

// A step: a stage at the player's settings, one probe configuration, or the first stage again for the heat check.
enum class Kind { Scene, Probe, Thermal };
// A probe configuration: the optional passes off at a height, or one pass on alone.
enum class ProbeCase : unsigned { Small, Large, Ao, Msaa, Smaa, Bloom, Enhanced, Count };

struct Item {
    Kind kind = Kind::Scene;
    Stage stage;
    ProbeCase probe = ProbeCase::Small;
};

// The steps: each stage at the player's settings in the list's order; with `probes` and a probe row, the probe right after
// the first measuring of the stage it measures on (no travel: only the settings change), else after the last; the first
// stage again at the end where the list asks for it. A stage listed twice is measured twice, the probe once.
[[nodiscard]] inline std::vector<Item> plan_steps(const StageList& list, bool probes) {
    std::vector<Item> items;
    if (!list.usable()) return items;
    bool owed = probes && list.has_probe();
    const auto add_probe = [&] {
        for (unsigned p = 0; p < static_cast<unsigned>(ProbeCase::Count); ++p) {
            items.push_back({Kind::Probe, list.probe, static_cast<ProbeCase>(p)});
        }
        owed = false;
    };
    for (const Stage& s : list.stages) {
        items.push_back({Kind::Scene, s, ProbeCase::Small});
        if (owed && same_scene(s, list.probe)) add_probe();
    }
    if (owed) add_probe();
    if (list.again) items.push_back({Kind::Thermal, list.stages.front(), ProbeCase::Small});
    return items;
}

}  // namespace galaxy::bench
