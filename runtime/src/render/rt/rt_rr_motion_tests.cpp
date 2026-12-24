// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Where a reflection moves, as the denoiser's guides tell it (rt_rr_motion.hlsli, its own text): a scene of one flat mirror and
// one thing it shows, both frames worked out whole beside it. In each frame the eye finds its point on the mirror by following
// the light (the thing's image across the mirror, where the eye's ray to it crosses the mirror), so the true motion of what the
// mirror shows is known without any of the shader's reasoning. Then the shader's text is asked, from what the surface pass
// would have left it.
// The text it replaced put the image past the mirror's point on the ray to that point, which moves as the mirror does: it is
// kept here and must be refused wherever the two differ.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "rt_shader_words.h"

namespace galaxy::pbr {

#include "../../../shaders/rt/rt_rr_motion.hlsli"

namespace {

bool expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
    return ok;
}

// An eye in the world: where it stands and its axes (x right, y up, z back, as the eye's space has them).
struct Eye {
    float3 at;
    float3 x, y, z;
    float3 from_world(float3 p) const {
        const float3 d = p - at;
        return {dot(d, x), dot(d, y), dot(d, z)};
    }
    float3 to_world(float3 e) const { return at + x * e.x + y * e.y + z * e.z; }
};

float3 turned(float3 v, float3 axis, float angle) {  // Rodrigues
    const float c = std::cos(angle), s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0f - c));
}

Eye eye_at(float3 at, float3 to) {
    Eye e;
    e.at = at;
    e.z = normalize(at - to);
    e.x = normalize(cross(float3(0.0f, 1.0f, 0.0f), e.z));
    e.y = cross(e.z, e.x);
    return e;
}

// 1920 x 1080, 50 degrees high: rt_eye_ray's terms.
constexpr float kWide = 1920.0f, kHigh = 1080.0f;
float4 ray_terms() {
    const float half = std::tan(25.0f * 3.14159265f / 180.0f);
    return {2.0f * half * kWide / kHigh / kWide, -half * kWide / kHigh, -2.0f * half / kHigh, half};
}
float2 pixel_of(float3 e) {
    const float4 r = ray_terms();
    return {(e.x / -e.z - r.y) / r.x, (e.y / -e.z - r.w) / r.z};
}

// This frame's eye space to the frame before's: rt_frame.hlsli g_before's rows.
struct Before {
    float4 row[3];
};
Before before_of(const Eye& now, const Eye& then) {
    Before b;
    const float3 axes[3] = {then.x, then.y, then.z};
    const float3 step = now.at - then.at;
    for (int i = 0; i < 3; ++i) {
        b.row[i] = {dot(axes[i], now.x), dot(axes[i], now.y), dot(axes[i], now.z), dot(axes[i], step)};
    }
    return b;
}

struct Plate {  // a flat mirror: a corner, two sides
    float3 corner, u, v;
    float3 normal() const { return normalize(cross(u, v)); }
    Plate moved(float3 by) const { return {corner + by, u, v}; }
    Plate turned_about(float3 pivot, float3 axis, float angle) const {
        return {pivot + turned(corner - pivot, axis, angle), turned(u, axis, angle), turned(v, axis, angle)};
    }
};

float apart(float2 a, float2 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)); }

struct Case {
    Eye now, then;
    Plate mirror, mirror_then;
    float3 thing, thing_then;
};

struct Answer {
    float2 truth, text, old, surface;
    float length = 0.0f;
    bool seen = false;
};

// The thing's image across a plate, in the world.
float3 image_of(const Plate& plate, float3 thing) {
    const float3 n = plate.normal();
    return thing - n * (2.0f * dot(thing - plate.corner, n));
}

