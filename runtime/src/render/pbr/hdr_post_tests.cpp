// SPDX-License-Identifier: GPL-3.0-only
// The picture's last steps (galaxy/render/pbr/hdr_post.h), each with the fault that must be refused:
//   exposure    settles in its time and within the stage's range, at once at a cut, whatever one hot pixel does
//   flare       stands where the stage's sun stands (V-02), spreads a share of its light and no more
//   V-09        a standard and an HDR10 display show one picture to mid grey through the whole chain
//   V-10        a pixel of fire does not flash the halo: the first halving weighs it down
//   sharpening  never leaves what its five pixels hold
//   interface   its white is paper white on every display
//   steps       a slow ramp has no bands
//   plan        the passes, their sizes and their order; nothing in it says which renderer made the light
//   lens        the game's screen effects from the light and the depth, no copy of the frame (hdr_lens.hlsli):
//               focus   sharp before the focus, the far light spread and kept, the circle smooth in the depth (no 8-bit Z)
//               sweep   along the way to the centre, an even picture even, nothing nearer than its depth swept
//               haze    nothing before the board moves, the flow has no source, frost at the edges alone
//               grade   the comet's light at each pixel's own luminance, a highlight kept (no SDR overlay)
//               field   the game's volumes to the pixel (no half-size mask), the glow by the distance to the edge
#include "pbr_tests.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <optional>
#include <limits>
#include <string_view>
#include <utility>

#include "galaxy/render/pbr/hdr_post.h"

using namespace galaxy::pbr;

