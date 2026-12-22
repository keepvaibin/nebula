// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/pbr_pak.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <type_traits>


namespace galaxy::pbr {
namespace {

static_assert(std::endian::native == std::endian::little, "the section is read where it lies");

constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kHeader = 64, kSection = 32, kSections = 9;
constexpr std::size_t kHead = kHeader + kSection * kSections;
constexpr std::uint32_t kCellsOfSky = 6 * kPakStarCells * kPakStarCells;
constexpr std::uint32_t kSharedExponent = 1;
// The most rows a section may have: what no cook comes near, and no faulty count passes.
constexpr std::uint64_t kMost[kSections] = {1u << 20, 1u << 20, 1u << 20, 1u << 19, 4096, 4096, 4096 * 13, std::uint64_t{4096} * kCellsOfSky, 1u << 26};

template <class T>
T read_at(std::span<const std::byte> bytes, std::size_t at) {
    static_assert(std::is_trivially_copyable_v<T>);
    T v;
    std::memcpy(&v, bytes.data() + at, sizeof v);
    return v;
}

bool zero(std::span<const std::byte> bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::byte b) { return b == std::byte{0}; });
}

// A name in its cell: letters, then zeros to its end, one at least.
bool named(const char (&name)[32]) {
    const std::size_t size = static_cast<std::size_t>(std::find(name, name + 32, '\0') - name);
    return size > 0 && size < 32 && std::all_of(name, name + size, [](char c) { return static_cast<unsigned char>(c) < 128; }) &&
           std::all_of(name + size, name + 32, [](char c) { return c == '\0'; });
}
std::string_view name_of(const char (&name)[32]) { return {name, static_cast<std::size_t>(std::find(name, name + 32, '\0') - name)}; }

bool light(float3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && v.x >= 0.0f && v.y >= 0.0f && v.z >= 0.0f;
}

constexpr std::uint64_t to_sixteen(std::uint64_t v) { return (v + 15) / 16 * 16; }

}  // namespace

std::uint64_t pak_sum(std::span<const std::byte> bytes) {
    std::uint64_t h = 0xCBF29CE484222325u;
    for (std::size_t at = 0; at + 4 <= bytes.size(); at += 4) {
        h = (h ^ read_at<std::uint32_t>(bytes, at)) * 0x100000001B3u;
    }
    return h;
}

std::optional<PbrPak> PbrPak::open(std::span<const std::byte> bytes, std::string& why) {
    const auto refused = [&why](std::string what) {
        why = std::move(what);
        return std::nullopt;
    };
    if (bytes.size() < kHead || std::memcmp(bytes.data(), "NPBR", 4) != 0) {
        return refused("not a section of surfaces and skies");
    }
    if (reinterpret_cast<std::uintptr_t>(bytes.data()) % 16 != 0) {
        return refused("the section does not start at a multiple of sixteen");
    }
    if (const auto version = read_at<std::uint32_t>(bytes, 4); version != kVersion) {
        return refused("surfaces and skies of version " + std::to_string(version) + ", this game reads " + std::to_string(kVersion));
    }
    if (read_at<std::uint32_t>(bytes, 8) != kHead || read_at<std::uint32_t>(bytes, 12) != kSections) {
        return refused("a head of another shape");
    }
    if (read_at<std::uint64_t>(bytes, 16) != bytes.size() || bytes.size() % 16 != 0) {
        return refused("the section is " + std::to_string(bytes.size()) + " bytes long and says " + std::to_string(read_at<std::uint64_t>(bytes, 16)));
    }
    if (!zero(bytes.subspan(32, kHeader - 32))) {
        return refused("a spare word of the head is not zero");
    }
    if (read_at<std::uint64_t>(bytes, 24) != pak_sum(bytes.subspan(kHeader))) {
        return refused("the section's sum is wrong: it is damaged");
    }
    PbrPak out;
    std::size_t at = kHead;
    std::size_t number = 0;
    // The rows of the next section where they lie; false: they do not lie there as they must.
    const auto take = [&]<class T>(std::span<const T>& rows) {
        static_assert(std::is_trivially_copyable_v<T> && alignof(T) <= 16);
        const std::size_t row = kHeader + number * kSection;
        const auto kind = read_at<std::uint32_t>(bytes, row), stride = read_at<std::uint32_t>(bytes, row + 4);
        const auto count = read_at<std::uint64_t>(bytes, row + 8), offset = read_at<std::uint64_t>(bytes, row + 16), size = read_at<std::uint64_t>(bytes, row + 24);
        const std::string own = "section " + std::to_string(number);
        if (kind != number + 1 || stride != sizeof(T)) {
            why = own + " is of another kind";
            return false;
        }
        if (count > kMost[number] || size != count * sizeof(T)) {
            why = own + " cannot have " + std::to_string(count) + " rows in " + std::to_string(size) + " bytes";
            return false;
        }
        if (offset != at || size > bytes.size() - at) {
            why = own + " lies outside its place";
            return false;
        }
        rows = {reinterpret_cast<const T*>(bytes.data() + at), static_cast<std::size_t>(count)};
        const std::size_t end = at + static_cast<std::size_t>(size);
        at = static_cast<std::size_t>(to_sixteen(end));
        if (at > bytes.size() || !zero(bytes.subspan(end, at - end))) {
            why = own + " ends in something";
            return false;
        }
        ++number;
        return true;
    };
    if (!take(out.keys_) || !take(out.records_) || !take(out.uses_) || !take(out.maps_) || !take(out.stages_) || !take(out.skies_) || !take(out.mips_) ||
        !take(out.cells_) || !take(out.stars_)) {
        return std::nullopt;
    }
    if (at != bytes.size()) {
        return refused("there is more after the last section");
    }
    if (const char* what = out.fault()) {
        return refused(what);
    }
    return out;
}

