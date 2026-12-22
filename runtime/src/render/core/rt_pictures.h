// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The finished colour pictures of surfaces (cook/finished.rs): a record whose colour map is none of its model's maps but
// a picture the importer made of the whole art, its painted light out. It is kept in the game file beside the surfaces'
// section (picture_path), loaded into the texture store when a model whose material reads it is registered, under the
// store's memory budget like any texture, and freed with the last such model. The record as it was before the picture
// goes with it: a texture pack that replaces one of the pictures that went in takes the surface back to that record.

#include "galaxy/render/pbr/surface_record.h"
#include "galaxy/render/texture_store.h"
#include "render/core/rt_record.h"

#include <nebula_cooked_texture.h>
#include <nebula_game_api.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <span>

#if defined(NEBULA_RT_HOST)
#include "galaxy/render/pbr/pbr_pak.h"
#include "galaxy/render/rt/rt_fluid_stage.h"
#include "galaxy/render/rt/rt_stage.h"
#endif

namespace galaxy::render::core {

// In RtRecordUse.maps: the map is the material's made picture. A material has eight maps of its own, numbered under it.
inline constexpr std::uint8_t kRtMadeMap = 8u;
// The pictures that can go into one and still be asked after by a pack: a picture of more is taken back under any pack.
inline constexpr std::uint32_t kRtMadeSources = 4u;

// A mesh's made picture, beside its record (GpuMesh.made).
struct RtMadeUse {
    std::uint64_t picture = 0u;  // its hash; 0: the record reads none
    RtRecordUse plain{};         // the record as it was before the picture
    std::uint64_t sources[kRtMadeSources]{};  // the name hashes of the model's maps that went in
    std::uint32_t source_count = 0u;          // over kRtMadeSources: they are not all known
};

// The section's marks (pbr_pack.rs PLAIN_KEY, finished.rs MADE_MARK).
inline constexpr std::uint64_t kRtPlainModel = 0x706C61696E5F7761ull;
inline constexpr std::uint64_t kRtMadeMark = 0x4D41444550494300ull;

// The loaded pictures. Any thread.
class RtPictures {
public:
    // The store the pictures are registered with; before the first model.
    void set_textures(TextureStore* textures) noexcept { textures_ = textures; }

    struct Found {
        std::uint64_t picture = 0u;
        std::uint8_t sources = 0u;  // the material's map numbers that went in, a bit each
    };
    // The picture a material's record reads; picture 0: none.
    [[nodiscard]] Found find(std::uint64_t model, std::uint32_t material) {
        Found found;
#if defined(NEBULA_RT_HOST)
        const std::lock_guard guard(lock_);
        if (!open_section()) {
            return found;
        }
        const std::optional<std::uint32_t> record = section_->pak->record_of(model, material);
        if (!record) {
            return found;
        }
        const pbr::PbrPak& pak = *section_->pak;
        const std::uint32_t map = pak.records()[*record].words[11] & pbr::kNoTexture;
        if (map < pak.maps().size() && (pak.maps()[map].palette & ~std::uint64_t{0xFF}) == kRtMadeMark) {
            found.picture = pak.maps()[map].image;
            found.sources = static_cast<std::uint8_t>(pak.maps()[map].palette & 0xFFu);
        }
#else
        static_cast<void>(model);
        static_cast<void>(material);
#endif
        return found;
    }

    // Loads the picture (or counts one more user of it). False: the game file does not give it.
    [[nodiscard]] bool acquire(std::uint64_t picture) {
#if defined(NEBULA_RT_HOST)
        const std::lock_guard guard(lock_);
        if (const auto at = loaded_.find(picture); at != loaded_.end()) {
            ++at->second.users;
            return true;
        }
        char path[64];
        std::snprintf(path, sizeof(path), "NebulaData/Surfaces/%016llx.ntex", static_cast<unsigned long long>(picture));
        Loaded made;
        std::uint32_t side[2]{};
        if (textures_ == nullptr || !rt::rt_pak_read(path, made.record) || made.record.size() < 64u) {
            std::fprintf(stderr, "[rt] surfaces: the finished picture %s cannot be read: its surface keeps the drawn one\n", path);
            return false;
        }
        std::memcpy(side, made.record.data() + 16u, sizeof(side));
        NebulaTextureImage image{};
        image.bytes = made.record.data();  // held here until free_image
        image.size = static_cast<std::uint32_t>(made.record.size());
        image.width = side[0];
        image.height = side[1];
        image.format = NEBULA_TEXTURE_IMAGE;
        made.id = textures_->register_image(image);
        made.users = 1u;
        std::fprintf(stderr, "[rt] surfaces: the finished picture %016llx (%ux%u) is loaded\n", static_cast<unsigned long long>(picture),
                     static_cast<unsigned>(side[0]), static_cast<unsigned>(side[1]));
        loaded_.emplace(picture, std::move(made));
        return true;
#else
        static_cast<void>(picture);
        return false;
#endif
    }

    void release(std::uint64_t picture) {
        const std::lock_guard guard(lock_);
        const auto at = loaded_.find(picture);
        if (at == loaded_.end() || --at->second.users != 0u) {
            return;
        }
        textures_->free_image(at->second.id);  // the store is done with its bytes when this returns
        loaded_.erase(at);
    }

    // The texture store's id of a loaded picture; 0: not loaded.
    [[nodiscard]] std::uint32_t texture(std::uint64_t picture) const {
        const std::lock_guard guard(lock_);
        const auto at = loaded_.find(picture);
        return at != loaded_.end() ? at->second.id : 0u;
    }

    [[nodiscard]] std::size_t loaded() const {
        const std::lock_guard guard(lock_);
        return loaded_.size();
    }

private:
    struct Loaded {
        std::vector<std::byte> record;
        std::uint32_t id = 0u;
        std::uint32_t users = 0u;
    };

    // Its own reading of the surfaces' section, made at the first model. Held by a pointer, so the class is of one size to
    // every file that includes it: with these members in the host's build alone, a test beside the host's library had the
    // lock at another place than the library did.
    struct Section;
    std::shared_ptr<Section> section_;
#if defined(NEBULA_RT_HOST)
    struct Section {
        std::vector<pbr::SurfaceRecord> bytes;
        std::optional<pbr::PbrPak> pak;
    };
    // Under lock_.
    bool open_section() {
        if (section_ == nullptr) {
            std::vector<std::byte> bytes;
            if (!rt::rt_pak_read(rt::kRtSurfacesPath, bytes)) {
                return false;  // no reader yet, or a pak without the section
            }
            section_ = std::make_shared<Section>();
            section_->bytes.resize((bytes.size() + sizeof(pbr::SurfaceRecord) - 1u) / sizeof(pbr::SurfaceRecord));
            std::memcpy(section_->bytes.data(), bytes.data(), bytes.size());
            std::string why;
            section_->pak = pbr::PbrPak::open(std::as_bytes(std::span(section_->bytes)).first(bytes.size()), why);
        }
        return section_->pak.has_value();
    }
#endif

    TextureStore* textures_ = nullptr;
    mutable std::mutex lock_;
    std::unordered_map<std::uint64_t, Loaded> loaded_;
};

}  // namespace galaxy::render::core