Answer ask(const Case& c) {
    Answer a;
    const float4 terms = ray_terms();
    const Before b = before_of(c.now, c.then);
    // The truth: the image in each frame, seen by that frame's eye.
    const float3 image = image_of(c.mirror, c.thing), image_then = image_of(c.mirror_then, c.thing_then);
    const float2 here = pixel_of(c.now.from_world(image));
    a.truth = pixel_of(c.then.from_world(image_then)) - here;
    // What the surface pass leaves: the eye's point on the mirror, its distance, its normal, where that point was.
    const float3 n = c.mirror.normal();
    const float3 way = normalize(image - c.now.at);
    const float t = dot(c.mirror.corner - c.now.at, n) / dot(way, n);
    const float3 on = c.now.at + way * t;
    a.length = length(c.thing - on);
    const float3 local = on - c.mirror.corner;
    const float s1 = dot(local, c.mirror.u) / dot(c.mirror.u, c.mirror.u), s2 = dot(local, c.mirror.v) / dot(c.mirror.v, c.mirror.v);
    const float3 on_then = c.mirror_then.corner + c.mirror_then.u * s1 + c.mirror_then.v * s2;  // the sides stand square
    const float3 at = c.now.from_world(on), at_then = c.then.from_world(on_then);
    a.surface = pixel_of(at_then) - here;
    const float3 look = normalize(at);
    const float3 eye_normal = {dot(n, c.now.x), dot(n, c.now.y), dot(n, c.now.z)};
    // The shader's text, in the order rt_rr_guides.hlsl rr_mirror_motion asks it, the plate's triangle for the pixel's.
    const float3 now_[3] = {c.now.from_world(c.mirror.corner), c.now.from_world(c.mirror.corner + c.mirror.u),
                            c.now.from_world(c.mirror.corner + c.mirror.v)};
    const float3 then_[3] = {c.then.from_world(c.mirror_then.corner), c.then.from_world(c.mirror_then.corner + c.mirror_then.u),
                             c.then.from_world(c.mirror_then.corner + c.mirror_then.v)};
    const float3 seen = rr_before(b.row[0], b.row[1], b.row[2], at + reflect(look, eye_normal) * a.length);
    float2 was;
    float3 stood, faced;
    rr_mirror_before(now_[0], now_[1], now_[2], then_[0], then_[1], then_[2], at, eye_normal, stood, faced);
    a.seen = rr_seen_before(terms, rr_image(seen, stood, faced), was);
    a.text = was - here;
    // The text it replaced (RC11): past the point, on the frame before's ray to it.
    const float3 ray_before = at_then / -at_then.z;
    const float3 old = at_then + normalize(ray_before) * a.length;
    a.old = pixel_of(old) - here;
    return a;
}

const Plate kFloor = {{-400.0f, 0.0f, -900.0f}, {0.0f, 0.0f, 800.0f}, {800.0f, 0.0f, 0.0f}};  // faces up
const float3 kThing = {60.0f, 260.0f, -800.0f};

// The twin of rr_mirror_motion's other way: a mirror at rest, by the camera's rows alone.
float2 at_rest(const Case& c, float length_, float3 thing) {
    const Before b = before_of(c.now, c.then);
    const float3 image = image_of(c.mirror, thing);
    const float3 at_image = c.now.from_world(image);
    (void)length_;
    float2 was;
    rr_seen_before(ray_terms(), rr_before(b.row[0], b.row[1], b.row[2], at_image), was);
    return was - pixel_of(at_image);
}

bool an_eye_that_steps() {
    // The eye steps sideways past a floor that shows a thing over it: the picture in the floor slides over the floor.
    Case c{eye_at({40.0f, 200.0f, 300.0f}, {40.0f, 0.0f, -400.0f}), eye_at({0.0f, 200.0f, 300.0f}, {0.0f, 0.0f, -400.0f}), kFloor, kFloor, kThing, kThing};
    const Answer a = ask(c);
    bool ok = expect(a.seen && apart(a.text, a.truth) < 0.02f, "an eye that steps past a still mirror: the picture's own motion");
    ok &= expect(apart(at_rest(c, a.length, c.thing), a.truth) < 0.02f, "the camera's rows alone say the same of a mirror at rest");
    ok &= expect(apart(a.truth, a.surface) > 5.0f, "the picture and the floor move differently there (the case tells them apart)");
    ok &= expect(apart(a.old, a.surface) < 0.05f && apart(a.old, a.truth) > 5.0f, "the old text moved it as the floor: refused");
    // A step forward and a turn together.
    c.then = eye_at({-20.0f, 215.0f, 340.0f}, {-60.0f, 20.0f, -400.0f});
    const Answer f = ask(c);
    ok &= expect(f.seen && apart(f.text, f.truth) < 0.02f && apart(f.old, f.truth) > 1.0f, "a step and a turn together");
    // The twin: an eye that only turns sees mirror and picture move alike, and both texts are right.
    c.then = c.now;
    c.then.x = turned(c.now.x, c.now.y, 0.02f);
    c.then.z = turned(c.now.z, c.now.y, 0.02f);
    const Answer t = ask(c);
    ok &= expect(t.seen && apart(t.text, t.truth) < 0.02f && apart(t.old, t.truth) < 0.02f, "an eye that only turns: no slide to find");
    return ok;
}

