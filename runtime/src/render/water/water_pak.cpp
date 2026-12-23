// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// NFLD v1, the stage's fluid pak, read in place (water_pak.h). The rules are the cook's reader's
// (crates/nebula-import/src/cook/fluid_pack.rs read and validate), one for one, so a file the cook writes is the only
// form either side accepts; water_tests.cpp checks the loader on the cook's own golden bytes.
#include "galaxy/render/water/water_pak.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace galaxy::render::water {

namespace {

constexpr std::size_t kHeaderBytes = sizeof(NfldHeader);
constexpr std::size_t kBodyBytes = sizeof(NfldBody);
constexpr std::size_t kRailBytes = sizeof(NfldRailPoint);
constexpr std::size_t kFieldBytes = sizeof(NfldField);
constexpr std::size_t kCrcAt = offsetof(NfldHeader, crc32);
constexpr std::uint32_t kBodyFlags =
    kNfldBodyIceStep | kNfldBodyPhysicsOwner | kNfldBodyFall | kNfldBodyRail | kNfldBodyRailClosed;
constexpr std::uint32_t kKinds = 12;    // FluidBodyKind
constexpr std::uint32_t kClasses = 6;   // FluidClass
constexpr std::uint32_t kFallKind = static_cast<std::uint32_t>(FluidBodyKind::Fall);

constexpr std::array<std::uint32_t, 256> make_crc_table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    return table;
}
constexpr std::array<std::uint32_t, 256> kCrcTable = make_crc_table();

constexpr std::size_t align16(std::size_t n) noexcept {
    return (n + (kNfldAlign - 1)) / kNfldAlign * kNfldAlign;
}

bool finite(const float* v, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(v[i])) {
            return false;
        }
    }
    return true;
}

bool unit(const float* v) noexcept {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return std::fabs(l - 1.0f) <= 1e-3f;
}

bool zeros(const std::byte* p, std::size_t from, std::size_t to) noexcept {
    for (std::size_t i = from; i < to; ++i) {
        if (p[i] != std::byte{0}) {
            return false;
        }
    }
    return true;
}

bool all_zero(const float* v, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) {
        if (v[i] != 0.0f) {
            return false;
        }
    }
    return true;
}

// fluid_pack.rs validate's body rules (the cross references to rails and fields checked by the caller).
PakError check_body(const NfldBody& b, std::uint32_t index, std::size_t rail_count, std::size_t field_count) noexcept {
    const bool padded = std::all_of(std::begin(b.zero), std::end(b.zero), [](std::uint8_t z) { return z == 0u; });
    if (b.kind >= kKinds || b.fluid_class >= kClasses || (b.flags & ~kBodyFlags) != 0u || b.layer > kNfldLayerMost || !padded) {
        return !padded ? PakError::BadPadding : PakError::BadBody;
    }
    const float* vectors[] = {b.origin, b.side, b.up, b.front, b.size, b.sigma_a, b.sigma_s, b.tiles, b.lip0, b.lip1, b.down};
    for (const float* v : vectors) {
        if (!finite(v, 3)) {
            return PakError::NonFinite;
        }
    }
    const float scalars[] = {b.waves, b.area, b.ior, b.g, b.wind_speed, b.fetch, b.direction, b.peak_enhancement, b.spread,
                             b.choppiness, b.icestep_radius, b.drop, b.width, b.v0, b.scroll[0], b.scroll[1],
                             b.aeration_length};
    if (!finite(scalars, std::size(scalars))) {
        return PakError::NonFinite;
    }
    if (!(b.ior >= 1.0f) || !(b.g >= -1.0f && b.g <= 1.0f) || !(b.waves >= 0.0f && b.waves <= 1.0f)) {
        return PakError::BadBody;
    }
    for (int c = 0; c < 3; ++c) {
        if (b.sigma_a[c] < 0.0f || b.sigma_s[c] < 0.0f || b.size[c] < 0.0f) {
            return PakError::BadBody;
        }
    }
    if (!unit(b.side) || !unit(b.up) || !unit(b.front)) {
        return PakError::BadBody;
    }
    const bool has_rail = (b.flags & kNfldBodyRail) != 0u;
    if (has_rail != (b.rail_count > 0u) || (!has_rail && (b.rail_first != 0u || (b.flags & kNfldBodyRailClosed) != 0u))) {
        return PakError::BadBody;
    }
    if (std::uint64_t{b.rail_first} + b.rail_count > rail_count) {
        return PakError::BadBody;
    }
    const bool has_fall = (b.flags & kNfldBodyFall) != 0u;
    if (has_fall != (b.kind == kFallKind)) {
        return PakError::BadBody;
    }
    if (has_fall) {
        if (!(b.drop > 0.0f && b.width > 0.0f && b.v0 >= 0.0f && b.aeration_length > 0.0f) || !unit(b.down)) {
            return PakError::BadBody;
        }
    } else {
        const float ribbon[] = {b.lip0[0], b.lip0[1], b.lip0[2], b.lip1[0], b.lip1[1], b.lip1[2], b.drop, b.width,
                                b.v0, b.scroll[0], b.scroll[1], b.aeration_length, b.down[0], b.down[1], b.down[2]};
        if (!all_zero(ribbon, std::size(ribbon))) {
            return PakError::BadBody;
        }
    }
    if (((b.flags & kNfldBodyIceStep) != 0u) != (b.icestep_radius > 0.0f)) {
        return PakError::BadBody;
    }
    if (b.field != kNfldNoField && b.field >= field_count) {
        return PakError::BadBody;
    }
    (void)index;
    return PakError::None;
}

}  // namespace

