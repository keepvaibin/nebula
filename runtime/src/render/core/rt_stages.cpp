// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_stages.h"

#include "render/core/rt_particles.h"
#include "render/core/rt_sphere.h"

#include "galaxy/render/rt/rt_stage.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace galaxy::render::core {

namespace {

std::string trimmed_lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == '\r' ? ' ' : c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    const std::size_t first = out.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : out.substr(first);
}

std::vector<std::string_view> split(std::string_view line, char by) {
    std::vector<std::string_view> out;
    std::size_t start = 0u;
    for (;;) {
        const std::size_t at = line.find(by, start);
        out.push_back(line.substr(start, at == std::string_view::npos ? std::string_view::npos : at - start));
        if (at == std::string_view::npos) {
            return out;
        }
        start = at + 1u;
    }
}

// A cell's number; false where it is empty or holds none.
bool number(const std::string& cell, float& out) {
    if (cell.empty()) {
        return false;
    }
    char* end = nullptr;
    const float v = std::strtof(cell.c_str(), &end);
    if (end == cell.c_str() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

// The pak's table (set_rt_stage_table): written once before the renderer starts, read only after.
RtStageTable& table() {
    static RtStageTable rows;
    return rows;
}

RtEffectTable& effect_table() {
    static RtEffectTable rows;
    return rows;
}

std::atomic<std::uint32_t> g_stage{0u};

}  // namespace

namespace {
constexpr std::uint32_t kFnvPrime = 16777619u, kFnvPrimeInverse = 0x359C449Bu;  // kFnvPrime * kFnvPrimeInverse == 1 mod 2^32
static_assert(kFnvPrime * kFnvPrimeInverse == 1u);
constexpr std::uint8_t lower(char c) noexcept {
    return static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
}
}  // namespace

std::uint32_t rt_name_hash_on(std::uint32_t hash, std::string_view name) noexcept {
    for (const char c : name) {
        hash = (hash ^ lower(c)) * kFnvPrime;
    }
    return hash;
}

std::uint32_t rt_name_hash_before(std::uint32_t hash, std::string_view name) noexcept {
    for (auto c = name.rbegin(); c != name.rend(); ++c) {
        hash = (hash * kFnvPrimeInverse) ^ lower(*c);
    }
    return hash;
}

std::uint32_t rt_stage_hash(std::string_view name) noexcept {
    if (name.empty()) {
        return 0u;
    }
    std::uint32_t hash = 2166136261u;
    for (const char c : name) {
        hash = (hash ^ static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c)) * 16777619u;
    }
    return hash != 0u ? hash : 1u;
}

