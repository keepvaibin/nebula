// SPDX-License-Identifier: GPL-3.0-only
#include "gpu_scene.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string_view>

#include "galaxy/render/pbr/irradiance_probes.h"
#include "galaxy/render/pbr/surface_record.h"
#include "pbr_tests.h"

namespace pbr_tests {

using namespace galaxy::pbr;

namespace {

using Place = double[3];
constexpr std::uint32_t kCornersBytes = 12, kHeadBytes = 24, kRecordBytes = 64;
constexpr std::uint32_t kItemWords = 32;  // rt_frame.hlsli kItemBytes (rt_shader_rules_tests.cpp holds it to it)
constexpr float3 kTorchAt{-300.0f, 140.0f, -450.0f};
constexpr float kFloorGain = 0.6f;

void quad(std::vector<GpuScene::Triangle>& out, std::uint32_t item, float3 a, float3 b, float3 c, float3 d) {
    const auto number = static_cast<std::uint32_t>(std::count_if(out.begin(), out.end(), [item](const GpuScene::Triangle& t) { return t.item == item; }));
    const float3 n = normalize(cross(b - a, c - a));
    out.push_back({item, number, a, b, c, n});
    out.push_back({item, number + 1, a, c, d, n});
}

template <class T>
void put(std::vector<std::byte>& out, std::size_t at, const T& v) {
    out.resize(std::max(out.size(), at + sizeof v));
    std::memcpy(out.data() + at, &v, sizeof v);
}

float3 to_eye(const EnhancedView& v, float3 p) {
    const float3 off{static_cast<float>(p.x - v.eye[0]), static_cast<float>(p.y - v.eye[1]), static_cast<float>(p.z - v.eye[2])};
    return {dot(v.view[0], off), dot(v.view[1], off), dot(v.view[2], off)};
}

// A file an image viewer opens.
void save_picture(const std::string& path, std::uint32_t width, std::uint32_t height, const std::function<std::array<unsigned char, 3>(std::size_t)>& texel) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (std::size_t n = 0; n < std::size_t{width} * height; ++n) {
        const auto t = texel(n);
        out.write(reinterpret_cast<const char*>(t.data()), 3);
    }
}

}  // namespace

GpuScene::GpuScene() {
    record.body_count = 1;
    record.body[0] = {normalize(float3(0.5f, 0.6f, -0.25f)), 0.00465f, {90000.0f, 84000.0f, 76000.0f}, CelestialKind::Sun, kNoSkyMesh, {}};
    record.sky_rotation[0] = {0.0f, 0.0f, 1.0f, 0.0f};
    record.sky_rotation[1] = {0.0f, 1.0f, 0.0f, 0.0f};
    record.sky_rotation[2] = {-1.0f, 0.0f, 0.0f, 0.0f};
    record.sky_scale = 8000.0f;
    record.exposure_low = 200.0f;
    record.exposure_high = 40000.0f;
    record.phase_count = 1;
    record.phase[0] = {{0.5f, 0.25f, 0.25f}, 0.5f, 100.0f, 1000.0f, 1, 0};
    sky_record.sun = 0;
    std::string why;
    light = StageLight::resolve(record, sky_record, why);
    expect(light.has_value(), "the scene's light: " + why);
    now.load(record);

    for (std::uint32_t side = 8; side > 0; side /= 2) {
        sky_mips.push_back({sky_texels.size() * 4, side, side * side * 6 * 4});
        sky_texels.resize(sky_texels.size() + std::size_t{side} * side * 6, record_detail::shared_exponent({0.2f, 0.4f, 0.8f}));
    }
    star_cells.resize(std::size_t{6} * kSkyStarCells * kSkyStarCells);
    stars = {{{0.0f, 1.0f, 0.0f}, 1u}};
    sky.side = 8;
    sky.texels = sky_texels;
    sky.mips = sky_mips;
    sky.cells = star_cells;
    sky.stars = stars;

    quad(triangles, kFloor, {-3000.0f, 0.0f, 3000.0f}, {3000.0f, 0.0f, 3000.0f}, {3000.0f, 0.0f, -3000.0f}, {-3000.0f, 0.0f, -3000.0f});
    const float3 a{-100.0f, 0.0f, -800.0f}, b{100.0f, 260.0f, -600.0f};
    quad(triangles, kBox, {a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z});
    quad(triangles, kBox, {b.x, a.y, a.z}, {a.x, a.y, a.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z});
    quad(triangles, kBox, {b.x, a.y, b.z}, {b.x, a.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z});
    quad(triangles, kBox, {a.x, a.y, a.z}, {a.x, a.y, b.z}, {a.x, b.y, b.z}, {a.x, b.y, a.z});
    quad(triangles, kBox, {a.x, b.y, b.z}, {b.x, b.y, b.z}, {b.x, b.y, a.z}, {a.x, b.y, a.z});
    quad(triangles, kWall, {-900.0f, 0.0f, -1400.0f}, {900.0f, 0.0f, -1400.0f}, {900.0f, 420.0f, -1400.0f}, {-900.0f, 420.0f, -1400.0f});

    static const Bytes file = bytes_of(folder + "/probes_golden.npro");
    probes = IrradianceProbes::open(file.span(), why);
    expect(probes.has_value(), "the scene's baked light: " + why);
}

GpuStage GpuScene::stage(bool baked, bool open) const {
    GpuStage s;
    s.id = (baked ? 2u : 1u) + (open ? 0u : 2u);
    s.light = {&*light, &now, baked ? &*probes : nullptr, 0};
    s.sky = open ? &sky : nullptr;
    return s;
}

GpuView GpuScene::view(float along, std::uint32_t number, std::uint64_t shot) const {
    GpuView v;
    EnhancedView& e = v.eye;
    e.width = v.width = width, e.height = v.height = height;
    v.half_width = 0.8f, v.half_height = 0.45f;
    e.ray = eye_ray(width, height, v.half_width, v.half_height);
    e.depth = {0.0f, 4.0f, 0.0f, 1.0f};
    const float c = std::cos(0.16f), s = std::sin(0.16f);
    e.view[0] = {1.0f, 0.0f, 0.0f};
    e.view[1] = {0.0f, c, -s};
    e.view[2] = {0.0f, s, c};
    e.eye[0] = along, e.eye[1] = 330.0, e.eye[2] = 500.0;
    e.number = number;
    e.shot = shot;
    e.seconds = 1.0f / 60.0f;
    return v;
}