namespace pbr_tests {
namespace {

// What a display shows over its paper white for the signal it is sent; `curve`: a fault in its PQ curve.
float3 shown_of(const PostFrame& f, float3 c, double curve = 1.0) {
    return f.signal == 1u ? hdr10_display(c, f.paper, curve) : f.signal == 2u ? c * (80.0f / f.paper) : pbr_srgb_decode(c);
}

// A stage with one sun at a place.
StageLight stage_light(float3 toward) {
    Celestial c;
    c.body[0].toward = toward;
    c.body[0].angular_radius = 0.0046f;
    c.body[0].illuminance = {314.0f, 300.0f, 280.0f};
    c.body_count = 1;
    c.exposure_low = 60.0f;
    c.exposure_high = 400.0f;
    c.sky_rotation[0] = {1, 0, 0, 0}, c.sky_rotation[1] = {0, 1, 0, 0}, c.sky_rotation[2] = {0, 0, 1, 0};
    StageSky sky;
    sky.sun = 0;
    sky.air_low = sky.air_high = {1.0f, 1.0f, 1.0f};
    std::string why;
    const std::optional<StageLight> light = StageLight::resolve(c, sky, why);
    expect(light.has_value(), "a stage's light: " + why);
    return light.value_or(StageLight{});
}
// A camera turned by `yaw` about the stage's up.
PostView view_of(std::uint32_t width, std::uint32_t height, float yaw) {
    PostView v;
    v.width = v.scene_width = width;
    v.height = v.scene_height = height;
    v.seconds = 1.0f / 60.0f;
    v.shot = 1;
    v.half_height = 0.5f;
    v.half_width = 0.5f * static_cast<float>(width) / static_cast<float>(height);
    v.view[0] = {std::cos(yaw), 0.0f, std::sin(yaw)};
    v.view[1] = {0.0f, 1.0f, 0.0f};
    v.view[2] = {-std::sin(yaw), 0.0f, std::cos(yaw)};
    return v;
}
const Display kStandard{DisplaySignal::Srgb, 100.0f, 100.0f};

struct Random {
    std::uint32_t state;
    float next() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f;
    }
};

void the_exposure() {
    const StageLight light = stage_light({0.0f, 1.0f, 0.0f});
    PostFrame f = post_frame(view_of(64, 64, 0.0f), light, 60.0f, 400.0f, kStandard, {});
    const auto grey = [](float nits) { return std::vector<float3>(64 * 64, float3(nits, nits, nits) / 100.0f); };
    // Mid grey under a light whose white is 200 cd/m2: the picture's exposure is a half.
    const PostEye eye = eye_settle({}, f, post_meter(grey(36.0f), f), 0.0f);
    expect(near(eye.white, 200.0f, 8.0f) && near(eye.exposure, 0.5f, 0.02f) && eye.shot == 1, "the eye takes the light of a first frame at once");
    expect(near(eye_settle({}, f, post_meter(grey(5000.0f), f), 0.0f).white, 400.0f, 0.01f) && near(eye_settle({}, f, post_meter(grey(0.1f), f), 0.0f).white, 60.0f, 0.01f),
           "within the stage's range");
    // To a scene about three times as dark, and back.
    const auto after = [&](PostEye from, float nits, float seconds, int rate) {
        PostFrame g = f;
        g.seconds = 1.0f / static_cast<float>(rate);
        const float mean = post_meter(grey(nits), g);
        for (int n = 0; n < static_cast<int>(seconds * static_cast<float>(rate) + 0.5f); ++n) {
            from = eye_settle(from, g, mean, 0.0f);
        }
        return from.white;
    };
    const float low = eye_settle({}, f, post_meter(grey(12.6f), f), 0.0f).white;
    const auto gone = [](float white, float from, float to) { return std::log2(white / from) / std::log2(to / from); };
    const PostEye at_low{low, 100.0f / low, 0.0f, 1};
    const float up = gone(after(eye, 12.6f, kEyeBrightens, 60), eye.white, low), down = gone(after(at_low, 36.0f, kEyeDims, 60), low, eye.white);
    expect(near(up, 0.9f, 0.005f) && near(down, 0.9f, 0.005f), "nine tenths of the way in 1.5 s to the dark and 0.7 s to the bright");
    expect(near(after(eye, 12.6f, 0.5f, 30), after(eye, 12.6f, 0.5f, 240), 0.2f), "the same at every frame rate");
    const float mean = post_meter(grey(12.6f), f);
    PostEye on = eye;
    for (int n = 0; n < 200; ++n) {
        const float last = on.white;
        on = eye_settle(on, f, mean, 0.0f);
        expect(on.white <= last && on.white >= low * 0.9999f, "it goes one way and not past its end");
    }
    // A cut.
    PostFrame cut = f;
    cut.shot = 2;
    const PostEye there = eye_settle(eye, cut, mean, 1.0f);
    expect(near(there.white, low, 0.01f) && there.sun_seen == 1.0f && there.shot == 2, "at a cut it is there at once");
    expect(eye_settle(eye, f, mean, 1.0f).white > 1.5f * low, "planted: a chain that is not told of the cut shows the last shot's exposure");
    // One pixel of fire, one that is no number, and a black sky over a third of the picture.
    std::vector<float3> scene = grey(36.0f);
    for (std::size_t n = 0; n < scene.size(); ++n) {
        scene[n] = scene[n] * (0.8f + 0.4f * static_cast<float>(n % 64) / 63.0f);
    }
    const float plain = post_meter(scene, f);
    scene[99] = {1e7f, 1e7f, 1e7f};
    scene[200].x = std::nanf("");
    expect(near(post_meter(scene, f), plain, 0.05f), "one hot pixel does not move the eye");
    std::fill(scene.begin(), scene.begin() + 64 * 20, float3());
    expect(near(post_meter(scene, f), plain, 0.25f), "nor does a black sky");
    std::printf("exposure: %.3f of the way to a darker scene in %.1f s, %.3f to a brighter one in %.1f s; a cut at once\n", up, kEyeBrightens, down, kEyeDims);
}

void the_flare() {
    constexpr std::uint32_t kWide = 256, kHigh = 144;
    const StageLight light = stage_light(normalize(float3(0.25f, 0.18f, -1.0f)));
    float worst = 0.0f, planted_least = 180.0f;
    for (const float yaw : {0.0f, 0.1f, -0.2f, 0.35f}) {
        const PostView view = view_of(kWide, kHigh, yaw);
        const PostFrame f = post_frame(view, light, 60.0f, 400.0f, kStandard, {});
        expect(flare_edge(f) == 1.0f, "the sun is in the picture");
        const auto brightest = [&](const PostFrame& of) {
            float most = -1.0f;
            float3 at;
            for (std::uint32_t n = 0; n < kWide * kHigh; ++n) {
                const float px = (static_cast<float>(n % kWide) + 0.5f) / static_cast<float>(kWide) * 2.0f - 1.0f;
                const float py = (static_cast<float>(n / kWide) + 0.5f) / static_cast<float>(kHigh) * 2.0f - 1.0f;
                const float3 d = normalize(float3(px * of.half_view.x, -py * of.half_view.y, -1.0f));
                if (const float v = pbr_luminance(flare_light(of, d, 1.0f)); v > most) {
                    most = v, at = d;
                }
            }
            return at;
        };
        // The disc stands at the record's way turned by the view alone.
        const float3 disc = StageLight::to_eye(view.view, light.sun().toward);
        const auto apart = [&](float3 d) { return std::sqrt(dot(d - disc, d - disc)) * 180.0f / kPbrPi; };
        worst = std::fmax(worst, apart(brightest(f)));
        PostFrame moved = f;  // planted: a flare of a sun that stands still before the camera
        moved.sun_toward = normalize(float3(-0.2f, 0.3f, -1.0f));
        planted_least = std::fmin(planted_least, apart(brightest(moved)));
    }
    expect(worst < 0.5f, "V-02: the flare's middle is the disc's: " + std::to_string(worst));
    expect(planted_least > 0.5f, "planted: a flare of another sun is refused");
    // Its light: the share the lens scatters, and never more; none without a sun, behind the camera or where it is hidden.
    const PostFrame f = post_frame(view_of(kWide, kHigh, 0.25f), light, 60.0f, 400.0f, kStandard, {});
    float veil = 0.0f;
    constexpr int kRings = 20000;
    for (int n = 0; n < kRings; ++n) {
        const float a = kFlareReach * (static_cast<float>(n) + 0.5f) / static_cast<float>(kRings);
        veil += flare_veil(a * a, 0.01f) * 2.0f * kPbrPi * a * kFlareReach / static_cast<float>(kRings);
    }
    float spikes = 0.0f;
    for (int n = 0; n < 3600; ++n) {
        const float turn = static_cast<float>(n) * kPbrPi / 1800.0f;
        spikes += flare_spikes({std::cos(turn), std::sin(turn)}) / 3600.0f;
    }
    expect(veil <= 0.01f && veil > 0.007f && near(spikes, 1.0f, 0.01f), "the veil is the share of the light the lens scatters, its spikes none of their own");
    const float3 ahead(0.0f, 0.0f, -1.0f);
    expect(most_of(flare_light(f, ahead, 0.0f)) == 0.0f && most_of(flare_light(f, ahead, 1.0f)) > 0.0f, "a sun that is hidden has none");
    PostFrame behind = f, without = f;
    behind.sun_toward = {0.0f, 0.1f, 0.99f};
    without.sun_radius = 0.0f;
    expect(most_of(flare_light(behind, ahead, 1.0f)) == 0.0f && flare_edge(behind) == 0.0f && most_of(flare_light(without, ahead, 1.0f)) == 0.0f && flare_edge(without) == 0.0f,
           "nor has one behind the camera, nor a room");
    PostFrame leaving = f;
    float edge = 1.0f;
    for (int n = 0; n < 80; ++n) {
        leaving.sun_toward = normalize(float3(0.8f + 0.005f * static_cast<float>(n), 0.0f, -1.0f));
        const float now = flare_edge(leaving);
        expect(now <= edge && edge - now < 0.11f, "it leaves the picture softly");
        edge = now;
    }
    expect(edge == 0.0f, "and is gone");
    float2 middle;
    for (uint n = 0; n < 16; ++n) {
        const float2 s = sun_sample(n);
        expect(dot(s, s) <= 1.0f, "a place on the sun's disc");
        middle = middle + s * (1.0f / 16.0f);
    }
    expect(dot(middle, middle) < 0.01f, "evenly about its middle");
    std::printf("V-02: the flare at most %.3f degrees from the disc; planted: %.1f degrees; the veil scatters %.4f of the sun's light\n", worst, planted_least, veil);
}

// The light of a test picture: greys and tints from 1 to 16 hundredths of white, and a lamp.
BloomPicture test_picture(bool lamp) {
    BloomPicture p(96, 64);
    for (int y = 0; y < p.height; ++y) {
        for (int x = 0; x < p.width; ++x) {
            const float v = 0.01f + 0.15f * static_cast<float>(x) / 95.0f;
            const auto hue = static_cast<float>(y / 8);
            p.at(x, y) = float3(v, v * (1.0f - 0.07f * hue), v * (0.4f + 0.07f * hue));
        }
    }
    if (lamp) {
        for (int n = 0; n < 16; ++n) {
            p.at(60 + n % 4, 28 + n / 4) = {60.0f, 40.0f, 12.0f};
        }
    }
    return p;
}

void the_displays_show_one_picture() {
    const StageLight light = stage_light({0.0f, 1.0f, 0.0f});
    const BloomPicture scene = test_picture(false);
    PostChoices choices;
    choices.output_bits = 0;
    const auto shown = [&](const Display& display, double curve) {
        const PostFrame f = post_frame(view_of(96, 64, 0.0f), light, 100.0f, 100.0f, display, choices);
        PostEye eye;
        std::vector<float3> out = post_picture(scene, f, choices.bloom, eye, 0.0f, {}, {});
        for (float3& c : out) {
            c = shown_of(f, c, curve);
        }
        return out;
    };
    const auto apart = [](const std::vector<float3>& a, const std::vector<float3>& b) {
        float most = 0.0f;
        for (std::size_t n = 0; n < a.size(); ++n) {
            const float3 x = pbr_encode_sdr(a[n]), y = pbr_encode_sdr(b[n]);
            most = max(most, most_of(max(x - y, y - x)) * 1023.0f);
        }
        return most;
    };
    const std::vector<float3> standard = shown(kStandard, 1.0);
    float worst = 0.0f;
    for (const Display d : {Display{DisplaySignal::Pq, 100.0f, 400.0f}, Display{DisplaySignal::Pq, 203.0f, 1000.0f}, Display{DisplaySignal::Pq, 300.0f, 4000.0f},
                            Display{DisplaySignal::ScRgb, 200.0f, 800.0f}}) {
        worst = max(worst, apart(standard, shown(d, 1.0)));
    }
    const float planted = apart(standard, shown({DisplaySignal::Pq, 203.0f, 1000.0f}, 1.002));
    expect(worst < 0.04f, "V-09: the whole chain shows one picture to mid grey on every display: " + std::to_string(worst));
    expect(planted > 0.04f, "planted: a PQ curve two thousandths off is refused");
    std::printf("V-09: through the whole chain at most %.4f of a ten-bit code apart; planted: %.3f\n", worst, planted);
}

void a_pixel_of_fire() {
    // One pixel of 500,000 cd/m2 among black ones, under the middle of a halving's thirteen taps.
    const auto left = [](bool first) {
        BloomTaps t{};
        t.e = {5000.0f, 5000.0f, 5000.0f};
        return pbr_luminance(bloom_halve(t, first).light);
    };
    expect(left(true) < 1.5f, "V-10: a pixel of fire is weighed down: " + std::to_string(left(true)));
    expect(left(false) > 100.0f, "planted: without Karis' weights it flashes");
    std::printf("V-10: a pixel of 500,000 cd/m2 leaves %.2f in the halo's first level; planted, without the weights: %.0f\n", left(true), left(false));
}

void the_sharpening() {
    Random random{7};
    float over = 0.0f, planted = 0.0f, sharper = 0.0f;
    for (int n = 0; n < 20000; ++n) {
        std::array<float3, 5> c;
        const float low = random.next(), high = random.next();
        for (float3& v : c) {
            const float x = random.next() < 0.5f ? low : high;
            v = float3(x, random.next(), 0.3f);
        }
        const float3 least = min(min(min(c[0], c[1]), min(c[2], c[3])), c[4]), most = max(max(max(c[0], c[1]), max(c[2], c[3])), c[4]);
        const float3 held = rcas_sharpen(c[0], c[1], c[2], c[3], c[4], 1.0f);
        over = max(over, most_of(max(held - most, least - held)));
        const float3 plain = ((c[0] + c[1] + c[3] + c[4]) * -0.1875f + c[2]) / (1.0f - 4.0f * 0.1875f);
        planted = max(planted, most_of(max(plain - most, least - plain)));
        sharper = max(sharper, most_of(max(held - c[2], c[2] - held)));
    }
    expect(over <= 1e-6f && sharper > 0.05f, "it sharpens and never leaves what its five pixels hold");
    expect(planted > 0.1f, "planted: the lobe alone rings");
    const float3 even(0.4f, 0.5f, 0.6f), white(1.0f, 1.0f, 1.0f), black;
    expect(near(rcas_sharpen(even, even, even, even, even, 1.0f), even, 1e-6f), "an even place stays as it is");
    expect(near(rcas_sharpen(black, black, black, black, black, 1.0f), black, 0.0f) && near(rcas_sharpen(white, white, white, white, white, 1.0f), white, 1e-6f), "and so do black and white");
    expect(rcas_strength(1.0f) < rcas_strength(1.5f) && rcas_strength(2.0f) == rcas_strength(3.0f), "more, the more the picture was enlarged");
    std::printf("sharpening: %.7f past its five pixels at most; planted, the lobe alone: %.3f\n", over, planted);
}

void the_interface() {
    const StageLight light = stage_light({0.0f, 1.0f, 0.0f});
    const auto frame = [&](const Display& d) { return post_frame(view_of(96, 64, 0.0f), light, 60.0f, 400.0f, d, {}); };
    const PostFrame plain = frame(kStandard), wide = frame({DisplaySignal::Pq, 203.0f, 1000.0f}), floats = frame({DisplaySignal::ScRgb, 203.0f, 1000.0f});
    const float3 white(1.0f, 1.0f, 1.0f);
    // Whatever is behind it, a lamp at the display's peak or black: white is paper white.
    for (const float behind : {0.0f, 1.0f, 4.0f}) {
        const float3 under(behind, behind, behind);
        const float3 code = post_interface(wide, post_perceptual(under), white, 1.0f);
        expect(near(pbr_pq_decode1(code.x), 203.0f, 0.2f) && near(pbr_pq_decode1(code.z), 203.0f, 0.2f), "the interface's white is paper white on an HDR display");
        expect(near(post_interface(floats, post_perceptual(under), white, 1.0f).y * 80.0f, 203.0f, 0.2f), "and in floats");
        expect(near(post_interface(plain, post_perceptual(under), white, 1.0f), white, 1e-4f), "and on a standard one");
    }
    expect(near(post_interface(plain, post_perceptual({0.4f, 0.2f, 0.9f}), {}, 0.0f), pbr_encode_sdr({0.4f, 0.2f, 0.9f}), 1e-4f), "where it has nothing the picture stays");
    // Half covered, both displays show one mix.
    float worst = 0.0f;
    for (int n = 0; n <= 20; ++n) {
        const float v = 0.05f * static_cast<float>(n);
        const float3 under(v, 0.6f * v, 0.3f * v), art(0.3f, 0.4f, 0.1f);
        const float3 a = pbr_encode_sdr(shown_of(plain, post_interface(plain, post_perceptual(under), art, 0.5f)));
        const float3 b = pbr_encode_sdr(shown_of(wide, post_interface(wide, post_perceptual(under), art, 0.5f)));
        worst = max(worst, most_of(max(a - b, b - a)) * 1023.0f);
    }
    expect(worst < 0.2f, "a clear panel looks the same on both: " + std::to_string(worst));
    // Planted: the interface through the scene's exposure and curve.
    const PostEye dim{400.0f, 0.25f, 0.0f, 1};
    const float toned = 203.0f * post_shown(post_tone(wide, dim, white, {})).x;
    expect(std::fabs(toned - 203.0f) > 20.0f, "planted: an interface that is toned with the scene is not at paper white");
    std::printf("interface: 203 cd/m2 at a paper white of 203; a clear panel at most %.3f of a ten-bit code apart on the two displays; planted, toned: %.0f cd/m2\n", worst, toned);
}

// The share of a tile's power in its waves of up to six a side, against the mean of all waves.
float slow_waves(std::span<const float> t) {
    float sum = 0.0f, power = 0.0f;
    int count = 0;
    for (std::uint32_t v = 0; v <= 6; ++v) {
        for (std::uint32_t u = 0; u <= 6; ++u) {
            if (u + v == 0 || u * u + v * v > 36) {
                continue;
            }
            float re = 0.0f, im = 0.0f;
            for (std::uint32_t n = 0; n < kNoiseSide * kNoiseSide; ++n) {
                const float a = 2.0f * kPbrPi * static_cast<float>((u * (n % kNoiseSide) + v * (n / kNoiseSide)) % kNoiseSide) / static_cast<float>(kNoiseSide);
                re += (t[n] - 0.5f) * std::cos(a), im += (t[n] - 0.5f) * std::sin(a);
            }
            sum += re * re + im * im;
            ++count;
        }
    }
    for (const float x : t) {
        power += (x - 0.5f) * (x - 0.5f);
    }
    return sum / static_cast<float>(count) / power;
}

void the_steps() {
    const std::vector<float> tile = blue_noise_tile();
    expect(tile == blue_noise_tile(), "the same tile on every run");
    std::vector<float> sorted = tile;
    std::sort(sorted.begin(), sorted.end());
    expect(sorted.size() == kNoiseSide * kNoiseSide && std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end() && sorted.front() > 0.0f && sorted.back() < 1.0f, "every value once");
    std::vector<float> white(tile.size());
    Random random{5};
    std::generate(white.begin(), white.end(), [&] { return random.next(); });
    const float blue = slow_waves(tile), plain = slow_waves(white);
    expect(blue < 0.05f && plain > 0.4f, "the noise has no slow waves (planted: white noise has)");

    // A sky that goes from code 51 to 54 of 255 over 384 pixels: by blocks of 8 x 8 its mean follows it.
    const auto follows = [&](bool noisy) {
        float worst = 0.0f;
        for (int bx = 0; bx < 48; ++bx) {
            float got = 0.0f, want = 0.0f;
            for (int k = 0; k < 64; ++k) {
                const int x = bx * 8 + k % 8, y = k / 8;
                const float v = (51.0f + 3.0f * static_cast<float>(x) / 384.0f) / 255.0f;
                const auto at = [&](int dx, int dy) { return tile[static_cast<std::size_t>((y + dy) % 64) * 64 + static_cast<std::size_t>((x + dx) % 64)]; };
                const float b = at(37, 17) + 0.5f;
                got += noisy ? post_round1(v, at(0, 0), b - std::floor(b), 255.0f) : post_round1(v, 0.5f, 0.5f, 255.0f);
                want += v;
            }
            worst = max(worst, std::fabs(got - want) / 64.0f * 255.0f);
        }
        return worst;
    };
    const float smooth = follows(true), banded = follows(false);
    expect(smooth < 0.2f && banded > 0.4f, "a slow sky has no bands (planted: plain rounding has)");
    for (const float steps : {255.0f, 1023.0f}) {
        for (const float n : {0.0001f, 0.5f, 0.9999f}) {
            expect(post_round1(0.0f, n, n, steps) == 0.0f && post_round1(1.0f, n, n, steps) == 1.0f, "black and white stay whole");
        }
        for (int k = 0; k <= static_cast<int>(steps); ++k) {
            const float v = static_cast<float>(k) / steps;
            expect(near(post_round1(v, 0.999f, 0.999f, steps), v, 1.01f / steps) && near(post_round1(v, 0.0f, 0.0f, steps), v, 1.01f / steps), "one step at most");
        }
    }
    std::printf("steps: the noise's slow waves %.4f of its power (white noise %.2f); a slow sky %.3f of a step off its mean, %.3f by plain rounding\n", blue, plain, smooth, banded);
}

void the_plan() {
    const StageLight light = stage_light({0.0f, 1.0f, 0.0f});
    PostView view = view_of(3840, 2160, 0.0f);
    view.scene_width = 1920, view.scene_height = 1080;
    PostChoices ten;
    ten.output_bits = 10;
    const PostFrame f = post_frame(view, light, 60.0f, 400.0f, {DisplaySignal::Pq, 203.0f, 1000.0f}, ten);
    expect(f.headroom > 4.9f && f.steps == 1023.0f && f.signal == 1u && near(f.sharpen, rcas_strength(2.0f), 1e-6f), "a frame's numbers");
    const std::vector<PostPass> plan = post_plan(f, {});
    expect(plan.size() == 2 + 7 + 6 + 1 + 3, "nineteen passes");
    if (plan.size() != 19) {
        return;
    }
    std::string order;
    for (const PostPass& p : plan) {
        order += std::string(p.entry) + " ";
    }
    expect(order == "histogram settle down down down down down down down up up up up up up mix tone main finish ", "in their order: " + order);
    expect(plan[0].groups_x == 120 && plan[0].groups_y == 68 && plan[1].groups_x == 1 && plan.back().groups_x == 480 && plan.back().groups_y == 270, "their sizes");
    expect(plan[2].step.first == 1 && plan[2].step.to_size.x == 1920 && near(plan[2].step.from_texel.x, 1.0f / 3840.0f, 1e-9f) && plan[8].step.to_size.y == 16 && plan[3].step.first == 0,
           "the halvings");
    expect(plan[9].read[0].image == PostImage::Bloom && plan[9].read[0].level == 6 && plan[10].read[0].image == PostImage::BloomWide && plan[14].write[0].level == 0 &&
               plan[15].step.share == 0.04f,
           "and the building up");
    // Nothing is read that no pass before it wrote, but what the renderer brings; nothing is read while it is written.
    const auto brought = [](PostImage i) {
        return i == PostImage::None || i == PostImage::Light || i == PostImage::Depth || i == PostImage::Upscaled || i == PostImage::Interface || i == PostImage::Noise;
    };
    for (std::size_t n = 0; n < plan.size(); ++n) {
        for (const PostUse& u : plan[n].read) {
            const auto same = [&u](const PostUse& w) { return u.image != PostImage::None && w.image == u.image && w.level == u.level; };
            const auto writes = [&same](const PostPass& p) { return std::any_of(std::begin(p.write), std::end(p.write), same); };
            expect(brought(u.image) || std::any_of(plan.begin(), plan.begin() + static_cast<std::ptrdiff_t>(n), writes), std::string(plan[n].entry) + " reads what is there");
            expect(!writes(plan[n]), std::string(plan[n].entry) + " does not read what it writes");
        }
    }
    for (const PostPass& p : post_plan(post_frame(view_of(3, 1, 0.0f), light, 60.0f, 400.0f, kStandard, {}), {})) {
        expect(p.groups_x >= 1 && p.groups_y >= 1 && (!p.bloom || (p.step.to_size.x >= 1 && p.step.to_size.y >= 1)), "the smallest window has every pass");
    }
    // The chain whole, its lamp over a dim room: it stays in range and the lamp stays the brightest.
    const PostFrame small = post_frame(view_of(96, 64, 0.0f), light, 60.0f, 400.0f, kStandard, {});
    PostEye eye;
    const std::vector<float3> out = post_picture(test_picture(true), small, {}, eye, 1.0f, {}, blue_noise_tile());
    bool held = true;
    float most = 0.0f;
    for (const float3& c : out) {
        held = held && least_of(c) >= 0.0f && most_of(c) <= 1.0f && near(c.x * 255.0f, std::round(c.x * 255.0f), 1e-3f);
        most = max(most, c.x);
    }
    const float lamp = out[30 * 96 + 62].x;
    expect(held && lamp > 0.9f && most - lamp < 0.02f, "the whole chain in eight bits");
    PostChoices graded;
    graded.saturation = 0.0f;
    const float3 grey = post_grade(post_frame(view_of(96, 64, 0.0f), light, 60.0f, 400.0f, kStandard, graded), {0.2f, 0.4f, 0.1f});
    expect(near(grey.x, grey.y, 1e-6f) && near(post_grade(small, {0.2f, 0.4f, 0.1f}), {0.2f, 0.4f, 0.1f}, 1e-6f), "a grade, and none");
}

// ---- The lens. A picture of 96 x 64 with the depth target's value 1 / z (PostLens::away 0, 1, 0, 1).
constexpr int kLensW = 96, kLensH = 64;
PostLens lens_base() {
    PostLens l{};
    l.away = {0.0f, 1.0f, 0.0f, 1.0f};
    return l;
}
PostFrame lens_frame() {
    return post_frame(view_of(kLensW, kLensH, 0.0f), stage_light({0.0f, 0.6f, 0.8f}), 60.0f, 400.0f, kStandard, {});
}
// A checkerboard of 1 and 0.2 by pixel, and its depth: `near_z` left of `split`, `far_z` from it on.
BloomPicture checkers() {
    BloomPicture p(kLensW, kLensH);
    for (int y = 0; y < kLensH; ++y) {
        for (int x = 0; x < kLensW; ++x) {
            const float v = ((x + y) & 1) != 0 ? 1.0f : 0.2f;
            p.at(x, y) = {v, v, v};
        }
    }
    return p;
}
std::vector<float> depth_split(int split, float near_z, float far_z) {
    std::vector<float> d(std::size_t{kLensW} * kLensH);
    for (int y = 0; y < kLensH; ++y) {
        for (int x = 0; x < kLensW; ++x) {
            d[std::size_t(y) * kLensW + x] = 1.0f / (x < split ? near_z : far_z);
        }
    }
    return d;
}
// The spread of a region's light about its mean, and its mean.
std::pair<float, float> spread_of(const BloomPicture& p, int x0, int x1, int y0, int y1) {
    double sum = 0.0, sum2 = 0.0;
    int n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            sum += p.at(x, y).y, sum2 += double(p.at(x, y).y) * p.at(x, y).y, ++n;
        }
    }
    const double mean = sum / n;
    return {static_cast<float>(std::sqrt(std::max(sum2 / n - mean * mean, 0.0))), static_cast<float>(mean)};
}