std::size_t RtStageTable::read(std::string_view text) {
    rows_.clear();
    std::vector<std::string> head;
    std::size_t start = 0u;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string_view line = text.substr(start, end - start);
        start = end + 1u;
        if (trimmed_lower(line).empty() || line.front() == '#') {
            continue;
        }
        std::vector<std::string> cells;
        for (const std::string_view cell : split(line, '\t')) {
            cells.push_back(trimmed_lower(cell));
        }
        if (head.empty()) {
            for (std::string& name : cells) {
                std::replace(name.begin(), name.end(), '_', ' ');
            }
            head = std::move(cells);
            continue;
        }
        const auto cell = [&](std::string_view name) -> std::string {
            for (std::size_t i = 0; i < head.size() && i < cells.size(); ++i) {
                if (head[i] == name) {
                    return cells[i];
                }
            }
            return {};
        };
        const std::string name = cell("stage");
        if (name.empty()) {
            continue;
        }
        RtStage stage{};
        const std::string sun = cell("sun");
        const std::vector<std::string_view> parts = split(sun, ' ');
        float d[3]{};
        bool direction = parts.size() == 3u;
        for (std::size_t i = 0; i < 3u && direction; ++i) {
            direction = number(std::string(parts[i]), d[i]);
        }
        const float length = direction ? std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) : 0.0f;
        if (direction && length > 1e-4f) {
            stage.sun = RtStage::Sun::Fixed;
            for (unsigned i = 0; i < 3u; ++i) {
                stage.direction[i] = d[i] / length;
            }
        } else if (sun == "object") {
            stage.sun = RtStage::Sun::Object;
        } else if (sun == "key") {
            stage.sun = RtStage::Sun::Key;
        } else if (sun == "none") {
            stage.sun = RtStage::Sun::None;
        }
        float v = 0.0f;
        if (number(cell("sun gain"), v)) stage.sun_gain = std::clamp(v, 0.0f, 4.0f);
        if (number(cell("sun size"), v)) stage.sun_size = std::clamp(v, 0.0f, 0.2f);
        if (number(cell("ambient gain"), v)) stage.ambient_gain = std::clamp(v, 0.0f, 4.0f);
        if (number(cell("sky gain"), v)) stage.sky_gain = std::clamp(v, 0.0f, 4.0f);
        if (number(cell("air"), v)) stage.air = std::clamp(v, 0.0f, 0.01f);
        const std::string air_colour = cell("air colour");
        const std::vector<std::string_view> colour_parts = split(air_colour, ' ');
        float c[3]{};
        bool coloured = colour_parts.size() == 3u;
        for (std::size_t i = 0; i < 3u && coloured; ++i) {
            coloured = number(std::string(colour_parts[i]), c[i]);
        }
        for (std::size_t i = 0; i < 3u && coloured; ++i) {
            stage.air_colour[i] = std::clamp(c[i], 0.0f, 1.0f);
        }
        if (number(cell("water clear"), v)) stage.water_clear = std::clamp(v, 1.0f, 100000.0f);
        if (number(cell("wave scale"), v)) stage.wave_scale = std::clamp(v, 0.01f, 1.0f);
        if (!water::water_kind_named(cell("water"), stage.water_kind)) {
            stage.water_kind = water::WaterKind::Sea;
        }
        stage.water_hue = water::water_optics(stage.water_kind).hue;
        if (number(cell("water hue"), v)) stage.water_hue = std::clamp(v, 0.0f, 1.0f);
        if (number(cell("sky hue"), v)) stage.sky_hue = std::clamp(v, 0.0f, 1.0f);
        stage.shadow_sets_kept = cell("shadow sets") == "keep";
        rows_[rt_stage_hash(name)] = stage;
    }
    return rows_.size();
}

std::uint32_t rt_effect_hash(std::string_view name) noexcept {
    std::string full = "effect/";
    full.append(name);
    return name.empty() ? 0u : rt_stage_hash(full);
}

std::size_t RtEffectTable::read(std::string_view text) {
    rows_.clear();
    std::vector<std::string> head;
    std::size_t start = 0u;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string_view line = text.substr(start, end - start);
        start = end + 1u;
        if (trimmed_lower(line).empty() || line.front() == '#') {
            continue;
        }
        std::vector<std::string> cells;
        for (const std::string_view cell : split(line, '\t')) {
            cells.push_back(trimmed_lower(cell));
        }
        if (head.empty()) {
            head = std::move(cells);
            continue;
        }
        std::string name, luminance, shape, owner, kind;
        for (std::size_t i = 0; i < head.size() && i < cells.size(); ++i) {
            if (head[i] == "effect") {
                name = cells[i];
            } else if (head[i] == "class") {
                kind = cells[i];
            } else if (head[i] == "luminance") {
                luminance = cells[i];
            } else if (head[i] == "shape") {
                shape = cells[i];
            } else if (head[i] == "owner") {
                owner = cells[i];
            }
        }
        float v = 0.0f;
        const bool lit = number(luminance, v) && v > 0.0f;
        const std::uint8_t drops = shape == "fizz" ? std::uint8_t{kRtSprayDrops} : 0u;
        const bool film = shape == "film";
        // Water in air: its sprite is lit as white water (rt_white_water_rows). A water row that is no bubble is water in
        // air too: left to the game's shade, a fountain's column was tinted blue twice. Only drops and spray ring the water.
        const bool falls = shape == "drop" || shape == "spray";
        const bool white = falls || (kind == "water" && (shape.empty() || shape == "flat" || shape == "veil"));
        const bool bubble = shape == "bubble" || shape == "fizz" || film;
        if (name.empty() || (!lit && !bubble && !white)) {
            rows_.erase(rt_effect_hash(name));  // a later row of none takes an earlier one's light away
            continue;
        }
        RtEffect& row = rows_[rt_effect_hash(name)];
        row.luminance = lit ? std::min(v, 100000.0f) : 0.0f;
        row.bubble = bubble;
        row.film = film;
        row.drops = drops;
        row.white = white;
        row.falls = falls;
        row.mist = shape == "spray" ? kRtMistSpray : shape == "veil" ? kRtMistVeil : std::uint8_t{0u};
        row.owned = !owner.empty();
        row.flame = kind == "fire or lava";
    }
    return rows_.size();
}