bool a_mirror_that_moves() {
    const Eye eye = eye_at({40.0f, 200.0f, 300.0f}, {40.0f, 0.0f, -400.0f});
    const Eye stepped = eye_at({10.0f, 205.0f, 310.0f}, {0.0f, 0.0f, -400.0f});
    const float3 up = {0.0f, 1.0f, 0.0f}, middle = {0.0f, 0.0f, -500.0f};
    bool ok = true;
    for (const Eye& then : {eye, stepped}) {
        // A platform rising 12 units a frame: the picture moves twice as far as the plane does.
        const Answer rise = ask({eye, then, kFloor, kFloor.moved({0.0f, -12.0f, 0.0f}), kThing, kThing});
        ok &= expect(rise.seen && apart(rise.text, rise.truth) < 0.05f && apart(rise.old, rise.truth) > 3.0f, "a rising platform");
        // One sliding in its own plane shows the same picture: only the eye moves it.
        const Answer slide = ask({eye, then, kFloor, kFloor.moved({30.0f, 0.0f, 0.0f}), kThing, kThing});
        ok &= expect(slide.seen && apart(slide.text, slide.truth) < 0.05f, "a platform sliding along its own plane");
        ok &= expect(apart(slide.truth, slide.surface) > 5.0f && apart(slide.old, slide.truth) > 5.0f, "its picture does not slide with it");
        // A saucer turning about its own axis, as the last.
        const Answer spin = ask({eye, then, kFloor, kFloor.turned_about(middle, up, 0.08f), kThing, kThing});
        ok &= expect(spin.seen && apart(spin.text, spin.truth) < 0.05f && apart(spin.old, spin.truth) > 3.0f, "a turning saucer");
        // A plate that tilts: the picture swings by twice the angle.
        const Answer tilt = ask({eye, then, kFloor, kFloor.turned_about(middle, {1.0f, 0.0f, 0.0f}, 0.03f), kThing, kThing});
        ok &= expect(tilt.seen && apart(tilt.text, tilt.truth) < 0.05f && apart(tilt.old, tilt.truth) > 3.0f, "a tilting plate");
    }
    return ok;
}

bool the_open_sky() {
    // A ray that met nothing: its image far off moves with the eye's turn, and a step leaves it.
    const Eye now = eye_at({40.0f, 200.0f, 300.0f}, {40.0f, 0.0f, -400.0f});
    Eye then = now;
    then.at = now.at + float3(40.0f, 0.0f, 0.0f);
    const float3 look = normalize(float3(0.1f, -0.2f, -1.0f));
    const float3 far_ = look * kRrFarImage;
    const auto moved = [&](const Eye& was_) {
        const Before b = before_of(now, was_);
        float2 was;
        rr_seen_before(ray_terms(), rr_before(b.row[0], b.row[1], b.row[2], far_), was);
        return was - pixel_of(far_);
    };
    const float2 stepped = moved(then);
    bool ok = expect(apart(stepped, {0.0f, 0.0f}) < 0.6f, "a step of 40 units leaves the sky's picture where it is");
    then.x = turned(now.x, now.y, 0.02f);
    then.z = turned(now.z, now.y, 0.02f);
    ok &= expect(apart(moved(then), {0.0f, 0.0f}) > 15.0f, "a turn moves it: never a motion of 0");
    return ok;
}

bool the_lobe_widens() {
    bool ok = expect(rr_mirror_share(0.0f) == 1.0f && rr_mirror_share(1.0f) == 0.0f, "a mirror's picture is all its own, chalk's the face's");
    float last = 1.0f;
    for (int i = 1; i <= 20; ++i) {
        const float share = rr_mirror_share(static_cast<float>(i) / 20.0f);
        ok &= expect(share <= last && share >= 0.0f, "wider lobes stay more with the face");
        last = share;
    }
    return ok;
}