void the_focus() {
    const PostFrame f = lens_frame();
    PostLens l = lens_base();
    l.focus_near = 50.0f, l.focus_far = 200.0f, l.focus_most = 0.06f;  // 3.84 pixels
    const BloomPicture in = checkers();
    const BloomPicture out = post_lens(in, depth_split(48, 10.0f, 1000.0f), f, l);
    const auto [sharp_spread, sharp_mean] = spread_of(out, 0, 42, 6, 58);
    const auto [was_spread, was_mean] = spread_of(in, 0, 42, 6, 58);
    const auto [far_spread, far_mean] = spread_of(out, 54, 96, 6, 58);
    expect(near(sharp_spread, was_spread, 1e-4f) && near(sharp_mean, was_mean, 1e-4f), "focus: what stands before the focus stays sharp");
    // The near pixels beside the far ones: nothing behind them spreads over them.
    float edge = 0.0f;
    for (int y = 6; y < 58; ++y) {
        edge = max(edge, std::fabs(out.at(47, y).y - in.at(47, y).y));
    }
    expect(edge < 1e-4f, "focus: the far light does not spread over a near edge: " + std::to_string(edge));
    expect(far_spread < 0.3f * was_spread && near(far_mean, was_mean, 0.02f * was_mean),
           "focus: the far light is spread and kept: " + std::to_string(far_spread) + " of " + std::to_string(was_spread) + ", mean " + std::to_string(far_mean));
    // A far sample spreads over a nearer pixel no farther than that pixel's own circle: within it by one over that circle's
    // area, past it not at all; a nearer sample (not behind) by its own circle.
    const float spill_past = lens_disc_weight(3.0f, 3.84f, 1.7f, true), spill_within = lens_disc_weight(1.0f, 3.84f, 1.7f, true);
    const float own_reach = lens_disc_weight(3.0f, 3.84f, 1.7f, false);
    expect(spill_past == 0.0f && near(spill_within, 1.0f / (1.7f * 1.7f), 1e-6f) && near(own_reach, 1.0f / (3.84f * 3.84f), 1e-6f),
           "focus: a far sample reaches a nearer pixel within its own circle alone: " + std::to_string(spill_past) + ", " +
               std::to_string(spill_within) + ", " + std::to_string(own_reach));
    // The circle by the depth target's own value: small steps of it make small steps of the circle (an 8-bit depth makes
    // whole jumps), and it grows with the distance.
    float jump = 0.0f, last = lens_circle(l, lens_away(l, 1.0f / 40.0f));
    bool grows = true;
    for (int n = 1; n <= 4096; ++n) {
        const float depth = 1.0f / 40.0f - (1.0f / 40.0f - 1.0f / 400.0f) * static_cast<float>(n) / 4096.0f;
        const float c = lens_circle(l, lens_away(l, depth));
        jump = max(jump, c - last);
        grows = grows && c >= last - 1e-7f;
        last = c;
    }
    expect(grows && jump < 0.01f * l.focus_most && near(last, l.focus_most, 1e-6f),
           "focus: the circle follows the depth smoothly to the whole one: a step of " + std::to_string(jump / l.focus_most) + " of it");
    std::printf("focus: sharp before the focus (%.6f off at its edge); the far checkers' spread %.3f of %.3f, mean %.4f of %.4f; the circle's largest step %.5f of the whole\n", edge,
                far_spread, was_spread, far_mean, was_mean, jump / l.focus_most);
}

