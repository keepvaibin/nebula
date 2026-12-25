// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The game's pictures and the importer's copies of them without their dither (cook/undither.rs). A traced surface reads the
// copy by its record; what the raster still draws beside the traced picture (a sky's dome, a room that fades) named the
// disc's own texture, and showed the squares the surfaces beside it had lost. In the Ray Traced look a draw's texture list
// names the copy too, wherever it is loaded. The Original and Enhanced looks draw the disc's picture, and so does a texture a
// texture pack replaces. A picture is known by its image (NebulaTexture.image_id), which every record of it carries.
// Header-only: clean_pictures_tests.cpp.

#include "galaxy/render/pbr/surface_record.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace galaxy::render::core {

class CleanPictures {
public:
    // The game registered texture `id`, which shows the file's image `image` under the name `name`; or freed it. Any thread,
    // the first before a list can name it. The store gives an id once.
    void note(std::uint32_t id, std::uint64_t image, std::uint64_t name) {
        if (id != 0u && image != 0u) {
            const std::lock_guard guard(lock_);
            images_[id] = Of{image, name};
            if (id > last_.load(std::memory_order_relaxed)) {
                last_.store(id, std::memory_order_release);
            }
        }
    }
    void forget(std::uint32_t id) {
        const std::lock_guard guard(lock_);
        images_.erase(id);
    }

    // Render thread from here. A model came whose surface shows `image` by its clean copy `picture`, or it went.
    void add(std::uint64_t image, std::uint64_t picture) {
        std::vector<Copy>& copies = copies_[image];
        const auto at = std::find_if(copies.begin(), copies.end(), [&](const Copy& copy) { return copy.picture == picture; });
        if (at != copies.end()) {
            ++at->users;
            return;
        }
        copies.push_back(Copy{picture, 1u});
        ++changes_;
    }
    void remove(std::uint64_t image, std::uint64_t picture) {
        const auto of = copies_.find(image);
        if (of == copies_.end()) {
            return;
        }
        std::vector<Copy>& copies = of->second;
        const auto at = std::find_if(copies.begin(), copies.end(), [&](const Copy& copy) { return copy.picture == picture; });
        if (at == copies.end() || --at->users != 0u) {
            return;
        }
        copies.erase(at);
        if (copies.empty()) {
            copies_.erase(of);
        }
        ++changes_;
    }
    // What the texture packs replace, one number (TextureStore::texture_pack_replace_key).
    void packs(std::uint64_t key) noexcept {
        if (packs_ != key) {
            packs_ = key;
            ++changes_;
        }
    }
    // Every model is told again (a new device).
    void clear() {
        copies_.clear();
        ++changes_;
    }

    struct Found {
        std::uint64_t picture = 0u;  // the copy's hash (rt_pictures.h); 0: it has none
        std::uint64_t name = 0u;     // the name a texture pack replaces the game's picture by
    };
    // The clean copy of what texture `id` shows. A target a pass draws into and a movie's planes are no file's picture, and
    // their ids (NEBULA_TEXTURE_TARGET, NEBULA_TEXTURE_MOVIE_Y) lie past every one the store gave: none is looked up.
    [[nodiscard]] Found find(std::uint32_t id) {
        if (copies_.empty() || id > last_.load(std::memory_order_acquire)) {
            return {};
        }
        if (known_at_ != changes_) {
            known_.clear();
            known_at_ = changes_;
        }
        if (id >= known_.size()) {
            known_.resize(std::size_t{id} + 1u);
        }
        Known& known = known_[id];
        if (!known.asked) {
            known.asked = true;
            const std::lock_guard guard(lock_);
            if (const auto of = images_.find(id); of != images_.end()) {
                if (const auto copies = copies_.find(of->second.image); copies != copies_.end()) {
                    // Two where one surface repeats the picture and another holds its edge: the same but for the rim.
                    known.found = Found{copies->second.front().picture, of->second.name};
                }
            }
        }
        return known.found;
    }
    // Moves whenever an answer of `find` may, or what the packs replace.
    [[nodiscard]] std::uint64_t changes() const noexcept { return changes_; }

private:
    struct Of {
        std::uint64_t image = 0u;
        std::uint64_t name = 0u;
    };
    struct Copy {
        std::uint64_t picture = 0u;
        std::uint32_t users = 0u;
    };
    struct Known {
        Found found{};
        bool asked = false;
    };
    std::mutex lock_;
    std::unordered_map<std::uint32_t, Of> images_;  // under lock_
    std::atomic<std::uint32_t> last_{0u};           // the largest id in it so far; written under lock_
    std::unordered_map<std::uint64_t, std::vector<Copy>> copies_;
    std::vector<Known> known_;  // by texture, as of known_at_
    std::uint64_t changes_ = 1u, known_at_ = 0u;
    std::uint64_t packs_ = 0u;
};

// The texture a draw samples for the game's `texture`. Host: traced() (the look is Ray Traced), replaced(name) (a texture pack
// shows its own for that name, or may once the packs are listed), loaded(picture) -> the copy's texture, 0 while it has no image.
template <class Host>
[[nodiscard]] std::uint32_t drawn_picture(CleanPictures& pictures, Host&& host, std::uint32_t texture) {
    if (texture == 0u || !host.traced()) {
        return texture;
    }
    const CleanPictures::Found clean = pictures.find(texture);
    if (clean.picture == 0u || host.replaced(clean.name)) {
        return texture;
    }
    const std::uint32_t copy = host.loaded(clean.picture);
    return copy != 0u ? copy : texture;
}

// What a table's pictures were taken for, one number: the store's revision, the copies known, and the look.
[[nodiscard]] constexpr std::uint64_t pictures_revision(std::uint64_t store, std::uint64_t copies, bool traced) noexcept {
    return (store + copies) << 1u | (traced ? 1u : 0u);
}

// Whether a surface's record is its plain one (rt_pictures.h kRtPlainModel) with another picture in the place of the
// disc's and nothing else changed: that picture is the disc's without its dither. A finished picture (cook/finished.rs) has
// its painted light out and stands with other numbers: the raster, which adds no light for it, never shows that one.
[[nodiscard]] inline bool only_the_picture_differs(pbr::SurfaceRecord made, pbr::SurfaceRecord plain) noexcept {
    for (pbr::SurfaceRecord* const record : {&made, &plain}) {
        const std::uint32_t map = record->words[11] & pbr::kNoTexture;
        if (map == pbr::kNoTexture) {
            return false;
        }
        if ((record->words[14] & pbr::kNoTexture) == map) {
            record->words[14] = (record->words[14] & ~pbr::kNoTexture) | (pbr::kNoTexture - 1u);  // its light is the picture's too
        }
        record->words[11] &= ~pbr::kNoTexture;
    }
    return made == plain;
}

}  // namespace galaxy::render::core