Lamp GpuScene::torch() {
    Lamp l;
    l.id = 7;
    l.centre = kTorchAt;
    l.radius = 8.0f;
    l.light = float3(1.0f, 0.6f, 0.3f) * 3.0e7f;
    l.reach = 1500.0f;
    return l;
}

std::vector<Lamp> GpuScene::torches() {
    std::vector<Lamp> out{torch()};
    for (std::uint32_t n = 1; n < 16; ++n) {
        Lamp l = torch();
        l.id = 7 + n;
        l.centre = {-900.0f + 120.0f * static_cast<float>(n), 60.0f + 20.0f * static_cast<float>(n % 4), -1100.0f + 260.0f * static_cast<float>(n % 5)};
        l.light = l.light * 0.1f;
        l.reach = 600.0f;
        out.push_back(l);
    }
    return out;
}

// The meshes' buffer: places, heads, indices, then the one matrix.
std::vector<std::byte> GpuScene::frame_words() const {
    std::vector<std::byte> out(2048);
    const auto corners = static_cast<std::uint32_t>(triangles.size() * 3);
    put(out, 48, uint4{kRecordBytes * kItems, 0, 0, 0});                                // g_at
    put(out, 160 + 32, uint4{corners * (kCornersBytes + kHeadBytes + 4), 0, 0, 0});     // g_mesh_at[2].x: the matrices
    return out;
}

std::vector<std::byte> GpuScene::items() const {
    std::vector<std::byte> out;
    const auto corners = static_cast<std::uint32_t>(triangles.size() * 3);
    for (std::uint32_t item = 0; item < kItems; ++item) {
        SurfaceNumbers s;
        s.gain = item == kBox ? float3{0.8f, 0.15f, 0.1f} : item == kWall ? float3{0.95f, 0.95f, 0.95f} : float3{kFloorGain, kFloorGain, kFloorGain};
        s.roughness = item == kWall ? 0.04f : 1.0f;
        s.metalness = item == kWall ? 1.0f : 0.0f;
        s.f0_from_art = item == kWall;
        put(out, std::size_t{item} * kRecordBytes, pack_surface(s));
        const auto first = static_cast<std::uint32_t>(std::find_if(triangles.begin(), triangles.end(), [item](const Triangle& t) { return t.item == item; }) - triangles.begin()) * 3;
        std::uint32_t w[kItemWords] = {};
        w[0] = item;
        w[1] = 1u | 4u | (cut_out && item == kBox ? 128u : 0u);  // lit, a surface of the scene; cut out by its map
        w[3] = corners * kCornersBytes;                          // the heads
        w[4] = corners * (kCornersBytes + kHeadBytes) + first * 4;
        w[5] = 4;
        w[8] = cut_out && item == kBox ? 0u : 0xFFFFFFFFu;      // its map, and the alpha from which it is there
        w[9] = std::bit_cast<std::uint32_t>(0.5f);
        w[18] = 1u << 31 | item;                                 // its record
        put(out, std::size_t{kItems} * kRecordBytes + std::size_t{item} * sizeof w, w);
    }
    return out;
}

std::vector<std::byte> GpuScene::meshes(const EnhancedView& v) const {
    std::vector<std::byte> out;
    const std::size_t corners = triangles.size() * 3;
    for (std::size_t n = 0; n < corners; ++n) {
        const Triangle& t = triangles[n / 3];
        put(out, n * kCornersBytes, n % 3 == 0 ? t.a : n % 3 == 1 ? t.b : t.c);
        struct {
            float3 n;
            std::uint32_t colour;
            float2 uv;
        } const head{t.n, 0xFFFFFFFFu, {n % 3 == 1 ? 1.0f : 0.0f, n % 3 == 2 ? 1.0f : 0.0f}};
        put(out, corners * kCornersBytes + n * kHeadBytes, head);
        put(out, corners * (kCornersBytes + kHeadBytes) + n * 4, static_cast<std::uint32_t>(n));
    }
    const std::size_t rows = corners * (kCornersBytes + kHeadBytes + 4);
    const float3 origin = to_eye(v, {0.0f, 0.0f, 0.0f});
    const float off[3] = {origin.x, origin.y, origin.z};
    for (std::size_t r = 0; r < 3; ++r) {
        put(out, rows + r * 16, float4{v.view[r].x, v.view[r].y, v.view[r].z, off[r]});
        put(out, rows + 48 + r * 16, float4{v.view[r].x, v.view[r].y, v.view[r].z, 0.0f});
    }
    return out;
}

std::vector<std::uint32_t> GpuScene::art() const {
    std::vector<std::uint32_t> out(std::size_t{width} * height);
    for (std::size_t n = 0; n < out.size(); ++n) {
        out[n] = n % width < width / 2 ? 0xFFFFFFFFu : 0x00FFFFFFu;
    }
    return out;
}

std::vector<GpuCaster> GpuScene::casters(const EnhancedView& v) const {
    std::vector<GpuCaster> out;
    for (std::uint32_t item = 0; item < kItems; ++item) {
        GpuCaster c;
        c.item = item;
        c.holes = cut_out && item == kBox;
        float3 least{1e9f, 1e9f, 1e9f}, most{-1e9f, -1e9f, -1e9f};
        for (const Triangle& t : triangles) {
            for (const float3 p : {t.a, t.b, t.c}) {
                if (t.item == item) {
                    least = {std::fmin(least.x, p.x), std::fmin(least.y, p.y), std::fmin(least.z, p.z)};
                    most = {std::fmax(most.x, p.x), std::fmax(most.y, p.y), std::fmax(most.z, p.z)};
                }
            }
            c.triangles += t.item == item ? 1u : 0u;
        }
        c.middle = to_eye(v, (least + most) * 0.5f);
        c.radius = 0.5f * std::sqrt(dot(most - least, most - least));
        out.push_back(c);
    }
    return out;
}