void the_sweep() {
    const PostFrame f = lens_frame();
    PostLens l = lens_base();
    l.sweep_length = 0.4f, l.sweep_keep = 0.8f;
    // One bright pixel up and to the right of the middle: its light lies along its way to the middle.
    BloomPicture dot(kLensW, kLensH);
    for (float3& c : dot.light) {
        c = {0.1f, 0.1f, 0.1f};
    }
    dot.at(72, 16) = {50.0f, 50.0f, 50.0f};
    const std::vector<float> far_ = depth_split(0, 10.0f, 1000.0f);
    const BloomPicture out = post_lens(dot, far_, f, l);
    // A pixel farther out on the line from the middle through the dot gathers it; one across the line does not.
    const float on_line = out.at(78, 12).y, across = out.at(72, 30).y;
    expect(on_line > 0.3f && near(across, 0.1f, 1e-4f), "sweep: along the way to the middle alone: " + std::to_string(on_line) + ", " + std::to_string(across));
    // An even picture stays as it is.
    BloomPicture even(kLensW, kLensH);
    for (float3& c : even.light) {
        c = {0.7f, 0.5f, 0.3f};
    }
    float off = 0.0f;
    for (const float3& c : post_lens(even, far_, f, l).light) {
        off = max(off, std::fabs(c.x - 0.7f) + std::fabs(c.z - 0.3f));
    }
    expect(off < 1e-5f, "sweep: an even picture is even");
    // What stands nearer than its depth is not swept.
    l.sweep_beyond = 500.0f;
    const BloomPicture gated = post_lens(dot, depth_split(kLensW, 10.0f, 1000.0f), f, l);
    expect(near(gated.at(78, 12).y, 0.1f, 1e-4f), "sweep: nothing nearer than its depth is swept");
    std::printf("sweep: %.3f on the dot's way to the middle, %.5f across it; an even picture %.7f off; gated by depth %.5f\n", on_line, across, off, gated.at(78, 12).y);
}