// What the rows must be to each other (pbr_pack.rs Pack::check, rule for rule).
const char* PbrPak::fault() const {
    std::uint64_t at = 0;
    for (std::size_t n = 0; n < keys_.size(); ++n) {
        if (n > 0 && keys_[n - 1].signature >= keys_[n].signature) {
            return "the signatures are out of their order";
        }
        if (keys_[n].count == 0 || keys_[n].first != at) {
            return "a signature has no records of its own";
        }
        at += keys_[n].count;
    }
    if (at != records_.size()) {
        return "the records are not as many as the signatures have";
    }
    for (const SurfaceRecord& r : records_) {
        for (int k = 11; k < 15; ++k) {
            const std::uint32_t map = r.words[k] & kNoTexture;
            if (map != kNoTexture && map >= maps_.size()) {
                return "a record names a map the table does not hold";
            }
        }
    }
    for (std::size_t n = 0; n < uses_.size(); ++n) {
        if (n > 0 && !(uses_[n - 1].model < uses_[n].model || (uses_[n - 1].model == uses_[n].model && uses_[n - 1].material < uses_[n].material))) {
            return "the uses are out of their order";
        }
        if (uses_[n].record >= records_.size()) {
            return "a material of a record that is not there";
        }
    }
    for (std::size_t n = 1; n < maps_.size(); ++n) {
        if (!(maps_[n - 1].image < maps_[n].image || (maps_[n - 1].image == maps_[n].image && maps_[n - 1].palette < maps_[n].palette))) {
            return "the maps are out of their order";
        }
    }

    for (std::size_t n = 0; n < stages_.size(); ++n) {
        const PakStage& s = stages_[n];
        if (!named(s.name) || (n > 0 && name_of(stages_[n - 1].name) >= name_of(s.name))) {
            return "a stage has no name, or is out of its order";
        }
        if (const char* what = celestial_fault(s.celestial, static_cast<std::uint32_t>(skies_.size()))) {
            return what;
        }
        if (s.sky.sun != sun_of(s.celestial)) {
            return "a stage's sun is not the one it names";
        }
        if (!light(s.sky.zenith) || !light(s.sky.horizon) || !light(s.sky.nadir) || !(std::isfinite(s.sky.star_density) && s.sky.star_density >= 0.0f) ||
            !(std::isfinite(s.sky.lighting) && s.sky.lighting >= 0.0f)) {
            return "a stage's sky is no light";
        }
        const auto bounds = [](float low, float high) { return low > 0.0f && low <= 1.0f && high >= 1.0f && std::isfinite(high); };
        if (!bounds(s.sky.air_low.x, s.sky.air_high.x) || !bounds(s.sky.air_low.y, s.sky.air_high.y) || !bounds(s.sky.air_low.z, s.sky.air_high.z) ||
            !(std::isfinite(s.sky.air_density) && s.sky.air_density >= 1.0f)) {
            return "a stage's air has no bounds";
        }
    }

    std::uint64_t mips = 0, cells = 0, stars = 0;
    for (std::size_t n = 0; n < skies_.size(); ++n) {
        const PakSky& s = skies_[n];
        if (!named(s.name) || (n > 0 && name_of(skies_[n - 1].name) >= name_of(s.name))) {
            return "a sky has no name, or is out of its order";
        }
        if (s.form != kSharedExponent || s.spare != 0 || !std::has_single_bit(s.side) || s.side > kPakSkySideMost || !light(s.fill)) {
            return "a sky of no size, or of an unknown form";
        }
        if (s.mip_first != mips || s.mip_count != static_cast<std::uint32_t>(std::countr_zero(s.side)) + 1 || mips + s.mip_count > mips_.size()) {
            return "a sky's levels are not its own";
        }
        mips += s.mip_count;
        at = 0;
        for (std::uint32_t k = 0; k < s.mip_count; ++k) {
            const PakMip& m = mips_[s.mip_first + k];
            const std::uint64_t side = s.side >> k, size = 24 * side * side;
            if (m.side != side || m.bytes != size || m.at != at) {
                return "a sky's level is out of its place";
            }
            at = to_sixteen(at + size);
        }
        if (s.bytes != at) {
            return "a sky's texels are not as long as its levels";
        }
        if (s.cell_first != cells || s.cell_count != (s.star_count > 0 ? kCellsOfSky : 0u) || s.star_first != stars) {
            return "a sky's stars are not its own";
        }
        cells += s.cell_count;
        stars += s.star_count;
        if (cells > cells_.size() || stars > stars_.size()) {
            return "a sky of stars the table does not hold";
        }
        at = 0;
        for (const PakCell& c : this->cells(s)) {
            if (c.first != at) {
                return "a cell of stars is out of its place";
            }
            at += c.count;
        }
        if (at != s.star_count) {
            return "a sky's stars are not as many as its cells have";
        }
    }
    if (mips != mips_.size() || cells != cells_.size() || stars != stars_.size()) {
        return "levels, cells or stars of no sky";
    }
    for (const PakStar& s : stars_) {
        if (!(std::fabs(dot(s.toward, s.toward) - 1.0f) < 1e-3f)) {
            return "a star with no direction";
        }
    }
    return nullptr;
}