GpuScene::Met GpuScene::look(const double (&from)[3], const double (&way)[3], const Triangle* but) const {
    Met met;
    for (const Triangle& t : triangles) {
        const double a[3] = {t.a.x, t.a.y, t.a.z}, e1[3] = {double{t.b.x} - a[0], double{t.b.y} - a[1], double{t.b.z} - a[2]},
                     e2[3] = {double{t.c.x} - a[0], double{t.c.y} - a[1], double{t.c.z} - a[2]};
        const auto cross_of = [](const double* p, const double* q, double* o) {
            o[0] = p[1] * q[2] - p[2] * q[1], o[1] = p[2] * q[0] - p[0] * q[2], o[2] = p[0] * q[1] - p[1] * q[0];
        };
        const auto dot_of = [](const double* p, const double* q) { return p[0] * q[0] + p[1] * q[1] + p[2] * q[2]; };
        double p[3], q[3];
        cross_of(way, e2, p);
        const double det = dot_of(e1, p);
        if (&t == but || std::fabs(det) < 1e-12) {
            continue;
        }
        const double s[3] = {from[0] - a[0], from[1] - a[1], from[2] - a[2]};
        const double u = dot_of(s, p) / det;
        cross_of(s, e1, q);
        const double w = dot_of(way, q) / det, far_ = dot_of(e2, q) / det;
        if (u >= 0.0 && w >= 0.0 && u + w <= 1.0 && (!cut_out || t.item != kBox || u <= 0.5) && far_ > 1e-3 && (met.triangle == nullptr || far_ < met.t)) {
            met = {&t, far_, {from[0] + way[0] * far_, from[1] + way[1] * far_, from[2] + way[2] * far_}};
        }
    }
    return met;
}

GpuScene::Met GpuScene::pixel(const EnhancedView& v, float x, float y) const {
    const float3 r = pbr_ray(v.ray, {x, y});
    const float3 w = v.view[0] * r.x + v.view[1] * r.y + v.view[2] * r.z;
    return look(v.eye, {w.x, w.y, w.z});
}

GpuScene::Picture GpuScene::picture(const EnhancedView& v, const EnhancedView& before) const {
    Picture out;
    const std::size_t pixels = std::size_t{width} * height;
    out.depth.resize(pixels);
    out.visibility.resize(pixels * 2);
    out.motion.resize(pixels * 2);
    out.interface_.resize(pixels);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t n = std::size_t{y} * width + x;
            out.interface_[n] = x < 8 && y < 8 ? 0xFFFFFFFFu : 0u;
            const Met met = pixel(v, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
            if (met.triangle == nullptr) {
                continue;
            }
            out.depth[n] = static_cast<float>(4.0 / met.t);
            out.visibility[n * 2] = met.triangle->item + 1;
            out.visibility[n * 2 + 1] = met.triangle->number;
            const float2 was = pbr_pixel(before.ray, to_eye(before, {static_cast<float>(met.at[0]), static_cast<float>(met.at[1]), static_cast<float>(met.at[2])}));
            out.motion[n * 2] = static_cast<float>(x) + 0.5f - was.x;
            out.motion[n * 2 + 1] = static_cast<float>(y) + 0.5f - was.y;
        }
    }
    return out;
}