void the_haze() {
    const PostFrame f = lens_frame();
    PostLens l = lens_base();
    l.haze_strength = 0.02f, l.haze_near = 100.0f, l.clock = 3.0f;
    const BloomPicture in = checkers();
    const BloomPicture out = post_lens(in, depth_split(48, 10.0f, 1000.0f), f, l);
    float near_off = 0.0f, far_off = 0.0f;
    for (int y = 0; y < kLensH; ++y) {
        for (int x = 0; x < kLensW; ++x) {
            const float o = std::fabs(out.at(x, y).y - in.at(x, y).y);
            float& kept = x < 40 ? near_off : far_off;
            kept = max(kept, o);
        }
    }
    expect(near_off < 1e-5f && far_off > 0.2f, "haze: what stands before the board stays, what lies behind it shimmers: " + std::to_string(near_off) + ", " + std::to_string(far_off));
    // The flow has no source: its divergence is nothing beside its size.
    float most_div = 0.0f, most_flow = 0.0f;
    for (int n = 0; n < 200; ++n) {
        const float2 q{static_cast<float>(n % 20) * 0.071f, static_cast<float>(n / 20) * 0.093f};
        const float e = 1e-3f;
        const float2 a = lens_curl(float2(q.x + e, q.y), 1.0f), b = lens_curl(float2(q.x - e, q.y), 1.0f);
        const float2 c = lens_curl(float2(q.x, q.y + e), 1.0f), d = lens_curl(float2(q.x, q.y - e), 1.0f);
        most_div = max(most_div, std::fabs((a.x - b.x) + (c.y - d.y)) / (2.0f * e));
        const float2 v = lens_curl(q, 1.0f);
        most_flow = max(most_flow, std::sqrt(v.x * v.x + v.y * v.y));
    }
    expect(most_div < 0.05f && most_flow > 0.5f, "haze: a flow with no source: divergence " + std::to_string(most_div) + " at a flow of " + std::to_string(most_flow));
    // Frost at the edges alone, whiter.
    PostLens frost = lens_base();
    frost.frost = 1.0f;
    BloomPicture warm(kLensW, kLensH);
    for (float3& c : warm.light) {
        c = {0.6f, 0.3f, 0.1f};
    }
    const BloomPicture rimed = post_lens(warm, depth_split(0, 10.0f, 1000.0f), f, frost);
    const float3 edge = rimed.at(0, 32), middle = rimed.at(48, 32);
    expect(near(middle, {0.6f, 0.3f, 0.1f}, 1e-5f) && edge.z > 0.25f && edge.x < 0.6f, "haze: frost at the edges alone");
    std::printf("haze: %.6f moved before the board, %.3f behind it; the flow's divergence %.4f at a flow of %.3f; frost at the edge %.3f %.3f %.3f\n", near_off, far_off, most_div,
                most_flow, edge.x, edge.y, edge.z);
}