// A rough floor's rays: every other one meets a wall 80 units on, the rest nothing (65504). By each ray's own length the picture's
// motion jumps from pixel to pixel; taken together it does not, and a mirror's is left as it was.
bool a_rough_face_does_not_flicker() {
    const float eye = 600.0f, none = 65504.0f;
    const auto motion = [&](float way) { return 12.0f * eye / (eye + way); };  // pixels, for a step across the look
    const auto taken = [&](float own, float held) {
        const float mean = 0.5f * (rr_parallax(eye, 80.0f, none) + rr_parallax(eye, none, none));
        return rr_parallax_way(eye, lerp(rr_parallax(eye, own, none), mean, held), none);
    };
    const float rough = rr_lobe_held(0.5f), mirror = rr_lobe_held(0.05f);
    bool ok = expect(rough == 1.0f && rr_lobe_held(0.25f) == 1.0f && mirror == 0.0f, "a rough face takes its rays together, polished brass (0.25) too, a mirror its own");
    const float before = std::fabs(motion(80.0f) - motion(none)), after = std::fabs(motion(taken(80.0f, rough)) - motion(taken(none, rough)));
    ok &= expect(before > 10.0f && after < 0.01f, "a miss beside a hit: ten pixels apart by the rays' own lengths, none taken together");
    const float middle = motion(taken(80.0f, rough));
    ok &= expect(std::fabs(middle - 0.5f * (motion(80.0f) + motion(none))) < 0.1f, "and its motion is the middle of theirs");
    // The mean of the lengths themselves is the misses' alone: refused.
    ok &= expect(std::fabs(motion(0.5f * (80.0f + none)) - middle) > 4.0f, "a mean of lengths would be the miss's motion");
    ok &= expect(std::fabs(taken(80.0f, mirror) - 80.0f) < 0.05f && taken(none, mirror) == none, "a mirror's lengths are its own");
    float last = 0.0f;
    for (int i = 0; i <= 100; ++i) {
        const float held = rr_lobe_held(static_cast<float>(i) / 100.0f);
        ok &= expect(held >= last && held - last < 0.2f, "no step in it as the face roughens");
        last = held;
    }
    return ok;
}

// The upscaler moves each frame's picture by a part of a pixel, and the eye rays with it. A motion found through them holds the
// step between the two; what DLSS is given does not.
bool the_jitter_is_no_motion() {
    const auto jittered = [](float2 by) {
        float4 r = ray_terms();
        r.y -= by.x * r.x;
        r.w -= by.y * r.z;
        return r;
    };
    const float2 steps[][2] = {{{-0.25f, 0.1667f}, {0.375f, -0.3889f}}, {{0.4375f, -0.4f}, {-0.4375f, 0.4f}}, {{0.0f, 0.0f}, {0.0f, 0.0f}}};
    const Eye then = eye_at({0.0f, 300.0f, 900.0f}, {0.0f, 0.0f, 0.0f}), there = eye_at({40.0f, 310.0f, 880.0f}, {15.0f, 0.0f, 0.0f});
    bool ok = true;
    for (const Eye& now : {then, there}) {
        const Before b = before_of(now, then);
        for (const auto& s : steps) {
            const float4 ray = jittered(s[0]), ray_before = jittered(s[1]);
            for (const float3 at : {float3(0.0f, 0.0f, -900.0f), float3(-420.0f, 160.0f, -700.0f), float3(900.0f, -300.0f, -4000.0f)}) {
                const float2 pixel = {(at.x / -at.z - ray.y) / ray.x, (at.y / -at.z - ray.w) / ray.z};
                const float3 before = rr_before(b.row[0], b.row[1], b.row[2], at);
                float2 was;
                ok &= expect(rr_seen_before(ray_before, before, was), "the case is before the eye");
                const float2 found = was - pixel, step = rr_jitter_step(ray, ray_before), told = found - step;
                const float2 truth = pixel_of(before) - pixel_of(at);
                ok &= expect(apart(told, truth) < 0.005f, "the motion without either frame's jitter");
                ok &= expect(apart(step, {s[1].x - s[0].x, s[1].y - s[0].y}) < 0.005f, "and what is left out is the jitter's step");
            }
        }
    }
    return ok;
}

