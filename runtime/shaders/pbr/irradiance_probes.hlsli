// SPDX-License-Identifier: GPL-3.0-only
// A stage's baked light at a point (galaxy/render/pbr/irradiance_probes.h, which includes this text too): the eight probes
// about it, each by its nearness, by how far it stands before the face, and by whether the ground is between, which its own
// map of distances says (Chebyshev's bound: Majercik et al. 2019). crates/nebula-import/src/cook/probe_bake.rs lays the file
// out and has the same look-up for its bounces, step for step; the golden file holds the two together.
//
// `Store` is the file's bytes as they lie: `uint word(uint at)` and `uint4 four(uint at)`, `at` in words.
#ifndef PBR_IRRADIANCE_PROBES_HLSLI
#define PBR_IRRADIANCE_PROBES_HLSLI

#ifndef PBR_LOOP
#define PBR_LOOP [loop]
#endif

static const uint kProbeHead = 40u;         // words
static const uint kProbeOpen = 32u;
static const uint kProbeRecord = 8u;
static const uint kProbeDepth = 32u;
static const uint kProbeOcta = 8u;          // texels a side of a probe's map of distances
static const uint kProbeNoBrick = 0xFFFFu;
static const float kProbeBias = 0.3f;       // of a spacing: how far off its face a point is looked up
static const float kProbeReach = 3.4641016f;  // spacings: the farthest a distance says

// What a point's light is: over pi, for a face of one bearing (cd/m2), how much of it the stage's bodies give (the rest is
// the sky's and the ground's own), and how much of it the probes say (the rest is the open's).
struct PbrProbeLight {
    float3 light;
    float bodies;
    float held;
};

// One of the two lattices, and where its bricks' numbers start (a count of sixteen-bit words).
struct PbrProbeLevel {
    float3 origin;
    float spacing;
    uint across;
    uint down;
    uint deep;
    uint first;
};
struct PbrProbeField {
    PbrProbeLevel close;
    PbrProbeLevel wide;
    uint records;  // words
    uint depths;
};

template <typename Store>
PbrProbeLevel pbr_probe_level(Store store, uint at, uint first) {
    const uint4 a = store.four(at);
    const uint4 b = store.four(at + 4u);
    PbrProbeLevel l;
    l.origin = float3(asfloat(a.x), asfloat(a.y), asfloat(a.z));
    l.spacing = asfloat(a.w);
    l.across = b.x;
    l.down = b.y;
    l.deep = b.z;
    l.first = first;
    return l;
}
template <typename Store>
PbrProbeField pbr_probe_field(Store store) {
    PbrProbeField f;
    f.close = pbr_probe_level(store, 8u, 0u);
    const uint second = f.close.across * f.close.down * f.close.deep;
    f.wide = pbr_probe_level(store, 16u, second);
    const uint cells = second + f.wide.across * f.wide.down * f.wide.deep;
    f.records = (kProbeHead + (cells + 1u) / 2u + 3u) / 4u * 4u;
    f.depths = f.records + (store.word(15u) + store.word(23u)) * 64u * kProbeRecord;
    return f;
}

inline float3 pbr_probe_colour(uint w) {
    const float unit_ = exp2(float(w >> 27) - 24.0f);
    return float3(float(w & 511u), float((w >> 9) & 511u), float((w >> 18) & 511u)) * unit_;
}
inline float pbr_probe_byte(uint w, uint k) { return float((w >> (8u * k)) & 255u) * (1.0f / 255.0f); }
// A signed byte over 127; none is -128.
inline float pbr_probe_signed(uint w, uint k) {
    const uint b = (w >> (8u * k)) & 255u;
    return (float(b) - (b > 127u ? 256.0f : 0.0f)) * (1.0f / 127.0f);
}