void the_grade() {
    const PostFrame f = lens_frame();
    PostLens l = lens_base();
    l.grade_tint = float3(1.0f, 0.4f, 0.4f) / pbr_luminance({1.0f, 0.4f, 0.4f});
    l.grade_share = 0.6f;
    BloomPicture in(kLensW, kLensH);
    for (int n = 0; n < kLensW * kLensH; ++n) {
        const float v = static_cast<float>(n % 97) / 10.0f;  // 0 to 9.6: highlights well past 1
        in.light[std::size_t(n)] = {0.2f * v, 0.8f * v, 0.5f * v};
    }
    const BloomPicture out = post_lens(in, depth_split(0, 10.0f, 1000.0f), f, l);
    bool kept = true, redder = true;
    float most = 0.0f;
    for (std::size_t n = 0; n < in.light.size(); ++n) {
        const float was = pbr_luminance(in.light[n]), now = pbr_luminance(out.light[n]);
        kept = kept && near(now, was, 1e-4f * max(was, 1.0f));
        redder = redder && (was <= 0.0f || out.light[n].x / now > in.light[n].x / was);
        most = max(most, out.light[n].y);
    }
    expect(kept && redder, "grade: toward the comet's light at each pixel's own luminance");
    expect(most > 2.0f, "grade: a highlight stays one, nothing held to 1 as an overlay is: " + std::to_string(most));
    std::printf("grade: every pixel's luminance kept, each redder; the brightest %.3f\n", most);
}

// The game's tests of its volumes (ClipAreaShape.cpp isInArea) in the shape's own units.
bool game_inside(uint kind, float r, float h, float3 q) {
    if (kind == kLensSphere) {
        return dot(q, q) < r * r;
    }
    if (kind == kLensBox || kind == kLensBoxBase) {
        const bool ys = kind == kLensBox ? (q.y >= -r && q.y <= r) : (q.y >= 0.0f && q.y <= 2.0f * r);
        return q.x >= -r && q.x <= r && ys && q.z >= -r && q.z <= r;
    }
    float rate = q.y / h;
    if (rate < 0.0f || rate > 1.0f) {
        return false;
    }
    rate = kind == kLensConeDown ? 1.0f - rate : rate;
    return q.x * q.x + q.z * q.z < (rate * r) * (rate * r);
}

void the_field() {
    // The game's own test at every place, for every kind, scaled and turned.
    Random random{7u};
    int wrong = 0;
    for (uint kind = kLensSphere; kind <= kLensConeDown; ++kind) {
        LensShape s{};
        const float sx = 2.0f, sy = 0.5f, sz = 1.25f;  // the scale
        s.rows[0] = {0.0f, 0.0f, 1.0f / sx, 0.3f};     // the eye's z to the shape's x
        s.rows[1] = {0.0f, 1.0f / sy, 0.0f, -0.2f};
        s.rows[2] = {-1.0f / sz, 0.0f, 0.0f, 0.1f};
        s.size = {3.0f, 4.0f, 0.5f, static_cast<float>(kind)};
        for (int n = 0; n < 20000; ++n) {
            const float3 p{(random.next() - 0.5f) * 16.0f, (random.next() - 0.5f) * 6.0f, (random.next() - 0.5f) * 16.0f};
            const float3 q{s.rows[0].z * p.z + s.rows[0].w, s.rows[1].y * p.y + s.rows[1].w, s.rows[2].x * p.x + s.rows[2].w};
            const float d = lens_shape_distance(s, p);
            if (std::fabs(d) > 1e-3f && (d < 0.0f) != game_inside(kind, 3.0f, 4.0f, q)) {
                ++wrong;
            }
        }
    }
    expect(wrong == 0, "field: every kind of volume, scaled and turned, is inside where the game's test says: " + std::to_string(wrong) + " wrong");

    // A wall 10 away, a ball of radius 2 before it filled: to the pixel, at the picture's whole size.
    const PostFrame f = lens_frame();
    PostLens l = lens_base();
    l.field_count = 1, l.field_inside = 1;
    l.shapes[0].rows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
    l.shapes[0].rows[1] = {0.0f, 1.0f, 0.0f, 0.0f};
    l.shapes[0].rows[2] = {0.0f, 0.0f, 1.0f, 10.0f};
    l.shapes[0].size = {2.0f, 0.0f, 1.0f, static_cast<float>(kLensSphere)};
    l.field_glow = {0.0f, 0.03f, 0.58f};
    l.field_width = 0.03f;
    BloomPicture wall(kLensW, kLensH);
    for (float3& c : wall.light) {
        c = {0.3f, 0.3f, 0.3f};
    }
    const BloomPicture out = post_lens(wall, depth_split(0, 10.0f, 10.0f), f, l);
    int off = 0;
    float glow_near = 0.0f, glow_far = 0.0f;
    for (int y = 0; y < kLensH; ++y) {
        for (int x = 0; x < kLensW; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / kLensW, v = (static_cast<float>(y) + 0.5f) / kLensH;
            const float3 p = lens_place(f, float2(u, v), 10.0f);
            const float r = std::sqrt(p.x * p.x + p.y * p.y);
            const bool filled = r < 2.0f;
            const float3 c = out.at(x, y);
            off += filled != (c.x == 0.0f && c.y == 0.0f && c.z == 0.0f) ? 1 : 0;
            if (!filled && r < 2.1f) {
                glow_near = max(glow_near, c.z - 0.3f);
            }
            if (r > 4.0f) {
                glow_far = max(glow_far, c.z - 0.3f);
            }
        }
    }
    expect(off == 0, "field: filled to the pixel where the ball holds the wall: " + std::to_string(off) + " pixels off");
    expect(glow_near > 0.05f && glow_far < 1e-3f * glow_near, "field: a glow at the edge that falls off: " + std::to_string(glow_near) + ", " + std::to_string(glow_far));
    std::printf("field: 100000 places of five kinds, %d against the game's test; the ball filled with %d pixels off; glow %.4f at the edge, %.7f two radii out\n", wrong, off, glow_near,
                glow_far);
}