const char* pak_error_name(PakError e) noexcept {
    switch (e) {
    case PakError::None: return "none";
    case PakError::TooSmall: return "shorter than its header";
    case PakError::Misaligned: return "not 16-byte aligned";
    case PakError::BadMagic: return "not an NFLD file";
    case PakError::BadVersion: return "another version";
    case PakError::BadHeaderSize: return "a header of another size";
    case PakError::SizeMismatch: return "the header's size is not the blob's";
    case PakError::BadChecksum: return "the checksum does not match";
    case PakError::BadFlags: return "unknown flags";
    case PakError::BadName: return "a bad stage name";
    case PakError::BadLayout: return "a section out of place";
    case PakError::BadPadding: return "a non-zero padding byte";
    case PakError::NonFinite: return "a number that is not finite";
    case PakError::BadBody: return "a body out of range";
    case PakError::BadRail: return "a rail point out of range";
    case PakError::BadField: return "a depth field out of range";
    case PakError::OverBudget: return "depth fields past the tier's budget";
    }
    return "unknown";
}

std::uint32_t crc32(std::span<const std::byte> bytes) noexcept {
    std::uint32_t c = 0xFFFFFFFFu;
    for (const std::byte b : bytes) {
        c = kCrcTable[(c ^ static_cast<std::uint32_t>(b)) & 0xFFu] ^ (c >> 8);
    }
    return ~c;
}

std::uint32_t nfld_crc(std::span<const std::byte> blob) noexcept {
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < blob.size(); ++i) {
        const std::uint32_t b = i >= kCrcAt && i < kCrcAt + 4 ? 0u : static_cast<std::uint32_t>(blob[i]);
        c = kCrcTable[(c ^ b) & 0xFFu] ^ (c >> 8);
    }
    return ~c;
}

float DepthFieldView::depth_at(float u, float v) const noexcept {
    if (header == nullptr || !(u >= 0.0f) || !(v >= 0.0f)) {
        return 0.0f;
    }
    const float fx = u / header->texel;
    const float fy = v / header->texel;
    if (!(fx < static_cast<float>(header->width)) || !(fy < static_cast<float>(header->height))) {
        return 0.0f;
    }
    const std::size_t x = static_cast<std::size_t>(fx);
    const std::size_t y = static_cast<std::size_t>(fy);
    const std::uint16_t d = fine[y * header->width + x];
    return d == 0xFFFFu ? kNoBed : static_cast<float>(d) * header->quantum;
}

std::span<const NfldRailPoint> WaterStageData::rail_of(const NfldBody& body) const noexcept {
    return body.rail_count == 0u ? std::span<const NfldRailPoint>{} : rails_.subspan(body.rail_first, body.rail_count);
}

DepthFieldView WaterStageData::field(std::uint32_t index) const noexcept {
    DepthFieldView v;
    if (index >= fields_.size()) {
        return v;
    }
    const NfldField& f = fields_[index];
    v.header = &f;
    v.fine = {reinterpret_cast<const std::uint16_t*>(base_ + f.fine_offset), std::size_t{f.width} * f.height};
    v.coarse = {reinterpret_cast<const std::uint16_t*>(base_ + f.coarse_offset), std::size_t{f.coarse_width} * f.coarse_height};
    return v;
}

DepthFieldView WaterStageData::field_of(const NfldBody& body) const noexcept {
    return body.field == kNfldNoField ? DepthFieldView{} : field(body.field);
}