// Water from straight above to along its face (Schlick, 1.333): its share of the guides starts at none, ends at all and never takes a step; a length goes over by how far
// it moves its image, from the floor's own ray to none at all. The switch at a half it had is refused.
bool a_clear_layer_comes_in_slowly() {
    const float eye = 900.0f, none = 65504.0f, own = 120.0f;
    const auto between = [&](float over) { return rr_parallax_way(eye, rr_parallax(eye, own, none) * (1.0f - over), none); };
    float last = 0.0f, step = 0.0f, hard = 0.0f, motion = 1.0f / (eye + own), jump = 0.0f;
    for (int i = 0; i <= 900; ++i) {
        const float c = std::cos(static_cast<float>(i) * 0.1f * 3.14159265f / 180.0f);
        const auto f = [](float cosine) { return 0.0204f + 0.9796f * std::pow(1.0f - cosine, 5.0f); };
        const float over = rr_layer_share(f(c)), moves = 1.0f / (eye + between(over));
        step = std::max(step, std::fabs(over - last));
        jump = std::max(jump, std::fabs(moves - motion) * (eye + own));
        hard = std::max(hard, std::fabs((f(c) >= 0.5f ? 1.0f : 0.0f) - (i > 0 && f(std::cos(static_cast<float>(i - 1) * 0.1f * 3.14159265f / 180.0f)) >= 0.5f ? 1.0f : 0.0f)));
        last = over;
        motion = moves;
    }
    bool ok = expect(rr_layer_share(0.0204f) == 0.0f && last == 1.0f && rr_layer_share(0.5f) == 0.5f, "none from above, all along the face");
    ok &= expect(step < 0.03f && jump < 0.03f && hard == 1.0f, "a tenth of a degree changes the guides by three parts in a hundred at most");
    return ok & expect(std::fabs(between(0.0f) - own) < 0.01f && between(1.0f) == none, "the floor's own length, and the sky's");
}

// A round rim's picture against a flat mirror's and the rim's own motion, worked out by the law of reflection: a round bar of any thickness, the eye going by it, a
// thing across the room. How far the bar turns within a pixel says how near its picture keeps to it.
bool a_narrow_rim_keeps_its_picture() {
    const float eye = 600.0f, step = 20.0f, pixel = ray_terms().x;
    const float2 thing = {500.0f, 700.0f};
    bool ok = true;
    float worst = 0.0f, least_flat = 1e9f;
    for (const float turn : {0.01f, 0.02f, 0.03f, 0.06f, 0.2f}) {
        float radius = 100.0f;
        float where = 0.0f;
        // Where the bar shows the thing to an eye at `x`: the ways to both as far from its normal, one on each side.
        const auto shown = [&](float x) {
            const float2 from = {x, eye};
            float a = std::atan2(from.x, from.y), b = std::atan2(thing.x, thing.y);
            for (int i = 0; i < 60; ++i) {
                const float m = 0.5f * (a + b);
                const float2 n = {std::sin(m), std::cos(m)}, on = n * radius, to = from - on, way = thing - on;
                const float leans = (n.x * to.y - n.y * to.x) / std::sqrt(to.x * to.x + to.y * to.y) + (n.x * way.y - n.y * way.x) / std::sqrt(way.x * way.x + way.y * way.y);
                (leans > 0.0f ? b : a) = m;
            }
            return 0.5f * (a + b);
        };
        for (int i = 0; i < 20; ++i) {  // as thick as makes it turn so far within a pixel there
            where = shown(0.0f);
            const float2 on = {std::sin(where) * radius, std::cos(where) * radius};
            const float2 to = float2{0.0f, eye} - on;
            const float away = std::sqrt(to.x * to.x + to.y * to.y), facing = (std::sin(where) * to.x + std::cos(where) * to.y) / away;
            radius = pixel * away / (turn * facing);
        }
        const auto seen_at = [&](float x, float2 p) { return (p.x - x) / (eye - p.y) / pixel; };
        const auto on_bar = [&](float m) { return float2{std::sin(m) * radius, std::cos(m) * radius}; };
        const float2 on = on_bar(where), n = {std::sin(where), std::cos(where)};
        const float here = seen_at(0.0f, on), truth = seen_at(step, on_bar(shown(step))) - here, face = seen_at(step, on) - here;
        const float across = dot(float3(thing.x - on.x, thing.y - on.y, 0.0f), float3(n.x, n.y, 0.0f));
        const float flat = seen_at(step, thing - n * (2.0f * across)) - here, share = rr_turn_share(turn);
        const float by_face = std::fabs(truth - face), by_flat = std::fabs(truth - flat), told = std::fabs(truth - (face + (flat - face) * share));
        std::printf("a rim turning by %.2f a pixel: its picture is %.2f pixels off the rim's own motion, %.1f off a flat mirror's, share %.2f\n", turn, by_face, by_flat, share);
        if (turn >= 0.03f) {
            worst = std::max(worst, told);
            least_flat = std::min(least_flat, by_flat);
        }
        ok &= expect(by_face < 0.1f * by_flat, "a narrow rim's picture goes with the rim");
    }
    return ok & expect(worst < 0.6f && least_flat > 10.0f && rr_turn_share(0.01f) == 1.0f && rr_turn_share(1.0f) == 0.0f, "and is told so; as a flat mirror's it was looked for far off");
}