// The beams (VolumeModelDrawer through ScreenLens.hpp): the chord of a ray through a cut cone in closed form against a fine
// march of the cone's own distance, at random rays and shapes, turned and scaled; a face in a beam takes its light whole
// and one a pixel out of it none; the air across it glows by its chord.
void the_beams() {
    Random random{11u};
    float worst = 0.0f;
    int crossed = 0;
    for (int n = 0; n < 400; ++n) {
        LensBeam b{};
        const float turn = random.next() * 6.2831853f, c = std::cos(turn), s = std::sin(turn);
        const float scale = 0.5f + random.next() * 2.0f;  // the eye's units to the beam's
        const float3 at{(random.next() - 0.5f) * 200.0f, (random.next() - 0.5f) * 100.0f, -150.0f - random.next() * 300.0f};
        // own = scale x R (eye - at): its y along the eye's (c, s, 0), x across it, z the eye's z.
        b.rows[0] = {-s * scale, c * scale, 0.0f, -scale * (-s * at.x + c * at.y)};
        b.rows[1] = {c * scale, s * scale, 0.0f, -scale * (c * at.x + s * at.y)};
        b.rows[2] = {0.0f, 0.0f, scale, -scale * at.z};
        b.size = {random.next() * 40.0f, random.next() * 40.0f + 1.0f, 50.0f + random.next() * 150.0f, scale};
        // Toward a place on the beam's axis, short of it or past it, and up to a radius and a half off it: most rays cross it, some miss.
        const float along = random.next() * b.size.z, reach = 0.6f + random.next() * 1.2f, off = 1.5f * max(b.size.x, b.size.y);
        const float3 p{(at.x + c * along) * reach + (random.next() - 0.5f) * 2.0f * off, (at.y + s * along) * reach + (random.next() - 0.5f) * 2.0f * off, at.z * reach};
        const float exact = lens_beam_share(b, p);
        const int steps = 200000;
        int inside = 0;
        for (int k = 0; k < steps; ++k) {
            const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(steps);
            inside += lens_beam_distance(b, float3(p.x * t, p.y * t, p.z * t)) < 0.0f ? 1 : 0;
        }
        const float marched = static_cast<float>(inside) / static_cast<float>(steps);
        worst = max(worst, std::fabs(exact - marched));
        crossed += exact > 0.0f ? 1 : 0;
    }
    expect(worst < 2e-4f && crossed > 100 && crossed < 400, "beams: the chord in closed form is the marched one: " + std::to_string(worst) + " off at worst, " + std::to_string(crossed) + " of 400 rays crossing");

    // A beam across the view 200 away, 20 wide, from x -50 to 50: a ray square to it through its axis crosses its width.
    const PostFrame f = lens_frame();
    PostLens l = lens_base();
    l.beam_count = 1;
    LensBeam& b = l.beams[0];
    b.rows[0] = {0.0f, 1.0f, 0.0f, 0.0f};
    b.rows[1] = {1.0f, 0.0f, 0.0f, 50.0f};
    b.rows[2] = {0.0f, 0.0f, 1.0f, 200.0f};
    b.size = {10.0f, 10.0f, 100.0f, 1.0f};
    b.light = {0.8f, 0.6f, 0.2f, kLensBeamAir};
    const float across = lens_beam_share(b, float3(0.0f, 0.0f, -1000.0f)) * 1000.0f;
    expect(std::fabs(across - 20.0f) < 1e-3f, "beams: a ray through the axis crosses its whole width: " + std::to_string(across));
    // A face on its axis takes its light whole and half the air before it; one well outside none of either.
    const float3 dark{0.0f, 0.0f, 0.0f};
    const float unit = f.white_low / kPbrReferenceNits;
    const float3 in_it = lens_beams(f, l, dark, float3(0.0f, 0.0f, -200.0f), 200.0f);
    const float3 out_of_it = lens_beams(f, l, dark, float3(0.0f, 40.0f, -200.0f), 200.0f);
    const float3 behind = lens_beams(f, l, dark, float3(0.0f, 0.0f, -400.0f), 400.0f);
    expect(near(in_it.x, 0.8f * (1.0f + kLensBeamAir * 0.5f) * unit, 1e-4f * unit) && out_of_it.x == 0.0f && near(behind.x, 0.8f * kLensBeamAir * unit, 1e-4f * unit),
           "beams: a face in it takes its light and the air before it; one out of it nothing; the air across it its share: " + std::to_string(in_it.x / unit) + ", " +
               std::to_string(out_of_it.x / unit) + ", " + std::to_string(behind.x / unit));
    // Its edge on a face within a pixel: a wall 200 away, the beam's rim crossing it.
    BloomPicture wall(kLensW, kLensH);
    const BloomPicture lit = post_lens(wall, depth_split(0, 200.0f, 200.0f), f, l);
    int soft = 0, wrong = 0;
    for (int y = 0; y < kLensH; ++y) {
        for (int x = 0; x < kLensW; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / kLensW, v = (static_cast<float>(y) + 0.5f) / kLensH;
            const float3 p = lens_place(f, float2(u, v), 200.0f);
            const float edge = std::fabs(p.y) - 10.0f;
            const float units = lens_pixel_units(f, 200.0f);
            const float face = (lit.at(x, y).x / unit) / 0.8f;
            if (std::fabs(p.x) < 45.0f) {
                soft += face > 0.02f && face < 0.98f ? 1 : 0;
                wrong += (edge < -units && face < 1.0f) || (edge > units && face > 1e-4f) ? 1 : 0;
            }
        }
    }
    expect(wrong == 0 && soft > 0, "beams: whole inside, nothing a pixel out, its rim within a pixel: " + std::to_string(wrong) + " wrong, " + std::to_string(soft) + " on the rim");
    expect(lens_entries(l).size() == 1u && std::string(lens_entries(l)[0]) == "field", "beams: drawn in the field's pass");
    std::printf("beams: the chord %.6f off the marched at worst (%d of 400 rays crossing); across its axis %.4f of 20; a face in it %.3f, out of it %.3f, the air across %.3f; %d pixels on its rim\n",
                worst, crossed, across, in_it.x / unit, out_of_it.x / unit, behind.x / unit, soft);
}