FluidBodyDesc WaterStageData::body_desc(std::uint32_t index) const noexcept {
    FluidBodyDesc d;
    if (index >= bodies_.size()) {
        return d;
    }
    const NfldBody& b = bodies_[index];
    d.kind = static_cast<FluidBodyKind>(b.kind);
    d.medium.fluid_class = static_cast<FluidClass>(b.fluid_class);
    d.medium.ior = b.ior;
    d.medium.sigma_a = {b.sigma_a[0], b.sigma_a[1], b.sigma_a[2]};
    d.medium.sigma_s = {b.sigma_s[0], b.sigma_s[1], b.sigma_s[2]};
    d.medium.g = b.g;
    d.origin = {b.origin[0], b.origin[1], b.origin[2]};
    d.side = {b.side[0], b.side[1], b.side[2]};
    d.up = {b.up[0], b.up[1], b.up[2]};
    d.front = {b.front[0], b.front[1], b.front[2]};
    d.size = {b.size[0], b.size[1], b.size[2]};
    d.waves = d.kind == FluidBodyKind::Sphere ? std::min(b.waves, kBallWaves) : b.waves;
    d.base_amplitude = d.kind == FluidBodyKind::Bowl ? kBowlBaseAmplitude : 0.0f;
    d.icestep = (b.flags & kNfldBodyIceStep) != 0u;
    d.has_physics_owner = (b.flags & kNfldBodyPhysicsOwner) != 0u;
    d.depth = nullptr;
    return d;
}

WaveSpectrum WaterStageData::spectrum(std::uint32_t index) const noexcept {
    WaveSpectrum s;
    if (index >= bodies_.size()) {
        return s;
    }
    const NfldBody& b = bodies_[index];
    s.wind_speed = b.wind_speed;
    s.fetch = b.fetch;
    s.direction = b.direction;
    s.peak_enhancement = b.peak_enhancement;
    s.spread = b.spread;
    s.choppiness = b.choppiness;
    return s;
}

WaterfallRibbonDesc WaterStageData::fall_desc(std::uint32_t index) const {
    WaterfallRibbonDesc f;
    if (index >= bodies_.size() || (bodies_[index].flags & kNfldBodyFall) == 0u) {
        return f;
    }
    const NfldBody& b = bodies_[index];
    f.lip = {Vec3{b.lip0[0], b.lip0[1], b.lip0[2]}, Vec3{b.lip1[0], b.lip1[1], b.lip1[2]}};
    f.down = {b.down[0], b.down[1], b.down[2]};
    f.drop = rt_fall_drop(*this, b);
    f.v0 = b.v0;
    f.scroll_dir = Vec2{b.scroll[0], b.scroll[1]};
    const float l = std::sqrt(b.scroll[0] * b.scroll[0] + b.scroll[1] * b.scroll[1]);
    if (l > 0.0f) {
        f.scroll_dir = Vec2{b.scroll[0] / l, b.scroll[1] / l};
    }
    f.aeration_length = b.aeration_length;
    return f;
}

