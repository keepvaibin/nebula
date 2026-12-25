// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pipeline caches' files, apart from the API calls (pipelines_d3d12.cpp, pipelines_vk.cpp): a header naming what the data is
// good for, then the driver's data. A file whose header differs from what this run expects, is short or long, or whose data does
// not hash to the header's is refused (an empty result): the cache then starts empty and is written again.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace galaxy::render::core {

// The hash of the cached bytes; the size is in it, so a longer file of the same start differs.
[[nodiscard]] inline std::uint64_t cache_bytes_hash(const void* data, std::size_t size) noexcept {
    const auto* bytes = static_cast<const unsigned char*>(data);
    std::uint64_t hash = 0x9E3779B97F4A7C15ull ^ size;
    std::size_t i = 0u;
    for (; i + 8u <= size; i += 8u) {
        std::uint64_t word;
        std::memcpy(&word, bytes + i, 8u);
        hash = (hash ^ word) * 0xFF51AFD7ED558CCDull;
        hash ^= hash >> 32u;
    }
    for (; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 0x100000001B3ull;
    }
    return hash;
}

// ---- Vulkan: the programs' compiler revision and the device's vendor, id, driver version and pipeline cache UUID.

inline constexpr std::size_t kCacheUuidSize = 16u;

struct VkCacheIdentity {
    std::uint32_t compiler_revision = 0u;
    std::uint32_t vendor_id = 0u;
    std::uint32_t device_id = 0u;
    std::uint32_t driver_version = 0u;
    std::uint8_t uuid[kCacheUuidSize]{};
};

struct VkCacheHeader {
    char magic[8];
    std::uint32_t compiler_revision;
    std::uint32_t vendor_id;
    std::uint32_t device_id;
    std::uint32_t driver_version;
    std::uint8_t uuid[kCacheUuidSize];
    std::uint64_t size;
    std::uint64_t hash;
};
static_assert(sizeof(VkCacheHeader) == 56u, "the Vulkan cache header has no padding");
inline constexpr char kVkCacheMagic[8] = {'N', 'B', 'V', 'K', 'P', 'C', 'H', '1'};

// The header and `data`, as the file holds them.
[[nodiscard]] inline std::vector<char> wrap_vk_cache(const VkCacheIdentity& identity, const void* data, std::size_t size) {
    VkCacheHeader header{};
    std::memcpy(header.magic, kVkCacheMagic, sizeof(kVkCacheMagic));
    header.compiler_revision = identity.compiler_revision;
    header.vendor_id = identity.vendor_id;
    header.device_id = identity.device_id;
    header.driver_version = identity.driver_version;
    std::memcpy(header.uuid, identity.uuid, kCacheUuidSize);
    header.size = size;
    header.hash = cache_bytes_hash(data, size);
    std::vector<char> file(sizeof(header) + size);
    std::memcpy(file.data(), &header, sizeof(header));
    if (size != 0u) {
        std::memcpy(file.data() + sizeof(header), data, size);
    }
    return file;
}

// The driver data inside a file; empty when the file is not this device's with the same programs.
[[nodiscard]] inline std::vector<char> unwrap_vk_cache(const VkCacheIdentity& identity, const std::vector<char>& file) {
    VkCacheHeader header{};
    if (file.size() <= sizeof(header)) {
        return {};
    }
    std::memcpy(&header, file.data(), sizeof(header));
    if (std::memcmp(header.magic, kVkCacheMagic, sizeof(kVkCacheMagic)) != 0 ||
        header.compiler_revision != identity.compiler_revision || header.vendor_id != identity.vendor_id ||
        header.device_id != identity.device_id || header.driver_version != identity.driver_version ||
        std::memcmp(header.uuid, identity.uuid, kCacheUuidSize) != 0 || header.size != file.size() - sizeof(header) ||
        header.hash != cache_bytes_hash(file.data() + sizeof(header), static_cast<std::size_t>(header.size))) {
        return {};
    }
    return std::vector<char>(file.begin() + static_cast<std::ptrdiff_t>(sizeof(header)), file.end());
}

// ---- Direct3D 12: the adapter's vendor, device and revision and its user-mode driver's version. The runtime also refuses a
// library of another driver or adapter when it opens it; the header keeps a file from being handed to it at all, and the
// file's name carries the same identity so two cards do not take turns replacing one file.

struct D3d12CacheIdentity {
    bool known = false;  // the adapter could be identified; otherwise the other fields are zero
    std::uint32_t vendor_id = 0u;
    std::uint32_t device_id = 0u;
    std::uint32_t revision = 0u;
    std::uint64_t driver_version = 0u;
};