// The harmonics of the first and second order at a bearing, each times what its order counts for in a face's light.
struct PbrProbeLobe {
    float4 a;
    float4 b;
};
inline PbrProbeLobe pbr_probe_lobe(float3 n) {
    const float r3 = 1.7320508f;
    PbrProbeLobe l;
    l.a = float4(2.0f * n.x, 2.0f * n.y, 2.0f * n.z, 1.25f * (r3 * n.x * n.y));
    l.b = float4(1.25f * (r3 * n.y * n.z), 1.25f * (1.5f * n.z * n.z - 0.5f), 1.25f * (r3 * n.x * n.z),
                 1.25f * (0.5f * r3 * (n.x * n.x - n.y * n.y)));
    return l;
}
// A bearing's place on the octahedral map, 0 to 1.
inline float2 pbr_probe_octa(float3 d) {
    const float over = 1.0f / max(abs(d.x) + abs(d.y) + abs(d.z), 1e-20f);
    const float x = d.x * over, y = d.y * over;
    const float fx = (1.0f - abs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
    const float fy = (1.0f - abs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
    return float2((d.z >= 0.0f ? x : fx) * 0.5f + 0.5f, (d.z >= 0.0f ? y : fy) * 0.5f + 0.5f);
}
// A texel past the map's edge is where the sphere goes on.
inline uint pbr_probe_texel(int x, int y) {
    const int last = int(kProbeOcta) - 1;
    const bool past_x = x < 0 || x > last;
    const int ax = past_x ? (x < 0 ? 0 : last) : x;
    const int ay = past_x ? last - y : y;
    const bool past_y = ay < 0 || ay > last;
    const int bx = past_y ? last - ax : ax;
    const int by = past_y ? (ay < 0 ? 0 : last) : ay;
    return uint(by) * kProbeOcta + uint(bx);
}
template <typename Store>
float2 pbr_probe_pair(Store store, uint map, uint texel) {
    const uint w = store.word(map + texel / 2u) >> (16u * (texel & 1u));
    return float2(pbr_probe_byte(w, 0u), pbr_probe_byte(w, 1u));
}
// The mean distance from a probe along `d` and its spread, over the reach, the four texels about it mixed.
template <typename Store>
float2 pbr_probe_distance(Store store, uint map, float3 d) {
    const float2 p = pbr_probe_octa(d);
    const float u = p.x * float(kProbeOcta) - 0.5f, v = p.y * float(kProbeOcta) - 0.5f;
    const int x = int(floor(u)), y = int(floor(v));
    const float2 top = lerp(pbr_probe_pair(store, map, pbr_probe_texel(x, y)), pbr_probe_pair(store, map, pbr_probe_texel(x + 1, y)), u - floor(u));
    const float2 low = lerp(pbr_probe_pair(store, map, pbr_probe_texel(x, y + 1)), pbr_probe_pair(store, map, pbr_probe_texel(x + 1, y + 1)), u - floor(u));
    return lerp(top, low, v - floor(v));
}

// The number of the probe at a place of a lattice; kNoProbe where there is none.
static const uint kNoProbe = 0xFFFFFFFFu;
template <typename Store>
uint pbr_probe_number(Store store, PbrProbeLevel l, int x, int y, int z) {
    uint number = kNoProbe;
    if (x >= 0 && y >= 0 && z >= 0 && uint(x) < 4u * l.across && uint(y) < 4u * l.down && uint(z) < 4u * l.deep) {
        const uint cell = l.first + ((uint(z) >> 2) * l.down + (uint(y) >> 2)) * l.across + (uint(x) >> 2);
        const uint brick = (store.word(kProbeHead + cell / 2u) >> (16u * (cell & 1u))) & 0xFFFFu;
        if (brick != kProbeNoBrick) {
            number = brick * 64u + ((uint(x) & 3u) | ((uint(y) & 3u) << 2) | ((uint(z) & 3u) << 4));
        }
    }
    return number;
}

// The light of a place, its probes mixed: of each colour the mean and, over it, what the first four harmonics and the
// other four add, each times what it is of the light. A face of any bearing is one sum from here (pbr_probe_face), so a
// surface and its mirrors gather once.
struct PbrProbeHeld {
    float3 mean;
    float4 red_a;
    float4 red_b;
    float4 green_a;
    float4 green_b;
    float4 blue_a;
    float4 blue_b;
    float bodies;
    float held;
};
inline float4 pbr_probe_four(uint w, float by) {
    return float4(pbr_probe_signed(w, 0u) * by, pbr_probe_signed(w, 1u) * by, pbr_probe_signed(w, 2u) * by, pbr_probe_signed(w, 3u) * by);
}
// Adds a record for a share of the place.
inline PbrProbeHeld pbr_probe_add(PbrProbeHeld h, uint4 a, uint4 b, float share) {
    const float3 mean = pbr_probe_colour(a.x) * share;
    h.mean = h.mean + mean;
    h.red_a = h.red_a + pbr_probe_four(a.y, mean.x);
    h.red_b = h.red_b + pbr_probe_four(a.z, mean.x);
    h.green_a = h.green_a + pbr_probe_four(a.w, mean.y);
    h.green_b = h.green_b + pbr_probe_four(b.x, mean.y);
    h.blue_a = h.blue_a + pbr_probe_four(b.y, mean.z);
    h.blue_b = h.blue_b + pbr_probe_four(b.z, mean.z);
    h.bodies += pbr_probe_byte(b.w, 0u) * share;
    return h;
}
inline PbrProbeHeld pbr_probe_none() {
    const float4 zero = float4(0.0f, 0.0f, 0.0f, 0.0f);
    PbrProbeHeld h;
    h.mean = float3(0.0f, 0.0f, 0.0f);
    h.red_a = zero;
    h.red_b = zero;
    h.green_a = zero;
    h.green_b = zero;
    h.blue_a = zero;
    h.blue_b = zero;
    h.bodies = 0.0f;
    h.held = 0.0f;
    return h;
}
// A face's light, never less than none.
inline float3 pbr_probe_face(PbrProbeHeld h, float3 n) {
    const PbrProbeLobe l = pbr_probe_lobe(n);
    return max(h.mean + float3(dot(h.red_a, l.a) + dot(h.red_b, l.b), dot(h.green_a, l.a) + dot(h.green_b, l.b), dot(h.blue_a, l.a) + dot(h.blue_b, l.b)),
               float3(0.0f, 0.0f, 0.0f));
}

// The weight of a lattice's k-th probe about a point looked up from `off`, 0 where there is none.
struct PbrProbeOne {
    uint probe;
    float weight;
    float nearness;
};
template <typename Store>
PbrProbeOne pbr_probe_one(Store store, PbrProbeField f, PbrProbeLevel l, uint k, float3 at, float3 off, float3 n) {
    const float3 grid = (off - l.origin) * (1.0f / l.spacing);
    const float3 first = float3(floor(grid.x), floor(grid.y), floor(grid.z));
    const float3 part = grid - first;
    const uint dx = k & 1u, dy = (k >> 1) & 1u, dz = k >> 2;
    const float3 place = float3(first.x + float(dx), first.y + float(dy), first.z + float(dz));
    PbrProbeOne o;
    o.probe = pbr_probe_number(store, l, int(clamp(place.x, -8.0f, 1e6f)), int(clamp(place.y, -8.0f, 1e6f)), int(clamp(place.z, -8.0f, 1e6f)));
    o.weight = 0.0f;
    o.nearness = 0.0f;
    if (o.probe != kNoProbe) {
        const float reach = kProbeReach * l.spacing;
        o.nearness = (dx == 1u ? part.x : 1.0f - part.x) * (dy == 1u ? part.y : 1.0f - part.y) * (dz == 1u ? part.z : 1.0f - part.z);
        const float3 from = l.origin + place * l.spacing;
        // A probe behind the face counts for little, and the turn from one to the other is soft.
        const float3 to = from - at;
        const float before = 0.5f * (dot(to, n) / max(sqrt(dot(to, to)), 1e-20f)) + 0.5f;
        const float3 way = off - from;
        const float far_ = sqrt(dot(way, way));
        const float2 seen = pbr_probe_distance(store, f.depths + o.probe * kProbeDepth, way * (1.0f / max(far_, 1e-6f)));
        const float blur = max(seen.y * reach, reach / 255.0f);
        const float past = max(far_ - seen.x * reach, 0.0f);
        const float open_ = blur * blur / (blur * blur + past * past);
        const float worth = pbr_probe_byte(store.word(f.records + o.probe * kProbeRecord + 7u), 1u);
        float weight = (before * before + 0.2f) * max(open_ * open_ * open_, 1e-4f) * worth;
        // Under a fifth of the light of one, a weight falls off faster: light does not come through a wall by little.
        weight = weight < 0.2f ? weight * weight * weight * 25.0f : weight;
        o.weight = weight * o.nearness;
    }
    return o;
}

// The light of a place for a face there that looks along `n`, seen along `view` (toward the eye): the close lattice's,
// where its bricks end the wide one's, and past that the open's.
template <typename Store>
PbrProbeHeld pbr_probe_gather(Store store, PbrProbeField f, float3 at, float3 n, float3 view) {
    const float3 way = (n * 0.2f + view * 0.8f) * kProbeBias;
    PbrProbeHeld h = pbr_probe_none();
    PBR_LOOP for (uint level = 0u; level < 2u && h.held < 1.0f; ++level) {
        PbrProbeLevel l = f.close;
        if (level == 1u) {
            l = f.wide;
        }
        const float3 off = at + way * l.spacing;
        float whole = 0.0f;
        float near_ = 0.0f;
        PbrProbeHeld own = pbr_probe_none();
        PBR_LOOP for (uint k = 0u; k < 8u; ++k) {
            const PbrProbeOne one = pbr_probe_one(store, f, l, k, at, off, n);
            if (one.weight > 0.0f) {
                own = pbr_probe_add(own, store.four(f.records + one.probe * kProbeRecord), store.four(f.records + one.probe * kProbeRecord + 4u), one.weight);
            }
            whole += one.weight;
            near_ += one.nearness;
        }
        // The probes' mean, for as much of what is left as they stand about the point.
        const float share = whole > 0.0f ? (1.0f - h.held) * min(near_, 1.0f) : 0.0f;
        const float by = whole > 0.0f ? share / whole : 0.0f;
        h.mean = h.mean + own.mean * by;
        h.red_a = h.red_a + own.red_a * by;
        h.red_b = h.red_b + own.red_b * by;
        h.green_a = h.green_a + own.green_a * by;
        h.green_b = h.green_b + own.green_b * by;
        h.blue_a = h.blue_a + own.blue_a * by;
        h.blue_b = h.blue_b + own.blue_b * by;
        h.bodies += own.bodies * by;
        h.held += share;
    }
    if (h.held < 1.0f) {
        h = pbr_probe_add(h, store.four(kProbeOpen), store.four(kProbeOpen + 4u), 1.0f - h.held);
    }
    return h;
}
// What the open gives, with nothing about.
template <typename Store>
PbrProbeHeld pbr_probe_open(Store store) {
    return pbr_probe_add(pbr_probe_none(), store.four(kProbeOpen), store.four(kProbeOpen + 4u), 1.0f);
}

// What a pass keeps of a place's light for the pixels about it: eight words, the three means in sixteen bits each and the
// harmonics as a record has them. `phase` is what the stage's phase makes of it, taken in; `up`, 0 to 1, is where a byte is
// rounded up, another for each place, so that slow light has no steps in it.
struct PbrProbeKept {
    uint4 a;
    uint4 b;
};
inline uint pbr_probe_signs(float4 v, float up) {
    const uint x = uint(int(floor(clamp(v.x, -1.0f, 1.0f) * 127.0f + up))) & 255u;
    const uint y = uint(int(floor(clamp(v.y, -1.0f, 1.0f) * 127.0f + up))) & 255u;
    const uint z = uint(int(floor(clamp(v.z, -1.0f, 1.0f) * 127.0f + up))) & 255u;
    const uint w = uint(int(floor(clamp(v.w, -1.0f, 1.0f) * 127.0f + up))) & 255u;
    return x | (y << 8) | (z << 16) | (w << 24);
}
inline PbrProbeKept pbr_probe_keep(PbrProbeHeld h, float3 phase, float up) {
    const float3 over = float3(1.0f / max(h.mean.x, 1e-20f), 1.0f / max(h.mean.y, 1e-20f), 1.0f / max(h.mean.z, 1e-20f));
    const float3 mean = min(h.mean * phase, float3(65000.0f, 65000.0f, 65000.0f));
    PbrProbeKept k;
    k.a = uint4(f32tof16(mean.x) | (f32tof16(mean.y) << 16), f32tof16(mean.z), pbr_probe_signs(h.red_a * over.x, up), pbr_probe_signs(h.red_b * over.x, up));
    k.b = uint4(pbr_probe_signs(h.green_a * over.y, up), pbr_probe_signs(h.green_b * over.y, up), pbr_probe_signs(h.blue_a * over.z, up),
                pbr_probe_signs(h.blue_b * over.z, up));
    return k;
}
inline PbrProbeHeld pbr_probe_kept(uint4 a, uint4 b) {
    PbrProbeHeld h = pbr_probe_none();
    h.mean = float3(f16tof32(a.x & 0xFFFFu), f16tof32(a.x >> 16), f16tof32(a.y & 0xFFFFu));
    h.red_a = pbr_probe_four(a.z, h.mean.x);
    h.red_b = pbr_probe_four(a.w, h.mean.x);
    h.green_a = pbr_probe_four(b.x, h.mean.y);
    h.green_b = pbr_probe_four(b.y, h.mean.y);
    h.blue_a = pbr_probe_four(b.z, h.mean.z);
    h.blue_b = pbr_probe_four(b.w, h.mean.z);
    h.held = 1.0f;
    return h;
}

// The light of one face.
template <typename Store>
PbrProbeLight pbr_probe_light(Store store, PbrProbeField f, float3 at, float3 n, float3 view) {
    const PbrProbeHeld h = pbr_probe_gather(store, f, at, n, view);
    PbrProbeLight o;
    o.light = pbr_probe_face(h, n);
    o.bodies = h.bodies;
    o.held = h.held;
    return o;
}

#endif  // PBR_IRRADIANCE_PROBES_HLSLI