PakError load_water_pak(std::span<const std::byte> blob, WaterStageData& out) noexcept {
    out = WaterStageData{};
    if (blob.size() < kHeaderBytes) {
        return PakError::TooSmall;
    }
    if (reinterpret_cast<std::uintptr_t>(blob.data()) % kNfldAlign != 0u) {
        return PakError::Misaligned;
    }
    const std::byte* p = blob.data();
    NfldHeader h;
    std::memcpy(&h, p, sizeof h);
    if (std::memcmp(h.magic, "NFLD", 4) != 0) {
        return PakError::BadMagic;
    }
    if (h.version != kNfldVersion) {
        return PakError::BadVersion;
    }
    if (h.header_bytes != kHeaderBytes) {
        return PakError::BadHeaderSize;
    }
    if (h.file_bytes != blob.size()) {
        return PakError::SizeMismatch;
    }
    if (h.crc32 != nfld_crc(blob)) {
        return PakError::BadChecksum;
    }
    if ((h.flags & ~kNfldFlagMobile) != 0u) {
        return PakError::BadFlags;
    }
    if (h.reserved != 0u) {
        return PakError::BadPadding;
    }
    // The stage's name: 1 to 31 printable ASCII bytes, then zeros to the header's end.
    std::size_t name_len = 0;
    while (name_len < sizeof h.stage && h.stage[name_len] != '\0') {
        const unsigned char c = static_cast<unsigned char>(h.stage[name_len]);
        if (c < 0x21u || c > 0x7Eu) {
            return PakError::BadName;
        }
        ++name_len;
    }
    if (name_len == 0 || name_len == sizeof h.stage || !zeros(p, offsetof(NfldHeader, stage) + name_len, kHeaderBytes)) {
        return PakError::BadName;
    }
    if (!(std::isfinite(h.clarity) && h.clarity > 0.0f)) {
        return PakError::NonFinite;
    }
    // The canonical layout: every section at the first 16-byte boundary after the one before (the records are whole
    // multiples of 16), checked in 64-bit arithmetic before any record is read.
    const std::uint64_t bodies_at = kHeaderBytes;
    const std::uint64_t rails_at = bodies_at + std::uint64_t{h.body_count} * kBodyBytes;
    const std::uint64_t fields_at = rails_at + std::uint64_t{h.rail_count} * kRailBytes;
    const std::uint64_t data_at = fields_at + std::uint64_t{h.field_count} * kFieldBytes;
    if (data_at > blob.size()) {
        return PakError::BadLayout;
    }
    if (h.bodies_offset != bodies_at || h.rails_offset != rails_at || h.fields_offset != fields_at || h.data_offset != data_at) {
        return PakError::BadLayout;
    }
    const std::span<const NfldBody> bodies{reinterpret_cast<const NfldBody*>(p + bodies_at), h.body_count};
    const std::span<const NfldRailPoint> rails{reinterpret_cast<const NfldRailPoint*>(p + rails_at), h.rail_count};
    const std::span<const NfldField> fields{reinterpret_cast<const NfldField*>(p + fields_at), h.field_count};
    for (std::uint32_t i = 0; i < h.body_count; ++i) {
        const PakError e = check_body(bodies[i], i, rails.size(), fields.size());
        if (e != PakError::None) {
            return e;
        }
    }
    for (const NfldRailPoint& r : rails) {
        if (r.zero[0] != 0u || r.zero[1] != 0u || r.zero[2] != 0u) {
            return PakError::BadPadding;
        }
        if (!finite(r.point, 3) || !finite(r.control_in, 3) || !finite(r.control_out, 3)) {
            return PakError::BadRail;
        }
    }
    // Each body's field names it back.
    for (std::uint32_t i = 0; i < h.body_count; ++i) {
        if (bodies[i].field != kNfldNoField && fields[bodies[i].field].body != i) {
            return PakError::BadBody;
        }
    }
    std::uint64_t expect_at = data_at;
    std::uint64_t depth_bytes = 0;
    std::vector<std::uint16_t> deepest;
    for (std::uint32_t i = 0; i < h.field_count; ++i) {
        const NfldField& f = fields[i];
        if (f.body >= h.body_count || bodies[f.body].field != i) {
            return PakError::BadField;
        }
        if (f.quantum != kNfldDepthQuantum) {
            return PakError::BadField;
        }
        if (f.zero[0] != 0u || f.zero[1] != 0u) {
            return PakError::BadPadding;
        }
        if (!finite(f.origin, 3) || !finite(f.axis_u, 3) || !finite(f.axis_v, 3) || !finite(f.up, 3)) {
            return PakError::NonFinite;
        }
        // The field's whole extent, its two runs and the padding after them, lies inside the blob before any byte of it
        // is read; a count larger than the blob cannot be (and would wrap the sums below).
        const std::uint64_t fine_n = std::uint64_t{f.width} * f.height;
        const std::uint64_t coarse_n = std::uint64_t{f.coarse_width} * f.coarse_height;
        if (fine_n > blob.size() || coarse_n > blob.size()) {
            return PakError::BadField;
        }
        const std::uint64_t fine_end = std::uint64_t{f.fine_offset} + 2u * fine_n;
        const std::uint64_t coarse_end = std::uint64_t{f.coarse_offset} + 2u * coarse_n;
        const std::uint64_t field_end = (coarse_end + (kNfldAlign - 1u)) & ~std::uint64_t{kNfldAlign - 1u};
        if (f.fine_offset != expect_at || f.coarse_offset != align16(static_cast<std::size_t>(fine_end)) || field_end > blob.size()) {
            return PakError::BadField;
        }
        if (!zeros(p, static_cast<std::size_t>(fine_end), f.coarse_offset)) {
            return PakError::BadPadding;
        }
        expect_at = field_end;
        if (!zeros(p, static_cast<std::size_t>(coarse_end), static_cast<std::size_t>(expect_at))) {
            return PakError::BadPadding;
        }
        if (!(std::isfinite(f.texel) && f.texel > 0.0f) || f.width == 0u || f.height == 0u || f.coarse_factor == 0u) {
            return PakError::BadField;
        }
        if (f.coarse_width != (f.width + f.coarse_factor - 1u) / f.coarse_factor ||
            f.coarse_height != (f.height + f.coarse_factor - 1u) / f.coarse_factor) {
            return PakError::BadField;
        }
        // Each coarse texel is its block's deepest.
        const std::uint16_t* fine = reinterpret_cast<const std::uint16_t*>(p + f.fine_offset);
        const std::uint16_t* coarse = reinterpret_cast<const std::uint16_t*>(p + f.coarse_offset);
        deepest.assign(static_cast<std::size_t>(coarse_n), 0u);
        for (std::uint32_t y = 0; y < f.height; ++y) {
            for (std::uint32_t x = 0; x < f.width; ++x) {
                std::uint16_t& c = deepest[std::size_t{y / f.coarse_factor} * f.coarse_width + x / f.coarse_factor];
                c = std::max(c, fine[std::size_t{y} * f.width + x]);
            }
        }
        if (!std::equal(deepest.begin(), deepest.end(), coarse)) {
            return PakError::BadField;
        }
        depth_bytes += 2u * (fine_n + coarse_n);
    }
    if (expect_at != blob.size()) {
        return PakError::BadLayout;
    }
    if (depth_bytes != h.depth_bytes) {
        return PakError::BadLayout;
    }
    const bool mobile = (h.flags & kNfldFlagMobile) != 0u;
    if (depth_bytes > (mobile ? kNfldMobileDepthBytes : kNfldDesktopDepthBytes)) {
        return PakError::OverBudget;
    }
    out.base_ = p;
    out.stage_ = std::string_view{reinterpret_cast<const char*>(p + offsetof(NfldHeader, stage)), name_len};
    out.mobile_ = mobile;
    out.clarity_ = h.clarity;
    out.crc_ = h.crc32;
    out.depth_bytes_ = static_cast<std::size_t>(depth_bytes);
    out.bodies_ = bodies;
    out.rails_ = rails;
    out.fields_ = fields;
    return PakError::None;
}