// The bed under still water, seen from two eyes (rr_seen_under, rr_seen_through): in each the way of the light from the bed's point to the eye is worked out whole by
// halvings, in doubles. The place told is that one to a twentieth of a pixel, from a hand over the water to far out, at every slant, looking into water and out of it;
// an eye at rest is given its own pixel. The water's own motion, which the memory went by, is pixels off.
bool a_bed_is_seen_through_its_water() {
    const float3 up = {0.0f, 1.0f, 0.0f};
    float worst = 0.0f, rest = 0.0f, by_surface = 0.0f;
    int seen = 0, thrown = 0;
    for (const float ior : {1.333f, 0.75f}) {
        for (const float high : {30.0f, 200.0f, 900.0f, 4000.0f}) {
            for (const float out : {10.0f, 300.0f, 2000.0f, 9000.0f}) {
                for (const float deep : {5.0f, 60.0f, 400.0f}) {
                    for (int step = 0; step < 4; ++step) {
                        const float3 aim = {0.3f * out, 0.0f, -out};
                        const Eye now = eye_at({0.0f, high, 0.0f}, aim);
                        const float3 went = step == 0   ? float3(0.0f, 0.0f, 0.0f)
                                            : step == 1 ? float3(14.0f, 0.0f, 0.0f)
                                            : step == 2 ? float3(0.0f, 9.0f, -20.0f)
                                                        : float3(-30.0f, -6.0f, 25.0f);
                        const Eye then = eye_at(now.at + went, aim + went * 0.5f);
                        const float3 on = now.from_world(aim), look = normalize(on), n = now.from_world(now.at + up);
                        bool through = false;
                        const float3 bed = rr_seen_under(on, look, n, deep, ior, through);
                        const float slant = 1.0f + dot(look, n) * dot(look, n) * -1.0f;
                        if (!through) {
                            thrown += slant > ior * ior * 0.999f ? 1 : 1000;
                            continue;
                        }
                        const float3 under = bed - on, lateral = under - n * dot(under, n);
                        const float3 bed_world = now.to_world(bed), on_then = then.from_world(aim), n_then = then.from_world(then.at + up);
                        const float3 told = rr_seen_through(on_then, n_then, then.from_world(bed_world), ior, length(lateral));
                        // The way worked out whole.
                        const double h = then.at.y, d = -static_cast<double>(bed_world.y), dx = bed_world.x - then.at.x, dz = bed_world.z - then.at.z, far_ = std::sqrt(dx * dx + dz * dz);
                        double a = 0.0, b = far_;
                        for (int k = 0; k < 80; ++k) {
                            const double m = 0.5 * (a + b), l = far_ - m;
                            (m / std::sqrt(m * m + h * h) > ior * l / std::sqrt(l * l + d * d) ? b : a) = m;
                        }
                        const double share = 0.5 * (a + b) / far_;
                        const float3 truth = {static_cast<float>(then.at.x + dx * share), 0.0f, static_cast<float>(then.at.z + dz * share)};
                        const float2 is = pixel_of(then.from_world(truth)), says = pixel_of(told), surface = pixel_of(on_then);
                        const float off = std::hypot(says.x - is.x, says.y - is.y);
                        worst = std::max(worst, off);
                        if (step == 0) {
                            rest = std::max(rest, std::hypot(says.x - surface.x, says.y - surface.y));
                        } else {
                            by_surface = std::max(by_surface, std::hypot(surface.x - is.x, surface.y - is.y));
                        }
                        ++seen;
                    }
                }
            }
        }
    }
    std::printf("a bed through its water: %d looks, at the worst %.4f pixels off, %.4f at rest; the water's own motion up to %.0f off; thrown back %d\n", seen, worst, rest, by_surface, thrown);
    bool ok = expect(worst < 0.05f && rest < 0.05f && by_surface > 20.0f && seen > 200 && thrown > 0 && thrown < 1000, "the bed is found where the eye saw it");
    // Clear water shows its bed, thick water its own light from near the surface; between them it only falls.
    float last = 1000.0f;
    for (int k = 0; k <= 100; ++k) {
        const float is = rr_light_deep(100.0f, 1.0f - 0.01f * static_cast<float>(k));
        ok &= is <= last && is > 0.0f;
        last = is;
    }
    return ok & expect(std::fabs(rr_light_deep(100.0f, 1.0f) - 100.0f) < 0.1f && last < 10.0f, "the light of a thick water stands near its surface");
}