namespace {

float lum(float3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

// A run of frames of one shot: the camera goes a little to the right and stands for the last.
struct Run {
    EnhancedChoices choices;
    bool sun = true, torch = true, baked = false, cut_out = false;
    PictureMode mode = PictureMode::Enhanced;
    int cut = -1;                    // the frame of a cut
    std::uint32_t first = 0;         // its first frame's number
    int frames = 5;
    PostChoices post;                // the lens's effects among them
    // The frame's decals in its eye space (W4d), from its view; none where empty.
    std::function<std::vector<PbrDecal>(const EnhancedView&)> decals;
};
struct Ran {
    Shown shown;
    GpuPlan plan;
    EnhancedView view;
    std::uint32_t faults = 0;
    std::string fault;
};
Ran run(const Run& r, const WalkGpu& walk, const std::function<void()>& forget, const std::function<void(GpuPlan&)>& spoil = {}) {
    GpuScene scene;
    scene.cut_out = r.cut_out;
    if (!r.sun) {
        scene.record.body[0].illuminance = scene.record.body[0].illuminance * 1e-5f;
        std::string why;
        scene.light = StageLight::resolve(scene.record, scene.sky_record, why);
        scene.now.load(scene.record);
    }
    forget();
    SkyPostGpu gpu(r.choices);
    const std::vector<Lamp> lamps = r.torch ? std::vector<Lamp>{GpuScene::torch()} : std::vector<Lamp>{};
    Ran out;
    GpuView before = scene.view(0.0f, 0, 1);
    for (int k = 0; k < r.frames; ++k) {
        // A shot before a cut looks from elsewhere.
        const bool cut_away = k < r.cut;
        const float along = cut_away ? 700.0f : 6.0f * static_cast<float>(std::min(std::max(k - std::max(r.cut, 0), 0), 3));
        const GpuView v = scene.view(along, r.first + static_cast<std::uint32_t>(k), cut_away ? 1 : 2);
        const std::vector<PbrDecal> decals = r.decals ? r.decals(v.eye) : std::vector<PbrDecal>{};
        out.plan = gpu.plan(r.mode, v, scene.stage(r.baked, !r.baked), lamps, {}, r.post, decals);
        const std::string why = gpu_plan_fault(out.plan);
        expect(why.empty(), "the small scene's list: " + why);
        if (spoil) {
            spoil(out.plan);
        }
        out.shown = walk(out.plan, scene, scene.picture(v.eye, k == 0 ? v.eye : before.eye), v.eye);
        out.faults += out.shown.faults;
        if (out.fault.empty()) {
            out.fault = out.shown.fault;
        }
        out.view = v.eye;
        before = v;
    }
    return out;
}

// What a light adds to the floor, against the looks from the floor to it: by how much of the light of a face square to
// nothing but it, where every look about the pixel's place is open, and where none is.
struct Reached {
    int open = 0, shut = 0, wrong_open = 0, wrong_shut = 0;
    float least = 1e9f, most = 0.0f, dark = 0.0f;
    std::string where;                   // the first that are off: the pixel and its share
    std::string said() const {
        return std::to_string(open) + " places in the light, " + std::to_string(least) + " to " + std::to_string(most) + " of what falls on them (" + std::to_string(wrong_open) +
               " off), " + std::to_string(shut) + " in its shadow, " + std::to_string(dark) + " at most (" + std::to_string(wrong_shut) + " off)" + where;
    }
};
Reached reached(const GpuScene& scene, const Ran& with, const Ran& without, bool sun) {
    Reached out;
    const float4 falls_square = with.plan.enhanced.frame.sun_light;
    const float3 sun_light{falls_square.x, falls_square.y, falls_square.z};
    const float3 toward = scene.light->sun().toward, albedo = pbr_srgb_decode(float3(kFloorGain, kFloorGain, kFloorGain));
    for (std::uint32_t y = 0; y < GpuScene::height; y += 2) {
        for (std::uint32_t x = 0; x < GpuScene::width; x += 2) {
            const GpuScene::Met met = scene.pixel(with.view, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
            if (met.triangle == nullptr || met.triangle->item != GpuScene::kFloor || met.t > 2200.0) {
                continue;
            }
            int blocked = 0, asked = 0;
            float falls = 0.0f;
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dz = -1; dz <= 1; ++dz, ++asked) {
                    const double from[3] = {met.at[0] + dx * 22.0, 0.0, met.at[2] + dz * 22.0};
                    const double way[3] = {sun ? double{toward.x} : kTorchAt.x - from[0], sun ? double{toward.y} : kTorchAt.y - from[1], sun ? double{toward.z} : kTorchAt.z - from[2]};
                    const GpuScene::Met hit = scene.look(from, way, met.triangle);
                    blocked += hit.triangle != nullptr && hit.triangle->item != GpuScene::kFloor && (sun || hit.t < 1.0) ? 1 : 0;
                    if (dx == 0 && dz == 0) {
                        const double d2 = way[0] * way[0] + way[1] * way[1] + way[2] * way[2];
                        const float ndl = static_cast<float>(way[1] / std::sqrt(d2));
                        falls = sun ? ndl * lum(sun_light) : ndl * pbr_lamp_falls(with.plan.enhanced.lamps[0], static_cast<float>(d2)) * lum(GpuScene::torch().light);
                    }
                }
            }
            const float whole = falls * albedo.x / 3.1415927f;
            if ((blocked != 0 && blocked != asked) || whole < 0.5f) {
                continue;
            }
            const float added = lum(with.shown.light.at(x, y) - without.shown.light.at(x, y)) / whole;
            if (out.where.size() < 400 && (blocked == 0 ? added < 0.8f || added > 1.3f : added > 0.03f)) {
                out.where += " (" + std::to_string(x) + "," + std::to_string(y) + " " + std::to_string(added) + ")";
            }
            if (blocked == 0) {
                ++out.open;
                out.least = std::fmin(out.least, added), out.most = std::fmax(out.most, added);
                out.wrong_open += added < 0.8f || added > 1.3f ? 1 : 0;
            } else {
                ++out.shut;
                out.dark = std::fmax(out.dark, added);
                out.wrong_shut += added > 0.03f ? 1 : 0;
            }
        }
    }
    return out;
}

// The floor by the baked light alone, against the same words on the CPU with the file's reader: the most a place is off, as a
// share of what it should show. The light is gathered for every other pixel, so a place may have a neighbour's, which at
// this small size lies up to thirty units off. `moved`: the places are looked up so far along the floor (a planted fault).
struct Floor {
    int places = 0, off = 0;
    float most = 0.0f;
};
Floor baked_floor(const GpuScene& scene, const Ran& r, float moved) {
    Floor out;
    const PbrFrame& f = r.plan.enhanced.frame;
    PbrSurface s{};
    s.albedo = pbr_srgb_decode(float3(kFloorGain, kFloorGain, kFloorGain));
    s.f0 = s.albedo;
    s.roughness = 1.0f;
    s.ior = 1.5f;
    s.edge_tint = {1.0f, 1.0f, 1.0f};
    s.coat_ior = 1.5f;
    const ProbeWords words{scene.probes->bytes().data()};
    const float3 n{0.0f, 1.0f, 0.0f}, bodies{f.bodies.x, f.bodies.y, f.bodies.z};
    const auto view_of = [&](const GpuScene::Met& m) {
        return normalize(float3(static_cast<float>(r.view.eye[0] - m.at[0]), static_cast<float>(r.view.eye[1] - m.at[1]), static_cast<float>(r.view.eye[2] - m.at[2])));
    };
    for (std::uint32_t y = 2; y + 2 < GpuScene::height; y += 2) {
        for (std::uint32_t x = 2; x + 2 < GpuScene::width; x += 2) {
            const float cx = static_cast<float>(x) + 0.5f, cy = static_cast<float>(y) + 0.5f;
            const GpuScene::Met met = scene.pixel(r.view, cx, cy);
            // Away from the box and the wall, where the floor sees the whole sky.
            if (met.triangle == nullptr || met.triangle->item != GpuScene::kFloor || met.at[2] < -1100.0 || (std::fabs(met.at[0]) < 360.0 && met.at[2] < -340.0)) {
                continue;
            }
            const float3 view = view_of(met), way = n * (2.0f * dot(n, view)) - view, shown = r.shown.light.at(x, y);
            float apart = 1e9f;
            for (int k = 0; k < 9 && apart > 0.06f; ++k) {
                const int o = (k + 4) % 9;  // its own place first
                const GpuScene::Met beside = scene.pixel(r.view, cx + 1.5f * static_cast<float>(o % 3 - 1), cy + 1.5f * static_cast<float>(o / 3 - 1));
                if (beside.triangle == nullptr) {
                    continue;
                }
                const PbrProbeHeld held = pbr_probe_gather(words, scene.probes->field(), float3(static_cast<float>(beside.at[0]) + moved, 0.0f, static_cast<float>(beside.at[2])), n, view_of(beside));
                PbrAround a{};
                a.front = pbr_baked(held, n, f.sky.z, bodies);
                a.seen = a.mirror_open = a.coat_open = 1.0f;
                a.mirror_sees = pbr_baked(held, way, f.sky.z, bodies);
                const float3 should = pbr_enhanced_sum(s, pbr_look(s, dot(n, view), 0.0f, 1.0e6f), a);
                apart = std::fmin(apart, std::max({std::fabs(shown.x - should.x), std::fabs(shown.y - should.y), std::fabs(shown.z - should.z)}) / most_of(should));
            }
            ++out.places;
            out.off += apart > 0.06f ? 1 : 0;
            out.most = std::fmax(out.most, apart);
        }
    }
    return out;
}

// Where the wall shows the floor at a pixel: the floor's own place in the picture and its light there. False: it shows
// something else, or the place lies toward the picture's edge or behind the eye.
bool mirrored_floor(const GpuScene& scene, const Ran& r, float x, float y, float2& at, float& light) {
    const GpuScene::Met met = scene.pixel(r.view, x, y);
    if (met.triangle == nullptr || met.triangle->item != GpuScene::kWall) {
        return false;
    }
    const GpuScene::Met seen = scene.look(met.at, {met.at[0] - r.view.eye[0], met.at[1] - r.view.eye[1], r.view.eye[2] - met.at[2]}, met.triangle);
    if (seen.triangle == nullptr || seen.triangle->item != GpuScene::kFloor) {
        return false;
    }
    const float3 eye = to_eye(r.view, {static_cast<float>(seen.at[0]), static_cast<float>(seen.at[1]), static_cast<float>(seen.at[2])});
    at = pbr_pixel(r.view.ray, eye);
    if (eye.z > -50.0f || at.x < 24.0f || at.y < 24.0f || at.x > GpuScene::width - 24.0f || at.y > GpuScene::height - 24.0f) {
        return false;
    }
    light = lum(r.shown.light.at(static_cast<std::uint32_t>(at.x), static_cast<std::uint32_t>(at.y)));
    return true;
}

// ---- A print pressed into the floor (W4d, surface_decal_core.hlsli): its box in the stage, about `centre` on the floor,
// across the stage's x and along its -z, as the eye's space of a view gives it to the programs.
constexpr float kPrintAcross = 70.0f, kPrintAlong = 90.0f, kPrintReach = 12.0f;
PbrDecal floor_print(const EnhancedView& v, float3 centre, float4 look) {
    const auto eye_way = [&v](float3 a) { return float3(dot(v.view[0], a), dot(v.view[1], a), dot(v.view[2], a)); };
    const float3 c = eye_way(float3(centre.x - static_cast<float>(v.eye[0]), centre.y - static_cast<float>(v.eye[1]), centre.z - static_cast<float>(v.eye[2])));
    const auto row = [&](float3 axis, float half) {
        const float3 a = eye_way(axis);
        return float4(a.x / half, a.y / half, a.z / half, -dot(a, c) / half);
    };
    PbrDecal d;
    d.to_box[0] = row({1.0f, 0.0f, 0.0f}, kPrintAcross);
    d.to_box[1] = row({0.0f, 0.0f, -1.0f}, kPrintAlong);
    d.to_box[2] = row({0.0f, 1.0f, 0.0f}, kPrintReach);
    d.look = look;
    return d;
}
// Where a floor place lies in the print: its floor (deep and level), its walls, or well outside its box.
enum class InPrint { None, Floor, Wall, Outside };
InPrint in_print(const GpuScene::Met& met, float3 centre) {
    if (met.triangle == nullptr || met.triangle->item != GpuScene::kFloor) {
        return InPrint::None;
    }
    const float2 q{static_cast<float>(met.at[0] - centre.x) / kPrintAcross, -static_cast<float>(met.at[2] - centre.z) / kPrintAlong};
    if (std::fabs(q.x) > 1.8f || std::fabs(q.y) > 1.8f) {
        return InPrint::Outside;
    }
    const float depth = pbr_decal_print(q), step = 0.02f;
    const float slope = std::fabs(pbr_decal_print(float2(q.x + step, q.y)) - pbr_decal_print(float2(q.x - step, q.y))) +
                        std::fabs(pbr_decal_print(float2(q.x, q.y + step)) - pbr_decal_print(float2(q.x, q.y - step)));
    return depth > 0.999f && slope < 1e-4f ? InPrint::Floor : depth > 0.15f && depth < 0.85f ? InPrint::Wall : InPrint::None;
}
float lit_apart(float3 a, float3 b) { return std::fabs(lum(a) - lum(b)) / std::max(lum(b), 1e-3f); }

float most_apart(const Light& a, const Light& b) {
    float most = 0.0f;
    for (std::size_t n = 0; n < a.texels.size() && n < b.texels.size(); ++n) {
        const float off = std::fabs(a.texels[n] - b.texels[n]) / std::fmax(std::fabs(a.texels[n]) + std::fabs(b.texels[n]), 0.1f);
        most = off >= most ? off : std::isfinite(off) ? most : 1e9f;
    }
    return most;
}

}  // namespace