RtWaterMedium rt_water_medium(const WaterStageData& stage) noexcept {
    RtWaterMedium m;
    const NfldBody* best = nullptr;
    for (const NfldBody& b : stage.bodies()) {
        if (b.fluid_class == static_cast<std::uint32_t>(FluidClass::Water) && (b.flags & kNfldBodyFall) == 0u &&
            (best == nullptr || b.area > best->area)) {
            best = &b;
        }
    }
    if (best != nullptr) {
        m.values[0][0] = best->sigma_a[0];
        m.values[0][1] = best->sigma_a[1];
        m.values[0][2] = best->sigma_a[2];
        m.values[0][3] = best->g;
        m.values[1][0] = best->sigma_s[0];
        m.values[1][1] = best->sigma_s[1];
        m.values[1][2] = best->sigma_s[2];
        m.values[1][3] = best->ior;
    }
    return m;
}

bool nfld_body_placed(const NfldBody& body, std::span<const NfldZonePlaced> zones) noexcept {
    if (zones.empty()) {
        return true;
    }
    for (const NfldZonePlaced& z : zones) {
        if (z.zone_hash == body.zone_hash && body.layer <= kNfldLayerMost && (z.layers >> body.layer & 1u) != 0u) {
            return true;
        }
    }
    return false;
}

