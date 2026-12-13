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
#include "pbr_tests.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <optional>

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

}  // namespace

void the_last_steps() {
    the_exposure();
    the_flare();
    the_displays_show_one_picture();
    a_pixel_of_fire();
    the_sharpening();
    the_interface();
    the_steps();
    the_plan();
}

}  // namespace pbr_tests