struct D3d12CacheHeader {
    char magic[8];
    std::uint32_t vendor_id;
    std::uint32_t device_id;
    std::uint32_t revision;
    std::uint32_t known;
    std::uint64_t driver_version;
    std::uint64_t size;
    std::uint64_t hash;
};
static_assert(sizeof(D3d12CacheHeader) == 48u, "the Direct3D 12 cache header has no padding");
inline constexpr char kD3d12CacheMagic[8] = {'N', 'B', 'D', '3', 'D', 'P', 'L', '2'};

[[nodiscard]] inline std::vector<char> wrap_d3d12_cache(const D3d12CacheIdentity& identity, const void* data, std::size_t size) {
    D3d12CacheHeader header{};
    std::memcpy(header.magic, kD3d12CacheMagic, sizeof(kD3d12CacheMagic));
    header.vendor_id = identity.vendor_id;
    header.device_id = identity.device_id;
    header.revision = identity.revision;
    header.known = identity.known ? 1u : 0u;
    header.driver_version = identity.driver_version;
    header.size = size;
    header.hash = cache_bytes_hash(data, size);
    std::vector<char> file(sizeof(header) + size);
    std::memcpy(file.data(), &header, sizeof(header));
    if (size != 0u) {
        std::memcpy(file.data() + sizeof(header), data, size);
    }
    return file;
}

[[nodiscard]] inline std::vector<char> unwrap_d3d12_cache(const D3d12CacheIdentity& identity, const std::vector<char>& file) {
    D3d12CacheHeader header{};
    if (file.size() <= sizeof(header)) {
        return {};
    }
    std::memcpy(&header, file.data(), sizeof(header));
    if (std::memcmp(header.magic, kD3d12CacheMagic, sizeof(kD3d12CacheMagic)) != 0 || header.vendor_id != identity.vendor_id ||
        header.device_id != identity.device_id || header.revision != identity.revision ||
        header.known != (identity.known ? 1u : 0u) || header.driver_version != identity.driver_version ||
        header.size != file.size() - sizeof(header) ||
        header.hash != cache_bytes_hash(file.data() + sizeof(header), static_cast<std::size_t>(header.size))) {
        return {};
    }
    return std::vector<char>(file.begin() + static_cast<std::ptrdiff_t>(sizeof(header)), file.end());
}

// The file's name for an adapter.
[[nodiscard]] inline std::string d3d12_cache_file_name(const D3d12CacheIdentity& identity) {
    if (!identity.known) {
        return "d3d12_pipelines_unknown.bin";
    }
    char text[96]{};
    std::snprintf(text, sizeof(text), "d3d12_pipelines_%04x_%04x_%02x_%016llx.bin", identity.vendor_id, identity.device_id,
                  identity.revision, static_cast<unsigned long long>(identity.driver_version));
    return text;
}

// ---- The targets file beside either cache (pipelines.h, targets_open): the hash of the cache data it goes with, the writing
// run's programs (program_set_identity), the settings that data holds the whole start's set for, and the keys of the texture
// targets' forms stored in it and drawn. The cache only grows, so a start's set once whole in it stays whole: every settings
// ever prepared is named, not the last run's alone (two settings in turn were prepared before play at every start).

struct TargetsFile {
    std::uint64_t cache_hash = 0u;
    std::uint64_t programs = 0u;
    std::vector<std::uint64_t> settings;  // the latest prepared last
    std::vector<std::uint64_t> stored;
    std::vector<std::uint64_t> drawn;
};

// The magic, the cache's hash, the counts of stored and drawn, the programs, eight bytes kept zero, four kept zero and the count
// of settings, then the three lists, eight bytes a key. Form 02 had one settings in the first eight and a flag (1: its set was
// whole) in the next four, and form 01 ends after the two counts.
inline constexpr char kTargetsMagic[8] = {'N', 'B', 'T', 'G', 'T', 'S', '0', '3'};
inline constexpr char kTargetsMagicSecond[8] = {'N', 'B', 'T', 'G', 'T', 'S', '0', '2'};
inline constexpr char kTargetsMagicFirst[8] = {'N', 'B', 'T', 'G', 'T', 'S', '0', '1'};
inline constexpr std::size_t kTargetsHeader = 8u + 8u + 4u + 4u + 8u + 8u + 4u + 4u;
inline constexpr std::size_t kTargetsHeaderFirst = 8u + 8u + 4u + 4u;
// More keys than the game has pipelines is a file from something else.
inline constexpr std::uint32_t kTargetsMost = 1u << 20u;
inline constexpr std::size_t kTargetsSettingsMost = 64u;

