// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The texture packs' disk cache (texture_pack_cache.h). Built with the codecs: nothing here depends on a GPU API.

#if !defined(NEBULA_GPU_NONE)
#define NEBULA_GPU_NONE 1
#endif

#include "galaxy/render/texture_pack_cache.h"
#include "galaxy/atomic_file.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace galaxy::render {
namespace {

constexpr std::uint32_t kMagic = 0x3150544Eu;  // "NTP1"
constexpr const char* kEntry = ".ntp";
constexpr const char* kTemporary = ".ntp-part";
constexpr auto kStaleTemporary = std::chrono::hours(1);

struct Header {
    std::uint32_t magic = kMagic;
    std::uint32_t version = TexturePackCache::kVersion;
    std::uint64_t stamp = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 0;  // 0: the picture stays RGBA8
    std::uint32_t format = 0;
    std::uint64_t bytes = 0;
    std::uint64_t data_hash = 0;
    std::uint64_t header_hash = 0;  // of what is above
};
static_assert(sizeof(Header) == 56u);

// A fast checksum, eight bytes at a time.
std::uint64_t hash_bytes(const void* data, std::size_t size, std::uint64_t seed) noexcept {
    constexpr std::uint64_t kPrime = 0x9E3779B97F4A7C15ull;
    const auto* p = static_cast<const std::uint8_t*>(data);
    std::uint64_t h = seed ^ (static_cast<std::uint64_t>(size) * kPrime);
    for (; size >= 8u; size -= 8u, p += 8u) {
        std::uint64_t word = 0;
        std::memcpy(&word, p, 8u);
        h = std::rotl((h ^ word) * kPrime, 29);
    }
    std::uint64_t last = 0;
    if (size != 0u) std::memcpy(&last, p, size);
    h = (h ^ last) * kPrime;
    return h ^ (h >> 31u);
}

std::uint64_t header_hash(const Header& header) noexcept { return hash_bytes(&header, offsetof(Header, header_hash), kMagic); }

}  // namespace

TexturePackCache::Key TexturePackCache::key(std::span<const std::filesystem::path> sources, BlockForms forms) const {
    if (!on()) return {};
    std::uint64_t name = 0x4E544331ull;
    std::uint64_t stamp = hash_bytes(&forms, sizeof(forms), kTexturePackEncoderVersion);
    for (std::size_t i = 0; i < sources.size(); ++i) {
        if (sources[i].empty()) continue;
        std::error_code error;
        std::filesystem::path full = std::filesystem::weakly_canonical(sources[i], error);
        if (error) full = sources[i];
        const std::uint64_t size = std::filesystem::file_size(full, error);
        if (error) return {};
        const auto time = std::filesystem::last_write_time(full, error);
        if (error) return {};
        const auto& text = full.native();
        name = hash_bytes(text.data(), text.size() * sizeof(text[0]), name + i);
        const std::uint64_t facts[3] = {i, size, static_cast<std::uint64_t>(time.time_since_epoch().count())};
        stamp = hash_bytes(facts, sizeof(facts), stamp);
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(name));
    return {folder_ / (std::string(hex) + kEntry), stamp ^ name};
}

TexturePackCache::Found TexturePackCache::read(const Key& key, DecodedTexturePixels& out) const noexcept {
    if (key.file.empty()) return Found::None;
    try {
        std::ifstream in(key.file, std::ios::binary | std::ios::ate);
        if (!in) return Found::None;
        const std::streamoff size = in.tellg();
        Header header;
        if (size < static_cast<std::streamoff>(sizeof(header))) return Found::None;
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(&header), sizeof(header))) return Found::None;
        if (header.magic != kMagic || header.version != kVersion || header.header_hash != header_hash(header) ||
            header.stamp != key.stamp || static_cast<std::uint64_t>(size) != sizeof(header) + header.bytes) {
            return Found::None;
        }
        DecodedTexturePixels image;
        if (header.levels != 0u) {
            const auto format = static_cast<TexelFormat>(header.format);
            if ((format != TexelFormat::Bc7 && format != TexelFormat::Rgb565) || header.width == 0u || header.height == 0u ||
                header.width > 16384u || header.height > 16384u || header.levels > NEBULA_TEXTURE_MAX_LEVELS) {
                return Found::None;
            }
            image.width = header.width;
            image.height = header.height;
            image.format = format;
            std::uint64_t left = header.bytes, hash = header.stamp;
            for (std::uint32_t l = 0; l < header.levels; ++l) {
                const std::uint64_t level = static_cast<std::uint64_t>(image.row_bytes(l)) * image.rows(l);
                if (level > left) return Found::None;
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(level));
                if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(level))) return Found::None;
                hash = hash_bytes(bytes.data(), bytes.size(), hash);
                left -= level;
                image.levels.push_back(std::move(bytes));
            }
            if (left != 0u || hash != header.data_hash) return Found::None;
        } else if (header.bytes != 0u) {
            return Found::None;
        }
        in.close();
        std::error_code error;
        std::filesystem::last_write_time(key.file, std::filesystem::file_time_type::clock::now(), error);
        if (header.levels == 0u) return Found::Kept;
        out = std::move(image);
        return Found::Cooked;
    } catch (const std::exception&) {
        return Found::None;  // no memory for it: the picture is read from its file
    }
}

