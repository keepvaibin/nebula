// SPDX-License-Identifier: GPL-3.0-only
// A small scene for the back ends' tests (sky_post_d3d12_tests.cpp, sky_post_vk_tests.cpp): a floor, a box on it and a
// low wall, in the tables the tracer's registers name (rt/rt_bindings.hlsli), the picture of it a rasteriser would leave
// (depth, visibility, motion), found by looking along each pixel on the CPU, and what the same looks say of its light: which
// pixels the sun and a lamp reach. The programs' picture is held to those.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "galaxy/render/pbr/sky_post_gpu.h"

namespace pbr_tests {

// Four numbers a texel of the scene's light.
struct Light {
    std::uint32_t width = 0, height = 0;
    std::vector<float> texels;
    galaxy::pbr::float3 at(std::uint32_t x, std::uint32_t y) const {
        const float* t = texels.data() + (std::size_t{y} * width + x) * 4;
        return {t[0], t[1], t[2]};
    }
};
// What a back end gives back of a frame.
struct Shown {
    Light light;                         // the scene's, before the air
    std::vector<std::uint32_t> output;   // rgba8
    std::vector<float> about;            // the sky picture, four numbers a texel; Traced alone
    std::uint32_t faults = 0;            // what the API's own checks said
    std::string fault;                   // the first of them
};

struct GpuScene {
    static inline std::uint32_t width = 320, height = 180;  // of every picture; the checks are written for these
    static inline std::string folder;                       // of the importer's baked light (probes_golden.npro)
    static constexpr std::uint32_t kFloor = 0, kBox = 1, kWall = 2, kItems = 3;
    struct Triangle {
        std::uint32_t item, number;      // of its item
        galaxy::pbr::float3 a, b, c;     // in the stage
        galaxy::pbr::float3 n;
    };

    GpuScene();

    galaxy::pbr::Celestial record{};
    galaxy::pbr::StageSky sky_record{};
    std::optional<galaxy::pbr::StageLight> light;
    galaxy::pbr::CelestialState now;
    std::vector<std::uint32_t> sky_texels;
    std::vector<galaxy::pbr::PakMip> sky_mips;
    std::vector<galaxy::pbr::PakCell> star_cells;
    std::vector<galaxy::pbr::PakStar> stars;
    galaxy::pbr::SkyCube sky;
    std::vector<Triangle> triangles;
    std::optional<galaxy::pbr::IrradianceProbes> probes;

    // With `baked`, the light the importer's golden file has over the scene's places; `open` false: under no sky.
    galaxy::pbr::GpuStage stage(bool baked = false, bool open = true) const;
    // A frame's view: the camera `along` units to the right of its place.
    galaxy::pbr::GpuView view(float along, std::uint32_t number, std::uint64_t shot) const;
    // A torch behind the box.
    static galaxy::pbr::Lamp torch();
    // And fifteen more about the scene, for the passes' times.
    static std::vector<galaxy::pbr::Lamp> torches();

    // The tables for the registers b0, t1 and t21 to t29 (one buffer for all nine).
    std::vector<std::byte> frame_words() const;
    std::vector<std::byte> items() const;
    std::vector<std::byte> meshes(const galaxy::pbr::EnhancedView& view) const;
    std::vector<galaxy::pbr::GpuCaster> casters(const galaxy::pbr::EnhancedView& view) const;
    // The one texture (rgba8, of the picture's size), there on its left half alone; `cut_out`: the box is drawn by it, so
    // that half of each of its triangles is not there.
    std::vector<std::uint32_t> art() const;
    bool cut_out = false;

    struct Picture {
        std::vector<float> depth;
        std::vector<std::uint32_t> visibility;  // two a pixel
        std::vector<float> motion;              // two a pixel
        std::vector<std::uint32_t> interface_;  // rgba8: one white square at the top left
    };
    Picture picture(const galaxy::pbr::EnhancedView& view, const galaxy::pbr::EnhancedView& before) const;

    struct Met {
        const Triangle* triangle = nullptr;
        double t = 0.0;
        double at[3] = {};
    };
    Met look(const double (&from)[3], const double (&way)[3], const Triangle* but = nullptr) const;
    Met pixel(const galaxy::pbr::EnhancedView& view, float x, float y) const;
};

// Walks one list on a device and reads the pictures back; `forget` lets go of every image of the lists before.
using WalkGpu = std::function<Shown(const galaxy::pbr::GpuPlan& plan, const GpuScene& scene, const GpuScene::Picture& picture, const galaxy::pbr::EnhancedView& view)>;
// Every check a back end's picture has to pass; `save`: a folder for the pictures, or none.
void the_picture(const std::string& api, const WalkGpu& walk, const std::function<void()>& forget, const std::string& save);
// A list with one change of use left out is refused by the API's own checks, where they are on.
void the_planted_list(const std::string& api, const WalkGpu& walk, const std::function<void()>& forget, bool checks);

float half_value(std::uint16_t h);

}  // namespace pbr_tests