// A sea's own waves do not cost it its memory (rr_on_water): crests 20 units high on a swell of 300, seen from low and high, read at the places beside a pixel's
// own; a pool a storey under it, or a fall's face at its rim, is another water. The rule it replaced, two hundredths and a unit along the eye's ray and 26 degrees
// of its facing, lost it.
bool a_wave_is_its_own_sea() {
    const float turn = 6.2831853f / 300.0f, tall = 10.0f;
    const auto rise = [&](float x, float z) { return tall * std::sin(turn * x) * std::cos(0.7f * turn * z); };
    const auto facing = [&](float x, float z) {
        return normalize(float3(-tall * turn * std::cos(turn * x) * std::cos(0.7f * turn * z), 1.0f, 0.7f * tall * turn * std::sin(turn * x) * std::sin(0.7f * turn * z)));
    };
    int asked = 0, kept = 0, old = 0, other = 0;
    for (const float high : {60.0f, 200.0f, 800.0f}) {
        for (int k = 0; k < 400; ++k) {
            const float x = 7.3f * static_cast<float>(k % 20), z = -200.0f - 11.7f * static_cast<float>(k);
            const float3 eye = {0.0f, high, 0.0f}, on = float3(x, rise(x, z), z) - eye, n = facing(x, z);
            for (const float2 by : {float2{12.0f, 0.0f}, float2{0.0f, 30.0f}, float2{-25.0f, -40.0f}}) {
                const float3 there = float3(x + by.x, rise(x + by.x, z + by.y), z + by.y) - eye, faces = facing(x + by.x, z + by.y);
                ++asked;
                kept += rr_on_water(there, faces, on, n, length(on)) ? 1 : 0;
                // Along the ray: how far the pixel there was, against where the pixel's own plane says.
                const float along = dot(normalize(there), n), away = dot(on, n) / along;
                old += along < 0.0f && std::fabs(length(there) - away) < 0.02f * away + 1.0f && dot(faces, n) >= 0.9f ? 1 : 0;
                other += rr_on_water(there - float3(0.0f, 0.1f * length(on) + 60.0f, 0.0f), faces, on, n, length(on)) || rr_on_water(there, float3(1.0f, 0.0f, 0.0f), on, n, length(on)) ? 1 : 0;
            }
        }
    }
    std::printf("a sea's waves: %d of %d places keep their memory, %d by the old rule; another water taken for it %d times\n", kept, asked, old, other);
    return expect(kept == asked && old < asked * 9 / 10 && other == 0, "a wave is its own sea's");
}

bool what_cannot_be_seen() {
    float2 was = {7.0f, 7.0f};
    bool ok = expect(!rr_seen_before(ray_terms(), {0.0f, 0.0f, 5.0f}, was) && was.x == 0.0f && was.y == 0.0f, "nothing is seen behind the eye");
    const float3 zero = {0.0f, 0.0f, 0.0f}, way = {0.0f, 1.0f, 0.0f};
    const float3 kept = rr_carried(zero, zero, zero, zero, zero, zero, way);
    ok &= expect(kept.x == way.x && kept.y == way.y && kept.z == way.z, "a triangle of no area carries nothing");
    return ok;
}

}  // namespace
}  // namespace galaxy::pbr

int main() {
    using namespace galaxy::pbr;
    const bool steps = an_eye_that_steps(), moves = a_mirror_that_moves(), sky = the_open_sky(), lobe = the_lobe_widens(),
               unseen = what_cannot_be_seen(), rough = a_rough_face_does_not_flicker(),
               still = the_jitter_is_no_motion(), layer = a_clear_layer_comes_in_slowly(),
               rim = a_narrow_rim_keeps_its_picture(), bed = a_bed_is_seen_through_its_water(), wave = a_wave_is_its_own_sea();
    const bool ok = steps && moves && sky && lobe && unseen && rough && still && layer && rim && bed && wave;
    std::puts(ok ? "reflection motion tests passed" : "reflection motion tests FAILED");
    return ok ? 0 : 1;
}
