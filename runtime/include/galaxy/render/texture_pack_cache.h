// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The cooked forms of packs' PNG pictures kept on the disk (<data>/cache/texture_packs), so that a picture is decoded and
// compressed once. An entry is named by the picture's path and holds the stamp of its files (size and time written) with
// the cooking's version: a changed file, or another encoder, makes it again. A header with sizes and checksums refuses a
// cut, damaged or foreign file. Entries are written under another name and renamed, so that several runs share the folder.
// The oldest used leave first when the folder is over its limit. Loader threads only, any number of them.

#include "galaxy/render/picture_codecs.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>

namespace galaxy::render {

class TexturePackCache {
public:
    static constexpr std::uint64_t kLimit = 4ull << 30;
    // Of the cache's own file layout; the encoder's version is kTexturePackEncoderVersion (picture_codecs.h).
    static constexpr std::uint32_t kVersion = 1u;

    struct Key {
        std::filesystem::path file;  // the entry's (empty: no cache)
        std::uint64_t stamp = 0;
    };
    // Before any load. An empty folder turns the cache off.
    void set_folder(std::filesystem::path folder) { folder_ = std::move(folder); }
    [[nodiscard]] bool on() const noexcept { return !folder_.empty(); }
    // The entry of these source files (empty paths left out) cooked for these forms. An empty key when one cannot be read.
    [[nodiscard]] Key key(std::span<const std::filesystem::path> sources, BlockForms forms) const;
    // Fills `out` from the entry and marks it used. Kept: the picture is known to stay RGBA8 (`out` is left alone).
    enum class Found { None, Cooked, Kept };
    [[nodiscard]] Found read(const Key& key, DecodedTexturePixels& out) const noexcept;
    // Writes the entry: `image` as cooked levels, or (null) only that the picture stays RGBA8.
    void write(const Key& key, const DecodedTexturePixels* image) noexcept;
    // Entries over the limit go, the longest unused first, and temporary files a run left behind.
    void prune() noexcept;
    // prune with another limit (tests).
    void prune_to(std::uint64_t limit) noexcept;

private:
    std::filesystem::path folder_;
    std::atomic<std::uint64_t> written_{0u};  // since the last prune
    std::mutex prune_mutex_;
};

}  // namespace galaxy::render
