// SPDX-License-Identifier: GPL-3.0-only
// A stage's baked light (`NPRO`, version 1): the file the importer makes of each stage (crates/nebula-import/src/cook/
// probe_bake.rs has the layout and what is in it), opened where it lies. A shader loads from the same bytes, uploaded as one
// buffer with nothing changed, by runtime/shaders/pbr/irradiance_probes.hlsli; the C++ here is that text.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "galaxy/render/pbr/shader_words.h"

namespace galaxy::pbr {

#include "../../../../shaders/pbr/irradiance_probes.hlsli"

// The file's words, for the shader's text.
struct ProbeWords {
    const std::byte* bytes = nullptr;
    uint word(uint at) const {
        uint v;
        std::memcpy(&v, bytes + std::size_t{at} * 4, sizeof v);
        return v;
    }
    uint4 four(uint at) const { return {word(at), word(at + 1), word(at + 2), word(at + 3)}; }
};

class IrradianceProbes {
public:
    static constexpr std::size_t kHeadBytes = 160, kRecordBytes = 32, kDepthBytes = 128;
    // The most a stage's file takes on a computer, and on a phone or a tablet (probe_bake.rs DESKTOP, MOBILE).
    static constexpr std::size_t kDesktopMost = 10u << 20, kMobileMost = 5u << 20;
    // The folder of the stages' files in the store, each by its stage's name.
    static constexpr std::string_view kFolder = "NebulaData/Probes";

    // Opens a file. Every count, place and number in it is held to what the importer writes: one cut short, changed or made
    // by hand is refused whole, with why. `bytes` starts at a multiple of sixteen and outlives what comes back.
    static std::optional<IrradianceProbes> open(std::span<const std::byte> bytes, std::string& why);

    std::string_view stage() const { return stage_; }
    // What is uploaded: the whole file, as one raw buffer.
    std::span<const std::byte> bytes() const { return bytes_; }
    const PbrProbeField& field() const { return field_; }
    std::uint32_t probes() const { return probes_; }

    // The light of a face at `at` that looks along `n`, seen along `view`.
    PbrProbeLight light(float3 at, float3 n, float3 view) const { return pbr_probe_light(ProbeWords{bytes_.data()}, field_, at, n, view); }

private:
    std::span<const std::byte> bytes_;
    std::string_view stage_;
    PbrProbeField field_{};
    std::uint32_t probes_ = 0;
};

}  // namespace galaxy::pbr