void the_lens_plan() {
    const PostFrame f = lens_frame();
    const std::vector<PostPass> plain = post_plan(f, {});
    PostLens all = lens_base();
    all.field_count = 1, all.haze_strength = 0.01f, all.focus_most = 0.02f, all.grade_share = 0.5f;
    const std::vector<PostPass> lensed = post_plan(f, {}, all);
    expect(lensed.size() == plain.size() + 5, "lens plan: five passes more");
    const char* order[] = {"field", "haze", "halve", "focus", "sweep"};
    PostImage before = PostImage::Upscaled;
    bool right = true;
    for (int n = 0; n < 5; ++n) {
        const PostPass& p = lensed[std::size_t(2 + n)];
        right = right && std::string_view(p.file) == "hdr_lens.hlsl" && std::string_view(p.entry) == order[n] && p.read[0].image == before;
        if (n == 2) {
            right = right && !p.lens && p.write[0].image == PostImage::LensHalf;  // the halving keeps the picture it read
        } else {
            right = right && p.lens && p.read[1].image == PostImage::Depth && p.write[0].image != before &&
                    p.read[2].image == (n == 3 ? PostImage::LensHalf : PostImage::None);
            before = p.write[0].image;
        }
    }
    expect(right && before == PostImage::Lensed, "lens plan: field, haze, the halving, focus, sweep, each from the one before, the last into Lensed");
    bool bloom_reads = false;
    for (const PostPass& p : lensed) {
        bloom_reads = bloom_reads || (p.bloom && p.read[0].image == PostImage::Lensed && std::string_view(p.entry) == "down") ||
                      (p.bloom && std::string_view(p.entry) == "mix" && p.read[1].image == PostImage::Lensed);
    }
    expect(bloom_reads, "lens plan: the bloom takes the lens's light");
    PostLens one = lens_base();
    one.grade_share = 0.5f;
    const std::vector<PostPass> single = post_plan(f, {}, one);
    expect(single.size() == plain.size() + 1 && single[2].write[0].image == PostImage::Lensed, "lens plan: one pass writes Lensed itself");
    // The chain with the lens: the grade reaches the display.
    PostEye eye, eye2;
    BloomPicture grey(kLensW, kLensH);
    for (float3& c : grey.light) {
        c = {0.5f, 0.5f, 0.5f};
    }
    one.grade_tint = float3(1.0f, 0.4f, 0.4f) / pbr_luminance({1.0f, 0.4f, 0.4f});
    const std::vector<float> depth = depth_split(0, 10.0f, 1000.0f);
    const std::vector<float3> with = post_picture(grey, depth, f, {}, one, eye, 0.0f, {}, {});
    const std::vector<float3> without = post_picture(grey, f, {}, eye2, 0.0f, {}, {});
    expect(with[100].x > without[100].x + 0.02f && with[100].y < without[100].y - 0.02f, "lens plan: the whole chain shows the grade");
    std::printf("lens plan: %zu passes with all four, %zu without; the graded grey through the chain %.3f %.3f (plain %.3f %.3f)\n", lensed.size(), plain.size(), with[100].x,
                with[100].y, without[100].x, without[100].y);
}

}  // namespace

// The game's record of a step's screen effects (nebula_screen_lens_record.h, Game/Screen/ScreenLens.hpp) as the frame's lens
// (post_lens_of): every number held to what the lens takes, the comet's tint at luminance 1, the field's edge in linear
// light, a volume of no kind or no size left out as the game's own test leaves it, the flare scaled by the game's.
void the_lens_record() {
    NebulaScreenLens r{};
    r.focus_near = 900.0f;
    r.focus_far = 4000.0f;
    r.focus_most = 0.5f;  // past the lens's most
    r.sweep_length = 3.0f;
    r.sweep_keep = 1.5f;
    r.haze_strength = std::numeric_limits<float>::quiet_NaN();
    r.grade_tint[0] = 2.0f;
    r.grade_tint[1] = 1.0f;
    r.grade_tint[2] = 0.5f;
    r.grade_share = 0.25f;
    r.flare = 0.5f;
    r.field_edge[0] = 0.0f;
    r.field_edge[1] = 46.0f / 255.0f;
    r.field_edge[2] = 200.0f / 255.0f;
    r.field_edge[3] = 128.0f / 255.0f;
    r.field_width = 0.015f;
    r.field_inside = 1u;
    r.field_count = 3u;
    for (unsigned n = 0; n < 3u; ++n) {
        r.field_shapes[n].rows[0][0] = r.field_shapes[n].rows[1][1] = r.field_shapes[n].rows[2][2] = 1.0f;
        r.field_shapes[n].radius = 100.0f;
        r.field_shapes[n].least_scale = 1.0f;
        r.field_shapes[n].kind = NEBULA_LENS_SHAPE_SPHERE;
    }
    r.field_shapes[1].kind = 9u;              // no kind the game has
    r.field_shapes[2].least_scale = 0.0f;     // a flat volume
    PostChoices c;
    const float flare_before = c.flare;
    post_lens_of(r, 12.5f, c);
    const PostLens& l = c.lens;
    expect(l.focus_most == 0.05f && l.focus_near == 900.0f && l.focus_far == 4000.0f && l.sweep_length == 0.9f && l.sweep_keep == 0.98f &&
               l.haze_strength == 0.0f && l.clock == 12.5f,
           "the record's numbers held to what the lens takes (a number that is not one is none)");
    expect(std::fabs(pbr_luminance(l.grade_tint) - 1.0f) < 1e-5f && l.grade_tint.x > l.grade_tint.y && l.grade_tint.y > l.grade_tint.z && l.grade_share == 0.25f,
           "the comet's tint at luminance 1, its share kept");
    const float3 edge = pbr_srgb_decode({0.0f, 46.0f / 255.0f, 200.0f / 255.0f}) * (128.0f / 255.0f);
    expect(std::fabs(l.field_glow.z - edge.z) < 1e-6f && std::fabs(l.field_glow.y - edge.y) < 1e-6f && l.field_inside == 1u && l.field_width == 0.015f,
           "the field's edge in linear light by its alpha");
    expect(l.field_count == 1u && l.shapes[0].size.x == 100.0f && l.shapes[0].size.w == static_cast<float>(kLensSphere), "a volume of no kind or no size is left out");
    expect(std::fabs(c.flare - flare_before * 0.5f) < 1e-9f, "the flare by the game's own strength");
    // The beams: the game's colour decoded by its alpha, the air's share the lens's; one of no height, no scale or no width left out.
    NebulaScreenLens beams{};
    beams.beam_count = 4u;
    for (unsigned n = 0; n < 4u; ++n) {
        NebulaLensBeam& from = beams.beams[n];
        from.rows[0][0] = from.rows[1][1] = from.rows[2][2] = 1.0f;
        from.radius_from = 10.0f;
        from.radius_to = 30.0f;
        from.height = 200.0f;
        from.least_scale = 1.0f;
        from.colour[0] = 1.0f;
        from.colour[1] = 169.0f / 255.0f;
        from.colour[2] = 0.0f;
        from.colour[3] = 0.25f;
    }
    beams.beams[1].height = 0.0f;
    beams.beams[2].least_scale = 0.0f;
    beams.beams[3].radius_from = beams.beams[3].radius_to = 0.0f;
    PostChoices bc;
    post_lens_of(beams, 0.0f, bc);
    const float3 hue = pbr_srgb_decode({1.0f, 169.0f / 255.0f, 0.0f}) * 0.25f;
    expect(bc.lens.beam_count == 1u && std::fabs(bc.lens.beams[0].light.y - hue.y) < 1e-6f && bc.lens.beams[0].light.w == kLensBeamAir &&
               bc.lens.beams[0].size.x == 10.0f && bc.lens.beams[0].size.y == 30.0f && bc.lens.beams[0].size.z == 200.0f && lens_entries(bc.lens).size() == 1u,
           "the beams: the colour in linear light by its alpha; a beam of nothing left out"); 
    NebulaScreenLens grey{};
    PostChoices g;
    post_lens_of(grey, 0.0f, g);
    expect(g.lens.grade_share == 0.0f && g.lens.field_count == 0u && g.flare == 0.0f && lens_entries(g.lens).empty(), "an empty record: no lens pass, no flare");
    printf("lens record: focus %.3f, sweep %.2f keep %.2f, tint %.3f %.3f %.3f, %u of 3 volumes\n", l.focus_most, l.sweep_length, l.sweep_keep, l.grade_tint.x,
           l.grade_tint.y, l.grade_tint.z, l.field_count);
}

void the_last_steps() {
    the_exposure();
    the_flare();
    the_displays_show_one_picture();
    a_pixel_of_fire();
    the_sharpening();
    the_interface();
    the_steps();
    the_plan();
    the_focus();
    the_sweep();
    the_haze();
    the_grade();
    the_field();
    the_beams();
    the_lens_plan();
    the_lens_record();
}

}  // namespace pbr_tests