float rt_fall_drop(const WaterStageData& stage, const NfldBody& fall, std::span<const NfldZonePlaced> zones) noexcept {
    const Vec3 down{fall.down[0], fall.down[1], fall.down[2]};
    if (!(fall.drop > 0.0f) || dot(down, down) < 0.25f) {
        return fall.drop;
    }
    const Vec3 up = down * (-1.0f / std::sqrt(dot(down, down)));
    const Vec3 lip0{fall.lip0[0], fall.lip0[1], fall.lip0[2]}, lip1{fall.lip1[0], fall.lip1[1], fall.lip1[2]};
    const float foot = dot((lip0 + lip1) * 0.5f, up) - fall.drop;
    const Vec3 middle{fall.origin[0], fall.origin[1], fall.origin[2]};
    // What is level: off `up` by under 8 degrees. A point's way from `at` across the level plane.
    const auto level = [&](const float* axis) { return dot(Vec3{axis[0], axis[1], axis[2]}, up) > 0.99f; };
    const auto flat = [&](const Vec3& v) { return v - up * dot(v, up); };
    float rise = 0.0f;
    const auto meets = [&](float surface) {
        const float r = surface - foot;
        if (r > rise && r <= kFallMeetsReach * fall.drop) {
            rise = r;
        }
    };
    for (const NfldBody& w : stage.bodies()) {
        if (&w == &fall || !nfld_body_placed(w, zones)) {
            continue;
        }
        const Vec3 origin{w.origin[0], w.origin[1], w.origin[2]};
        const Vec3 off = flat(middle - origin);
        if ((w.flags & kNfldBodyFall) != 0u) {
            // Another fall's lip: the pool it leaves, standing at the lip's level.
            const Vec3 a{w.lip0[0], w.lip0[1], w.lip0[2]}, b{w.lip1[0], w.lip1[1], w.lip1[2]};
            const Vec3 ab = flat(b - a), am = flat(middle - a);
            const float t = dot(ab, ab) > 0.0f ? std::clamp(dot(am, ab) / dot(ab, ab), 0.0f, 1.0f) : 0.0f;
            const Vec3 gap = am - ab * t;
            if (dot(gap, gap) <= fall.width * fall.width) {
                meets(dot((a + b) * 0.5f, up));
            }
            continue;
        }
        if (!level(w.up)) {
            continue;
        }
        const Vec3 side{w.side[0], w.side[1], w.side[2]}, front{w.front[0], w.front[1], w.front[2]};
        switch (static_cast<FluidBodyKind>(w.kind)) {
        case FluidBodyKind::Pool:
            if (std::fabs(dot(off, side)) <= w.size[0] && std::fabs(dot(off, front)) <= w.size[2]) {
                meets(dot(origin, up));
            }
            break;
        case FluidBodyKind::AreaBox:
            if (std::fabs(dot(off, side)) <= w.size[0] && std::fabs(dot(off, front)) <= w.size[2]) {
                meets(dot(origin, up) + w.size[1]);
            }
            break;
        case FluidBodyKind::Bowl:
            if (dot(off, off) <= w.size[0] * w.size[0]) {
                meets(dot(origin, up));
            }
            break;
        case FluidBodyKind::AreaCylinder:
            if (dot(off, off) <= w.size[0] * w.size[0]) {
                meets(dot(origin, up) + w.size[1]);
            }
            break;
        default:
            break;  // a river's box spans its whole course; a sphere, a road or a tunnel has no one level
        }
    }
    return fall.drop - rise;
}

std::vector<std::array<float, 4>> rt_fall_texels(const WaterStageData& stage, std::span<const NfldZonePlaced> zones) {
    std::vector<std::array<float, 4>> texels;
    for (const NfldBody& b : stage.bodies()) {
        if ((b.flags & kNfldBodyFall) == 0u || !nfld_body_placed(b, zones) || texels.size() >= kRtFallsMost * kRtFallTexels) {
            continue;
        }
        texels.push_back({b.lip0[0], b.lip0[1], b.lip0[2], rt_fall_drop(stage, b, zones)});
        texels.push_back({b.lip1[0], b.lip1[1], b.lip1[2], b.aeration_length});
        // The lip's plane: across its ends and down. The body's box in that plane's normal: its middle's way off the lip,
        // and its half depth.
        const Vec3 down{b.down[0], b.down[1], b.down[2]}, lip0{b.lip0[0], b.lip0[1], b.lip0[2]}, lip1{b.lip1[0], b.lip1[1], b.lip1[2]};
        const Vec3 facing = cross(lip1 - lip0, down);
        const float facing_length = std::sqrt(dot(facing, facing));
        float bow = 0.0f;
        if (facing_length > 0.0f) {
            const auto along = [&](const Vec3& v) { return std::fabs(dot(v, facing)) / facing_length; };
            bow = along(Vec3{b.origin[0], b.origin[1], b.origin[2]} - (lip0 + lip1) * 0.5f) + along(Vec3{b.side[0], b.side[1], b.side[2]}) * b.size[0] +
                  along(Vec3{b.up[0], b.up[1], b.up[2]}) * b.size[1] + along(Vec3{b.front[0], b.front[1], b.front[2]}) * b.size[2];
        }
        texels.push_back({b.down[0], b.down[1], b.down[2], bow});
        const float thickness = rt_fall_thickness(b.v0, b.width);
        texels.push_back({b.v0, rt_fall_breakup(b.v0, thickness), thickness, 0.0f});
    }
    return texels;
}

}  // namespace galaxy::render::water