void the_picture(const std::string& api, const WalkGpu& walk, const std::function<void()>& forget, const std::string& save) {
    const GpuScene scene;
    const auto keep = [&](const std::string& name, const Ran& r) {
        if (save.empty()) {
            return;
        }
        save_picture(save + "/" + api + "-" + name + ".ppm", GpuScene::width, GpuScene::height, [&](std::size_t n) {
            const std::uint32_t t = r.shown.output[n];
            return std::array<unsigned char, 3>{static_cast<unsigned char>(t), static_cast<unsigned char>(t >> 8), static_cast<unsigned char>(t >> 16)};
        });
    };
    const auto sound = [&](const std::string& name, const Ran& r) {
        expect(r.faults == 0, api + ", " + name + ": the API has nothing to say: " + std::to_string(r.faults) + ", first: " + r.fault);
        const Light& l = r.shown.light;
        expect(l.texels.size() == std::size_t{GpuScene::width} * GpuScene::height * 4 && std::all_of(l.texels.begin(), l.texels.end(), [](float v) { return std::isfinite(v); }),
               api + ", " + name + ": every texel of the light is a number");
        expect(r.shown.output.size() == std::size_t{GpuScene::width} * GpuScene::height && (r.shown.output[3 * GpuScene::width + 3] & 0xFFFFFFu) == 0xFFFFFFu,
               api + ", " + name + ": the interface lies over the picture");
        double mean = 0.0;
        for (const std::uint32_t t : r.shown.output) {
            mean += (t & 255) + (t >> 8 & 255) + (t >> 16 & 255);
        }
        mean /= static_cast<double>(std::max<std::size_t>(r.shown.output.size(), 1)) * 3.0;
        expect(mean > 30.0 && mean < 225.0, api + ", " + name + ": the display's picture is neither dark nor white: " + std::to_string(mean));
        keep(name, r);
    };

    for (const bool whole : {false, true}) {
        const std::string name = whole ? "phone" : "desktop";
        Run r;
        r.choices = whole ? EnhancedChoices::phone() : EnhancedChoices::desktop();
        const Ran all = run(r, walk, forget);
        sound(name, all);
        r.torch = false;
        const Ran no_torch = run(r, walk, forget);
        r.sun = false;
        const Ran no_light = run(r, walk, forget);

        // The sun and the torch reach what a look reaches.
        const Reached sun = reached(scene, no_torch, no_light, true), torch = reached(scene, all, no_torch, false);
        expect(sun.open > 1000 && sun.shut > 60 && sun.wrong_open * 100 <= sun.open && sun.wrong_shut * 50 <= sun.shut, api + ", " + name + ", the sun: " + sun.said());
        expect(torch.open > 1000 && torch.shut > 60 && torch.wrong_open * 100 <= torch.open && torch.wrong_shut * 50 <= torch.shut, api + ", " + name + ", the torch: " + torch.said());
        std::printf("%s, %s: the sun: %s; the torch: %s\n", api.c_str(), name.c_str(), sun.said().c_str(), torch.said().c_str());

        // A box cut out by its map lets the light through where the map is clear.
        r.cut_out = r.torch = r.sun = true;
        GpuScene open_box;
        open_box.cut_out = true;
        const Ran lit = run(r, walk, forget);
        sound(name + "-cut-out", lit);
        r.torch = false;
        const Ran by_sun = run(r, walk, forget);
        r.sun = false;
        const Ran dark = run(r, walk, forget);
        for (const bool of_sun : {true, false}) {
            const Reached right = of_sun ? reached(open_box, by_sun, dark, true) : reached(open_box, lit, by_sun, false);
            const Reached planted = of_sun ? reached(scene, by_sun, dark, true) : reached(scene, lit, by_sun, false);
            const std::string by = api + ", " + name + (of_sun ? ", the sun" : ", the torch") + " past a box cut out by its map: ";
            expect(right.open > 1000 && right.shut > 20 && right.wrong_open * 100 <= right.open && right.wrong_shut * 50 <= right.shut, by + right.said());
            expect(planted.wrong_shut * 50 > planted.shut, by + "planted: a whole box's shadow is not what is there: " + planted.said());
            std::printf("%s%d lit, %d off, %d in its shadow, %d off; planted, against a whole box: %d of %d off\n", by.c_str(), right.open, right.wrong_open, right.shut, right.wrong_shut,
                        planted.wrong_shut, planted.shut);
        }
        r.cut_out = r.sun = false;

        // A print pressed into the floor, put on before any light (W4d): its colour, roughness and normal change the
        // floor's light inside it and nowhere well outside it, each by its own part of the look; a print of no strength
        // changes nothing.
        {
            Run p;
            p.choices = r.choices;
            p.torch = false;
            const GpuScene::Met at = scene.pixel(scene.view(18.0f, 3, 2).eye, 200.5f, 150.5f);
            expect(at.triangle != nullptr && at.triangle->item == GpuScene::kFloor, api + ", " + name + ": the print lies on the floor");
            const float3 centre{static_cast<float>(at.at[0]), 0.0f, static_cast<float>(at.at[2])};
            const auto with = [&](float4 look) {
                p.decals = [centre, look](const EnhancedView& v) { return std::vector<PbrDecal>{floor_print(v, centre, look)}; };
                return run(p, walk, forget);
            };
            p.decals = {};
            const Ran bare = run(p, walk, forget);
            // The look the game gives a footprint (Game/Render/SurfaceDecal.hpp), one with its normal alone, one with its
            // roughness alone.
            const Ran full = with({0.3f, -0.35f, 3.0f, 1.0f});
            const Ran leaning = with({0.0f, 0.0f, 6.0f, 1.0f});
            const Ran smoother = with({0.0f, -0.6f, 0.0f, 1.0f});
            const Ran none = with({0.3f, -0.35f, 3.0f, 0.0f});
            sound(name + "-print", full);
            struct Mean {
                double sum = 0.0;
                int n = 0;
                float most = 0.0f;
                void add(float v) { sum += v, ++n, most = std::fmax(most, v); }
                float mean() const { return n > 0 ? static_cast<float>(sum / n) : 0.0f; }
            };
            Mean full_in, full_out, lean_wall, lean_floor, smooth_floor;
            for (std::uint32_t y = 0; y < GpuScene::height; ++y) {
                for (std::uint32_t x = 0; x < GpuScene::width; ++x) {
                    const InPrint where = in_print(scene.pixel(full.view, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f), centre);
                    const float3 was = bare.shown.light.at(x, y);
                    if (where == InPrint::Floor || where == InPrint::Wall) {
                        full_in.add(lit_apart(full.shown.light.at(x, y), was));
                    }
                    if (where == InPrint::Outside) {
                        full_out.add(lit_apart(full.shown.light.at(x, y), was));
                    }
                    if (where == InPrint::Wall) {
                        lean_wall.add(lit_apart(leaning.shown.light.at(x, y), was));
                    }
                    if (where == InPrint::Floor) {
                        lean_floor.add(lit_apart(leaning.shown.light.at(x, y), was));
                        smooth_floor.add(lit_apart(smoother.shown.light.at(x, y), was));
                    }
                }
            }
            const float none_apart = most_apart(none.shown.light, bare.shown.light);
            const std::string by = api + ", " + name + ", a print: ";
            expect(full.faults == 0 && leaning.faults == 0 && smoother.faults == 0, by + "the API has nothing to say: " + full.fault + leaning.fault + smoother.fault);
            expect(full_in.n > 200 && full_in.mean() > 0.1f, by + "the print changes the floor's light inside it: " + std::to_string(full_in.mean()) + " over " + std::to_string(full_in.n));
            expect(full_out.n > 2000 && full_out.most < 0.01f, by + "and not well outside it: " + std::to_string(full_out.most) + " over " + std::to_string(full_out.n));
            expect(lean_wall.n > 50 && lean_wall.mean() > 0.03f && lean_wall.mean() > 4.0f * lean_floor.mean(),
                   by + "its normal tilts the light on its walls, not on its level floor: " + std::to_string(lean_wall.mean()) + " against " + std::to_string(lean_floor.mean()));
            expect(smooth_floor.n > 100 && smooth_floor.mean() > 0.004f, by + "its roughness changes the floor's mirror of the sun and the sky: " + std::to_string(smooth_floor.mean()));
            expect(none_apart == 0.0f, by + "a print of no strength changes nothing: " + std::to_string(none_apart));
            std::printf("%s, %s, a print: %.4f inside (%d), %.5f at most outside (%d); its normal: %.4f on the walls (%d), %.5f on the floor (%d); its roughness: %.4f (%d)\n",
                        api.c_str(), name.c_str(), full_in.mean(), full_in.n, full_out.most, full_out.n, lean_wall.mean(), lean_wall.n, lean_floor.mean(), lean_floor.n,
                        smooth_floor.mean(), smooth_floor.n);
        }

        // The baked light is the file's.
        r.baked = true;
        const Ran baked = run(r, walk, forget);
        expect(baked.faults == 0, api + ", " + name + ", the baked light: the API has nothing to say: " + baked.fault);
        const Floor floor = baked_floor(scene, baked, 0.0f), planted = baked_floor(scene, baked, 140.0f);
        expect(floor.places > 2000 && floor.off * 100 <= floor.places, api + ", " + name + ": the baked light on the floor is the file's: " + std::to_string(floor.off) + " of " +
                                                                           std::to_string(floor.places) + " off, " + std::to_string(floor.most) + " at most");
        expect(planted.off * 4 > planted.places, api + ", " + name + ": planted: the light of half a spacing beside it is seen: " + std::to_string(planted.off));
        std::printf("%s, %s: the baked light: %d places, %d off, %.4f at most; planted, half a spacing beside: %d off\n", api.c_str(), name.c_str(), floor.places, floor.off, floor.most,
                    planted.off);

        // The sky is the cube's, and the mirror shows the floor the look meets.
        const float3 in_sky = scene.sky.at({0.0f, 0.0f, -1.0f}, 0) * all.plan.enhanced.frame.sky.x;
        int skies = 0, skies_off = 0, mirrors = 0, mirrors_off = 0;
        for (std::uint32_t y = 0; y < GpuScene::height; ++y) {
            for (std::uint32_t x = 8; x < GpuScene::width; ++x) {
                const GpuScene::Met met = scene.pixel(all.view, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
                const float3 shown = all.shown.light.at(x, y);
                if (met.triangle == nullptr) {
                    ++skies;
                    skies_off += near(shown, in_sky, 0.02f * most_of(in_sky)) ? 0 : 1;
                } else if (met.triangle->item == GpuScene::kWall && !whole) {
                    float2 at;
                    float there = 0.0f;
                    if (!mirrored_floor(scene, all, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, at, there)) {
                        continue;
                    }
                    // Of one light about the place it shows, and about itself: the mirrors' picture is of half the size.
                    bool even = true;
                    for (const auto& [ox, oy] : std::initializer_list<std::pair<float, float>>{{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}}) {
                        const GpuScene::Met beside = scene.pixel(all.view, at.x + ox * 6.0f, at.y + oy * 4.0f);
                        even = even && beside.triangle != nullptr && beside.triangle->item == GpuScene::kFloor &&
                               near(lum(all.shown.light.at(static_cast<std::uint32_t>(at.x + ox * 6.0f), static_cast<std::uint32_t>(at.y + oy * 4.0f))), there, 0.1f * there);
                        float2 other;
                        float light = 0.0f;
                        even = even && mirrored_floor(scene, all, static_cast<float>(x) + 0.5f + ox * 3.0f, static_cast<float>(y) + 0.5f + oy * 3.0f, other, light) && near(light, there, 0.1f * there);
                    }
                    if (even) {
                        ++mirrors;
                        mirrors_off += near(lum(shown) / there, 0.9f, 0.15f) ? 0 : 1;
                    }
                }
            }
        }
        expect(skies > 1000 && skies_off == 0, api + ", " + name + ": the sky is the cube's: " + std::to_string(skies_off) + " of " + std::to_string(skies) + " off");
        if (!whole) {
            expect(mirrors > 100 && mirrors_off == 0, api + ": the mirror shows the floor: " + std::to_string(mirrors_off) + " of " + std::to_string(mirrors) + " off");
        }
        std::printf("%s, %s: %d places of sky, %d off; %d of the mirror, %d off\n", api.c_str(), name.c_str(), skies, skies_off, mirrors, mirrors_off);
    }

    // A cut: the first picture of a shot is the one a fresh start gives.
    Run fresh;
    fresh.first = 4, fresh.frames = 1;
    Run cut;
    cut.frames = 5, cut.cut = 4;
    const Ran a = run(fresh, walk, forget), b = run(cut, walk, forget);
    const auto history = [](GpuPlan& p) {
        const auto flag = [](std::byte* at) {
            std::uint32_t flags;
            std::memcpy(&flags, at + offsetof(PbrFrame, flags), 4);
            flags |= kPbrHistory;
            std::memcpy(at + offsetof(PbrFrame, flags), &flags, 4);
        };
        for (const GpuPass& pass : p.passes) {
            for (const GpuBind& bind : pass.binds) {
                if (bind.use == GpuUse::Constants && bind.bytes == sizeof(PbrFrame)) {
                    flag(p.constants.data() + bind.at);
                }
            }
        }
        flag(p.frame_bytes.data());
    };
    const Ran c = run(cut, walk, forget, history);
    const float apart = most_apart(a.shown.light, b.shown.light), kept = most_apart(a.shown.light, c.shown.light);
    expect(apart < 0.002f, api + ": a shot's first picture is a fresh start's: " + std::to_string(apart));
    expect(kept > 0.02f, api + ": planted: a cut that keeps the frame before is seen: " + std::to_string(kept));

    // The traced picture's sky about the eye, and the same last steps.
    Run traced;
    traced.mode = PictureMode::Traced;
    const Ran t = run(traced, walk, forget);
    sound("traced", t);
    const float3 cube = scene.sky.at({0.0f, 0.0f, -1.0f}, 0);
    std::size_t off = 0;
    for (std::size_t n = 0; n + 3 < t.shown.about.size(); n += 4) {
        const float3 v{t.shown.about[n], t.shown.about[n + 1], t.shown.about[n + 2]};
        off += near(v.x * cube.z, v.z * cube.x, 0.01f * v.z * cube.z) && v.z > 0.0f ? 0 : 1;
    }
    const auto about = std::find_if(t.plan.targets.begin(), t.plan.targets.end(), [](const GpuTarget& g) { return g.image == GpuImage::SkyPicture; });
    expect(about != t.plan.targets.end() && t.shown.about.size() == std::size_t{about->width} * about->height * 4 && off * 500 < t.shown.about.size() / 4,
           api + ": the sky about the eye is the cube's on its six faces: " + std::to_string(off) + " texels off");
    std::printf("%s: a cut's first picture is %.5f from a fresh start's; planted, the frame before kept: %.3f\n", api.c_str(), apart, kept);

    // The lens on the device, each pass against the same frame without it (hdr_post_tests.cpp holds their arithmetic).
    const auto channels = [](const Ran& r) {
        double red = 0.0, green = 0.0, edges = 0.0, all = 0.0;
        for (std::uint32_t y = 16; y < GpuScene::height; ++y) {  // below the interface's square
            for (std::uint32_t x = 0; x < GpuScene::width; ++x) {
                const std::uint32_t t = r.shown.output[std::size_t{y} * GpuScene::width + x];
                red += t & 255, green += t >> 8 & 255, all += (t & 255) + (t >> 8 & 255) + (t >> 16 & 255);
                if (x + 1 < GpuScene::width) {
                    const std::uint32_t u = r.shown.output[std::size_t{y} * GpuScene::width + x + 1];
                    // Past the two codes the display's blue noise moves a pixel by.
                    edges += std::fmax(std::fabs(static_cast<double>(t >> 8 & 255) - static_cast<double>(u >> 8 & 255)) - 2.0, 0.0);
                }
            }
        }
        return std::array<double, 4>{red, green, edges, all / (3.0 * GpuScene::width * (GpuScene::height - 16))};
    };
    Run plain;
    plain.frames = 2;
    const Ran p0 = run(plain, walk, forget);
    Run graded = plain, focused = plain, filled = plain;
    graded.post.lens.grade_tint = float3(1.0f, 0.4f, 0.4f) / pbr_luminance({1.0f, 0.4f, 0.4f});
    graded.post.lens.grade_share = 1.0f;
    focused.post.lens.focus_near = 1.0f, focused.post.lens.focus_far = 2.0f, focused.post.lens.focus_most = 0.06f;
    filled.post.lens.field_count = 1, filled.post.lens.field_inside = 1;
    filled.post.lens.shapes[0].rows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
    filled.post.lens.shapes[0].rows[1] = {0.0f, 1.0f, 0.0f, 0.0f};
    filled.post.lens.shapes[0].rows[2] = {0.0f, 0.0f, 1.0f, 0.0f};
    filled.post.lens.shapes[0].size = {1e9f, 0.0f, 1.0f, static_cast<float>(kLensSphere)};  // the sky's far place too
    // A beam whose cylinder holds the eye and all it sees (its axis through the eye along x): every face in it takes its red.
    Run beamed = plain;
    beamed.post.lens.beam_count = 1;
    beamed.post.lens.beams[0].rows[0] = {0.0f, 1.0f, 0.0f, 0.0f};
    beamed.post.lens.beams[0].rows[1] = {1.0f, 0.0f, 0.0f, 1e6f};
    beamed.post.lens.beams[0].rows[2] = {0.0f, 0.0f, 1.0f, 0.0f};
    beamed.post.lens.beams[0].size = {1e6f, 1e6f, 2e6f, 1.0f};
    // Its light is given at the stage's low white (as the field's glow): the day stage's eye takes a white far above it.
    beamed.post.lens.beams[0].light = {200.0f, 0.0f, 0.0f, kLensBeamAir};
    const Ran g = run(graded, walk, forget), f = run(focused, walk, forget), l = run(filled, walk, forget), bm = run(beamed, walk, forget);
    sound("lens graded", g), sound("lens focused", f), sound("lens beamed", bm);
    expect(l.faults == 0, api + ", lens filled: the API has nothing to say: " + std::to_string(l.faults) + ", first: " + l.fault);
    const auto c0 = channels(p0), cg = channels(g), cf = channels(f), cl = channels(l), cb = channels(bm);
    expect(cb[0] / cb[1] > 1.3 * (c0[0] / c0[1]), api + ": the lens's beam lights what stands in it: red over green " + std::to_string(cb[0] / cb[1]) + " of " +
                                                       std::to_string(c0[0] / c0[1]));
    expect(cg[0] / cg[1] > 1.3 * (c0[0] / c0[1]), api + ": the lens's grade reddens the picture: " + std::to_string(cg[0] / cg[1]) + " of " + std::to_string(c0[0] / c0[1]));
    expect(cf[2] < 0.75 * c0[2], api + ": the lens's focus softens the picture's edges: " + std::to_string(cf[2]) + " of " + std::to_string(c0[2]));
    expect(cl[3] < 1.0, api + ": the lens's field fills what its volume holds: a mean of " + std::to_string(cl[3]));
    std::printf("%s: the lens: red over green %.3f (plain %.3f); edges %.0f (plain %.0f); filled, a mean code of %.3f; in a beam red over green %.3f\n", api.c_str(), cg[0] / cg[1],
                c0[0] / c0[1], cf[2], c0[2], cl[3], cb[0] / cb[1]);
}

void the_planted_list(const std::string& api, const WalkGpu& walk, const std::function<void()>& forget, bool checks) {
    Run r;
    r.frames = 2;
    const Ran spoiled = run(r, walk, forget, [](GpuPlan& p) {
        // The light's pass reads the sun's shadow as it was written.
        for (GpuPass& pass : p.passes) {
            if (pass.part == GpuPart::Light) {
                std::erase_if(pass.changes, [](const GpuChange& c) { return c.image == GpuImage::SunSeen; });
            }
        }
    });
    expect(!checks || spoiled.faults > 0, api + ": planted: an image read before it is ready to be is refused by the API's checks");
    std::printf("%s: planted, a change of use left out: %u faults, the first: %s\n", api.c_str(), spoiled.faults, spoiled.fault.substr(0, 160).c_str());
    forget();
}

float half_value(std::uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e == 0 ? std::ldexp(static_cast<float>(m), -24) : e == 31 ? (m == 0 ? HUGE_VALF : NAN) : std::ldexp(static_cast<float>(m + 1024), e - 25);
    return (h & 0x8000) != 0 ? -v : v;
}

}  // namespace pbr_tests