const RtEffect* RtEffectTable::find(std::uint32_t hash) const noexcept {
    const auto it = rows_.find(hash);
    return it != rows_.end() ? &it->second : nullptr;
}

const RtEffect* rt_effect_row(std::uint32_t hash) noexcept {
    return hash != 0u ? effect_table().find(hash) : nullptr;
}

const RtStage* RtStageTable::find(std::uint32_t hash) const noexcept {
    const auto it = rows_.find(hash);
    return it != rows_.end() ? &it->second : nullptr;
}

std::uint32_t rt_stage_now() noexcept {
    return g_stage.load(std::memory_order_relaxed);
}

const RtStage& rt_stage_row(std::uint32_t hash) noexcept {
    const RtStage* const row = hash != 0u ? table().find(hash) : nullptr;
    return row != nullptr ? *row : kRtStageDefaults;
}

}  // namespace galaxy::render::core

#if !defined(NEBULA_GPU_D3D11) && !defined(__ANDROID__)
namespace galaxy::render::rt {

void set_rt_stage_table(std::string_view text) {
    const std::size_t rows = core::table().read(text);
    std::fprintf(stderr, "[rt] the pak's stage table: %zu stage rows\n", rows);
}

void set_rt_effect_table(std::string_view text) {
    const std::size_t rows = core::effect_table().read(text);
    std::fprintf(stderr, "[rt] the pak's effect table: %zu effects give light\n", rows);
}

void note_rt_stage(const char* name) noexcept {
    core::g_stage.store(name != nullptr ? core::rt_stage_hash(name) : 0u, std::memory_order_relaxed);
}

namespace {
std::atomic<bool> g_start_hold{false};
}

bool rt_start_hold_active() noexcept {
    return g_start_hold.load(std::memory_order_acquire);
}

void note_rt_start_hold(bool holding) noexcept {
    g_start_hold.store(holding, std::memory_order_release);
}

std::uint32_t rt_pipelines_made() noexcept {
    return ::galaxy::render::g_rt_pipelines_made.load(std::memory_order_acquire);
}

namespace {
// One word: requested (bit 0), active (bit 1), the RtWait bits (8-15), the passes left (16-31).
std::atomic<std::uint32_t> g_readiness{0u};
}  // namespace

RtReadiness rt_readiness() noexcept {
    const std::uint32_t word = g_readiness.load(std::memory_order_acquire);
    return {(word & 1u) != 0u, (word & 2u) != 0u, (word >> 8u) & 0xFFu, word >> 16u};
}

void note_rt_readiness(const RtReadiness& r) noexcept {
    const std::uint32_t left = r.passes_left > 0xFFFFu ? 0xFFFFu : r.passes_left;
    g_readiness.store((r.requested ? 1u : 0u) | (r.active ? 2u : 0u) | ((r.waiting_for & 0xFFu) << 8u) | (left << 16u),
                      std::memory_order_release);
}

}  // namespace galaxy::render::rt
#endif