void TexturePackCache::write(const Key& key, const DecodedTexturePixels* image) noexcept {
    if (key.file.empty()) return;
    try {
        Header header;
        header.stamp = key.stamp;
        if (image != nullptr) {
            header.width = image->width;
            header.height = image->height;
            header.levels = static_cast<std::uint32_t>(image->levels.size());
            header.format = static_cast<std::uint32_t>(image->format);
            std::uint64_t hash = key.stamp;
            for (const auto& level : image->levels) {
                header.bytes += level.size();
                hash = hash_bytes(level.data(), level.size(), hash);
            }
            header.data_hash = hash;
        }
        header.header_hash = header_hash(header);
        std::error_code error;
        std::filesystem::create_directories(folder_, error);
        // A name no other thread or run has.
        static std::atomic<std::uint32_t> serial{0u};
        const std::uint64_t who[3] = {static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()),
                                      static_cast<std::uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())),
                                      serial.fetch_add(1u)};
        char tail[18];
        std::snprintf(tail, sizeof(tail), ".%016llx", static_cast<unsigned long long>(hash_bytes(who, sizeof(who), key.stamp)));
        std::filesystem::path part = key.file;
        part.replace_extension();
        part += tail;
        part += kTemporary;
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(&header), sizeof(header));
            if (image != nullptr) {
                for (const auto& level : image->levels) {
                    out.write(reinterpret_cast<const char*>(level.data()), static_cast<std::streamsize>(level.size()));
                }
            }
            out.close();
            if (!out) {
                std::filesystem::remove(part, error);
                return;
            }
        }
        galaxy::io::move_path(part, key.file, error);
        if (error) {
            // Another run holds the entry open: its own serves.
            std::filesystem::remove(part, error);
            return;
        }
        if (written_.fetch_add(header.bytes) + header.bytes > kLimit / 16u) prune();
    } catch (const std::exception&) {
    }
}

void TexturePackCache::prune() noexcept {
    if (!on()) return;
    std::error_code error;
    const std::filesystem::space_info space = std::filesystem::space(folder_, error);
    if (error) return;
    prune_to(std::min<std::uint64_t>(kLimit, space.available / 10u));
}

void TexturePackCache::prune_to(std::uint64_t limit) noexcept {
    const std::unique_lock lock(prune_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    written_ = 0u;
    try {
        struct Entry {
            std::filesystem::file_time_type used;
            std::uint64_t size;
            std::filesystem::path file;
        };
        std::vector<Entry> entries;
        std::uint64_t total = 0;
        const auto now = std::filesystem::file_time_type::clock::now();
        std::error_code error;
        // This folder's own files only: nothing below it, and nothing another program put there.
        for (auto it = std::filesystem::directory_iterator(folder_, error);
             !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
            const std::filesystem::path file = it->path();
            const bool part = file.extension() == kTemporary;
            if (!part && file.extension() != kEntry) continue;
            std::error_code gone;
            const std::uint64_t size = std::filesystem::file_size(file, gone);
            if (gone) continue;
            const auto used = std::filesystem::last_write_time(file, gone);
            if (gone) continue;
            if (part) {
                if (now - used > kStaleTemporary) std::filesystem::remove(file, gone);
                continue;
            }
            total += size;
            entries.push_back({used, size, file});
        }
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.used < b.used; });
        for (const Entry& entry : entries) {
            if (total <= limit) break;
            std::error_code held;
            if (std::filesystem::remove(entry.file, held)) total -= entry.size;
        }
    } catch (const std::exception&) {
    }
}

}  // namespace galaxy::render