// `settings` prepared: named last; past kTargetsSettingsMost the one prepared longest ago is left out.
inline void remember_settings(std::vector<std::uint64_t>& list, std::uint64_t settings) {
    if (settings == 0u) {
        return;
    }
    list.erase(std::remove(list.begin(), list.end(), settings), list.end());
    list.push_back(settings);
    if (list.size() > kTargetsSettingsMost) {
        list.erase(list.begin(), list.end() - static_cast<std::ptrdiff_t>(kTargetsSettingsMost));
    }
}

[[nodiscard]] inline std::vector<char> write_targets_file(const TargetsFile& targets) {
    const std::uint32_t counts[] = {static_cast<std::uint32_t>(targets.stored.size()), static_cast<std::uint32_t>(targets.drawn.size())};
    const auto settings = static_cast<std::uint32_t>(targets.settings.size());
    std::vector<char> bytes(kTargetsHeader + (targets.settings.size() + targets.stored.size() + targets.drawn.size()) * 8u, '\0');
    std::memcpy(bytes.data(), kTargetsMagic, sizeof(kTargetsMagic));
    std::memcpy(bytes.data() + 8u, &targets.cache_hash, 8u);
    std::memcpy(bytes.data() + 16u, counts, sizeof(counts));
    std::memcpy(bytes.data() + 24u, &targets.programs, 8u);
    std::memcpy(bytes.data() + 44u, &settings, 4u);
    char* at = bytes.data() + kTargetsHeader;
    for (const std::vector<std::uint64_t>* list : {&targets.settings, &targets.stored, &targets.drawn}) {
        if (!list->empty()) {
            std::memcpy(at, list->data(), list->size() * 8u);
            at += list->size() * 8u;
        }
    }
    return bytes;
}

// The form of the file (3, 2 or 1) and what it holds, or 0 and nothing: another file, or one cut short or grown.
[[nodiscard]] inline int read_targets_file(const std::vector<char>& bytes, TargetsFile& targets) {
    targets = {};
    if (bytes.size() < kTargetsHeaderFirst) {
        return 0;
    }
    const auto is = [&bytes](const char (&magic)[8]) { return std::memcmp(bytes.data(), magic, sizeof(magic)) == 0; };
    const int form = is(kTargetsMagic) ? 3 : is(kTargetsMagicSecond) ? 2 : is(kTargetsMagicFirst) ? 1 : 0;
    const std::size_t header = form == 1 ? kTargetsHeaderFirst : kTargetsHeader;
    if (form == 0 || bytes.size() < header) {
        return 0;
    }
    std::uint32_t counts[2]{};
    std::uint32_t settings = 0u;
    std::memcpy(counts, bytes.data() + 16u, sizeof(counts));
    if (form == 3) {
        std::memcpy(&settings, bytes.data() + 44u, 4u);
    }
    if (counts[0] > kTargetsMost || counts[1] > kTargetsMost || settings > kTargetsSettingsMost ||
        bytes.size() != header + (std::size_t{settings} + counts[0] + counts[1]) * 8u) {
        return 0;
    }
    std::memcpy(&targets.cache_hash, bytes.data() + 8u, 8u);
    if (form != 1) {
        std::memcpy(&targets.programs, bytes.data() + 24u, 8u);
    }
    const char* at = bytes.data() + header;
    const auto take = [&at](std::vector<std::uint64_t>& list, std::size_t count) {
        list.resize(count);
        if (count != 0u) {
            std::memcpy(list.data(), at, count * 8u);
            at += count * 8u;
        }
    };
    take(targets.settings, settings);
    take(targets.stored, counts[0]);
    take(targets.drawn, counts[1]);
    if (form == 2) {
        std::uint64_t only = 0u;
        std::uint32_t whole = 0u;
        std::memcpy(&only, bytes.data() + 32u, 8u);
        std::memcpy(&whole, bytes.data() + 40u, 4u);
        if ((whole & 1u) != 0u) {
            remember_settings(targets.settings, only);
        }
    }
    return form;
}

// Whether the file speaks for this run's cache at all: `accepted` is the hash of the data the driver took at the start (0: none).
[[nodiscard]] inline bool targets_name(const TargetsFile& targets, std::uint64_t accepted, std::uint64_t programs) noexcept {
    return accepted != 0u && targets.cache_hash == accepted && programs != 0u && targets.programs == programs;
}

// Whether that cache holds the whole start's set for `settings`: nothing is prepared before play.
[[nodiscard]] inline bool targets_hold_start(const TargetsFile& targets, std::uint64_t accepted, std::uint64_t programs,
                                             std::uint64_t settings) noexcept {
    return settings != 0u && targets_name(targets, accepted, programs) &&
           std::find(targets.settings.begin(), targets.settings.end(), settings) != targets.settings.end();
}

}  // namespace galaxy::render::core