std::optional<std::uint32_t> PbrPak::record_of(std::uint64_t model, std::uint32_t material) const {
    const auto at = std::lower_bound(uses_.begin(), uses_.end(), std::pair(model, material),
                                     [](const PakUse& u, const std::pair<std::uint64_t, std::uint32_t>& want) { return std::pair(u.model, u.material) < want; });
    return at != uses_.end() && at->model == model && at->material == material ? std::optional(at->record) : std::nullopt;
}

std::span<const SurfaceRecord> PbrPak::records_of(std::uint64_t signature) const {
    const auto at = std::lower_bound(keys_.begin(), keys_.end(), signature, [](const PakKey& k, std::uint64_t want) { return k.signature < want; });
    return at != keys_.end() && at->signature == signature ? records_.subspan(at->first, at->count) : std::span<const SurfaceRecord>();
}

std::optional<std::uint32_t> PbrPak::map_of(std::uint64_t image, std::uint64_t palette) const {
    const auto at = std::lower_bound(maps_.begin(), maps_.end(), std::pair(image, palette),
                                     [](const PakMap& m, const std::pair<std::uint64_t, std::uint64_t>& want) { return std::pair(m.image, m.palette) < want; });
    return at != maps_.end() && at->image == image && at->palette == palette ? std::optional(static_cast<std::uint32_t>(at - maps_.begin())) : std::nullopt;
}

SurfaceRecord PbrPak::resolved(std::uint32_t record, std::span<const std::uint32_t> slots) const {
    const SurfaceRecord& cooked = records_[record];
    const auto slot = [&](std::uint32_t map) { return map < slots.size() ? slots[map] & kNoTexture : kNoTexture; };
    return with_maps(cooked, {slot(cooked.words[11] & kNoTexture), slot(cooked.words[12] & kNoTexture), slot(cooked.words[13] & kNoTexture),
                              slot(cooked.words[14] & kNoTexture), slot(cooked.words[15] & kNoHeight)});
}

const PakStage* PbrPak::stage(std::string_view name) const {
    const auto at = std::lower_bound(stages_.begin(), stages_.end(), name, [](const PakStage& s, std::string_view want) { return name_of(s.name) < want; });
    return at != stages_.end() && name_of(at->name) == name ? &*at : nullptr;
}

}  // namespace galaxy::pbr
