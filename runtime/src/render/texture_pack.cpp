// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// texture_pack.cpp: the texture-pack index, loaders, resident replacements and dump writer (texture_pack.h).

#include "galaxy/render/texture_pack.h"
#include "galaxy/cpu_count.h"
#include "galaxy/path_text.h"
#include "galaxy/texture_categories.h"

#include "galaxy/crash_report.h"

#include "galaxy/render/render_config.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/windows_power.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <system_error>
#include <tuple>

namespace galaxy::render {

namespace {

constexpr std::uint32_t kPreloadOutstanding = 8u;
// Loads asked for at once for the textures in use: enough for the loader threads between two frames, few enough that what
// is drawn next need not wait behind a whole scene, and that decoded pictures do not pile up.
constexpr std::uint32_t kWantedOutstanding = 32u;
// Frames between two looks at the wanted slots without room, when nothing was given back: what is drawn changes.
constexpr std::uint64_t kWeighFrames = 30u;
// Where a converted Dolphin pack keeps its own files (galaxy/dolphin_pack.h).
constexpr std::string_view kDolphinKept = ".dolphin";

// A name in lower case if it is ASCII (pack names are), else empty.
std::string ascii_lower(const std::filesystem::path& name) {
    std::string out;
    for (const char c : galaxy::path_text(name)) {
        if (c == 0 || static_cast<unsigned char>(c) > 0x7F) return {};
        out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
    }
    return out;
}

std::string display(const std::filesystem::path& path) {
    return galaxy::path_text(path);
}

std::filesystem::path from_utf8(std::string_view text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

// A PNG as RGBA8 levels, its custom lower levels in place of generated ones where their size is right. `odd`: one is not.
bool load_png(const TexturePacks::Record& record, DecodedTexturePixels& out, std::string* error, bool& odd) {
    odd = false;
    if (!load_texture_pack_image(record.file, false, out, error)) return false;
    for (std::size_t level = 1; level < record.mips.size() && level < out.levels.size(); ++level) {
        if (record.mips[level].empty()) continue;
        DecodedTexturePixels mip;
        if (load_texture_pack_image(record.mips[level], false, mip, nullptr) && mip.width == std::max(1u, out.width >> level) &&
            mip.height == std::max(1u, out.height >> level)) {
            out.levels[level] = std::move(mip.levels[0]);
        } else {
            odd = true;  // the picture stays as it was before there was a smaller form
        }
    }
    return true;
}

}  // namespace

void TexturePacks::cook_later(const Record& record, const TexturePackCache::Key& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ || !to_cook_.insert(key.file.native()).second) return;
    cooks_.push_back([this, record, key] {
        DecodedTexturePixels pixels;
        bool odd = false;
        const bool read = load_png(record, pixels, nullptr, odd);
        const bool smaller = read && !odd && compress_texture_pack_pixels(pixels, block_forms_);
        if (read) cache_.write(key, smaller ? &pixels : nullptr);
        const std::lock_guard<std::mutex> done(mutex_);
        to_cook_.erase(key.file.native());
        cooked_now_ += smaller ? 1u : 0u;
        if (cooks_.empty() && cooked_now_ != 0u) {
            std::cerr << "[texture-pack] cooked " << std::exchange(cooked_now_, 0u) << " pictures for the next load\n";
        }
    });
    wake_.notify_one();
}

void TexturePacks::start_workers() {
    if (!workers_.empty()) return;
    stopping_ = false;
    // An eighth of the logical processors decode in the background, at least two.
    const unsigned count = std::max(2u, logical_cores() / 8u);
    for (unsigned i = 0; i < count; ++i) {
        workers_.emplace_back([this] { worker_main(); });
    }
}

void TexturePacks::shutdown() noexcept {
    stop_workers();
    clear_slots();
    index_.reset();
    dumped_.clear();
    configured_ = false;
}

void TexturePacks::stop_workers() noexcept {
    // A worker in a job finishes it at the normal priority: the caller waits for it (N-1072). Raised before the lock is
    // taken, as the pipeline workers are (P-333): a worker preempted inside it would hold the caller too.
    hurry(true);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        jobs_.clear();
        cooks_.clear();
        to_cook_.clear();
    }
    wake_.notify_all();
    for (std::thread& worker : workers_) {
        if (worker.joinable()) worker.join();
    }
    workers_.clear();
    hurry(false);
    scene_waits_ = false;
    drawn_waits_.reset();
    for (auto& chunk : free_staging_) TextureBackend::release_upload_chunk(chunk);
    free_staging_.clear();
    free_staging_bytes_ = 0u;
    std::lock_guard<std::mutex> lock(mutex_);
    finished_.clear();
    built_.reset();
}

void TexturePacks::submit(std::function<void()> job) {
    start_workers();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        jobs_.push_back(std::move(job));
    }
    wake_.notify_one();
}

void TexturePacks::set_hurried(bool scene_waits) noexcept {
    if (scene_waits == scene_waits_) return;
    scene_waits_ = scene_waits;
    hurry(scene_waits_ || drawn_is_late());
}

// True once a replacement of what is drawn has been on its way for kLate.
bool TexturePacks::drawn_is_late() noexcept {
    const bool coming = (outstanding_ != 0u || wanted_ != 0u) && std::any_of(slots_.begin(), slots_.end(), [this](const Slot& s) {
        return (s.state == SlotState::Loading || (s.state == SlotState::Wanted && !s.no_room)) && worth(s) == Worth::Drawn;
    });
    if (!coming) {
        drawn_waits_.reset();
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!drawn_waits_) drawn_waits_ = now;
    return now - *drawn_waits_ > kLate;
}

void TexturePacks::hurry(bool on) noexcept {
    const std::uint32_t changes = hurry_.load(std::memory_order_relaxed);
    if (((changes & 1u) != 0u) == on) return;
    hurry_.store(changes + 1u, std::memory_order_seq_cst);
    if (!on) return;  // each lowers itself before its next job
    // From outside: one at the lowest beside busy threads would not run to raise itself.
    for (std::thread& worker : workers_) {
        if (worker.joinable()) galaxy::host::raise_waited_thread(worker);
    }
}

void TexturePacks::settle_priority(std::uint32_t& seen) noexcept {
    // Read again after it is set: a raise may have come just before and been undone here.
    do {
        seen = hurry_.load(std::memory_order_seq_cst);
        galaxy::host::set_current_thread_waited_for((seen & 1u) != 0u);
    } while (hurry_.load(std::memory_order_seq_cst) != seen);
}

void TexturePacks::worker_main() {
    galaxy::host::name_current_thread(L"Nebula Texture Pack");
    // Nothing the frame waits on (replacements reach the renderer through ready_queue_ when done): below the frame's
    // threads where a core is contended, but for a scene that waits (set_hurried).
    std::uint32_t hurry = 0u;
    settle_priority(hurry);
    for (;;) {
        std::function<void()> job;
        bool cook = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !jobs_.empty() || (!cooking_ && !cooks_.empty()); });
            if (stopping_) return;
            cook = jobs_.empty();
            std::deque<std::function<void()>>& from = cook ? cooks_ : jobs_;
            job = std::move(from.front());
            from.pop_front();
            if (cook) cooking_ = true;
        }
        if (hurry_.load(std::memory_order_seq_cst) != hurry) settle_priority(hurry);
        try {
            job();
        } catch (const std::exception& error) {
            std::cerr << "[texture-pack] loader error: " << error.what() << '\n';
        }
        if (cook) {
            const std::lock_guard<std::mutex> lock(mutex_);
            cooking_ = false;
        }
    }
}

TextureBackend::UploadChunk TexturePacks::take_staging(std::uint64_t size) {
    {
        const std::lock_guard lock(mutex_);
        auto best = free_staging_.end();
        for (auto it = free_staging_.begin(); it != free_staging_.end(); ++it) {
            if (it->size >= size && (best == free_staging_.end() || it->size < best->size)) best = it;
        }
        if (best != free_staging_.end()) {
            TextureBackend::UploadChunk chunk = std::move(*best);
            free_staging_bytes_ -= chunk.size;
            free_staging_.erase(best);
            return chunk;
        }
    }
    return stager_(size);
}

void TexturePacks::retire_uploads(std::vector<TextureBackend::UploadChunk> uploads) {
    if (uploads.empty()) return;
    {
        const std::lock_guard lock(mutex_);
        // Reuse mapped buffers after their fence. This avoids repeated allocation/unmap driver stalls.
        constexpr std::uint64_t budget = 256ull << 20;
        for (auto& chunk : uploads) {
            if (chunk.size <= budget - free_staging_bytes_) {
                free_staging_bytes_ += chunk.size;
                free_staging_.push_back(std::move(chunk));
                chunk = {};
            }
        }
    }
    uploads.erase(std::remove_if(uploads.begin(), uploads.end(), [](const auto& chunk) { return chunk.size == 0u; }), uploads.end());
    if (uploads.empty()) return;
    using Chunks = std::vector<TextureBackend::UploadChunk>;
    // The deleter also runs if shutdown cancels a queued job. The buffers' fences have already passed.
    auto retired = std::shared_ptr<Chunks>(new Chunks(std::move(uploads)), [](Chunks* chunks) {
        for (auto& chunk : *chunks) TextureBackend::release_upload_chunk(chunk);
        delete chunks;
    });
    start_workers();
    {
        const std::lock_guard lock(mutex_);
        // Reclaim before decoding more images, keeping temporary upload memory bounded.
        jobs_.push_front([retired] {});
    }
    wake_.notify_one();
}

void TexturePacks::configure(const TexturePackSettings& settings) {
    const bool enable = settings.enabled && !settings.packs.empty();
    const bool was_enabled = configured_ && settings_.enabled && !settings_.packs.empty();
    const bool reindex = enable && (!was_enabled || settings.packs != settings_.packs ||
                                    settings.pack_categories_off != settings_.pack_categories_off ||
                                    settings.reload != settings_.reload);
    const bool disable = !enable && (was_enabled || !configured_);
    // Dumping covers textures decoded from now on: the cache decodes everything again.
    changed_ = changed_ || (configured_ && settings.dump != settings_.dump);
    configured_ = true;
    settings_ = settings;
    if (disable) {
        ++generation_;
        changed_ = changed_ || index_ != nullptr;
        index_.reset();
        clear_slots();
        publish_summary();
        return;
    }
    if (!reindex) {
        trim();
        return;
    }
    // The new index replaces the old one at a later pump; the old slots serve until then.
    const std::vector<std::filesystem::path> packs = settings_.packs;
    const std::vector<std::uint32_t> categories_off = settings_.pack_categories_off;
    const std::uint64_t generation = ++generation_;
    const std::uint64_t reload = settings_.reload;
    submit([this, packs, categories_off, generation, reload] {
        std::shared_ptr<Index> index = read_packs(packs, categories_off, generation);
        index->reload = reload;
        cache_.prune();
        std::lock_guard<std::mutex> lock(mutex_);
        // Two changes close together are read side by side: the one before, done last, never takes the last one's place.
        if (!built_ || built_->generation < generation) built_ = std::move(index);
    });
}

void TexturePacks::clear_slots() noexcept {
    slots_.clear();
    ready_queue_.clear();
    given_back_.clear();
    outstanding_ = 0;
    wanted_ = 0;
    weigh_at_ = 0;
    reserved_bytes_ = 0;
    refused_until_ = 0;
    preload_cursor_ = 0;
    preload_full_ = false;
    resident_bytes_ = 0;
    resident_count_ = 0;
}

std::shared_ptr<TexturePacks::Index> TexturePacks::read_packs(std::span<const std::filesystem::path> packs,
                                                              std::span<const std::uint32_t> categories_off,
                                                              std::uint64_t generation) {
    try {
        return build_index(packs, categories_off, generation);
    } catch (const std::exception& error) {
        std::cerr << "[texture-pack] the packs could not be read, none is shown: " << error.what() << '\n';
    }
    auto none = std::make_shared<Index>();
    none->generation = generation;
    return none;
}

std::shared_ptr<TexturePacks::Index> TexturePacks::build_index(std::span<const std::filesystem::path> packs,
                                                               std::span<const std::uint32_t> categories_off,
                                                               std::uint64_t generation) {
    const auto start = std::chrono::steady_clock::now();
    auto index = std::make_shared<Index>();
    index->generation = generation;
    // A file's name is the game's texture its folder and stem name (galaxy::textures::pack_file_key); without the
    // game's names (an old store) it answers to both of its names.
    index->named = galaxy::textures::wait_for_index();
    const std::string id = ascii_lower(texture_pack_game_id());
    const std::string region_free = id.substr(0, 3);
    struct Found {
        std::filesystem::path path;
        std::array<std::uint64_t, 2> keys;  // keys[1] == keys[0]: one name
        std::uint8_t level;
        bool arbitrary;
        bool dds;
        bool plain;
        std::pair<std::size_t, std::size_t> folder;  // priority: a later folder (and within one, a later pack by name) wins a name
    };
    std::vector<Found> found;
    for (std::size_t f = 0; f < packs.size(); ++f) {
        const std::filesystem::path& root = packs[f];
        const std::uint32_t off = f < categories_off.size() ? categories_off[f] : 0u;
        std::error_code error;
        if (!std::filesystem::is_directory(root, error)) continue;
        ++index->folders;
        // Game folders: <root>/<GameID>, its 3-letter region-free prefix, or the same one or two levels down (a pack
        // unpacked into its own folder). The root itself always counts too: it is one, holds none (a mod's textures/
        // folder), or has a converted pack's files beside a game folder that was left or added later.
        std::vector<std::filesystem::path> games{root};
        const std::string root_name = ascii_lower(root.filename());
        if (root_name != id && root_name != region_free) {
            for (auto it = std::filesystem::recursive_directory_iterator(
                     root, std::filesystem::directory_options::skip_permission_denied, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
                if (it.depth() > 2) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_directory(error)) continue;
                const std::string name = ascii_lower(it->path().filename());
                if (name == kDolphinKept) {
                    it.disable_recursion_pending();
                } else if (name == id || name == region_free) {
                    games.push_back(it->path());
                    it.disable_recursion_pending();
                }
            }
        }
        // Packs side by side in one folder: by name, a later one winning a name (as later folders do). The root is first:
        // a game folder's file wins over one beside it.
        std::sort(games.begin(), games.end());
        for (std::size_t g = 0; g < games.size(); ++g) {
            const std::filesystem::path& game = games[g];
            const bool beside = g == 0u && games.size() > 1u;  // what lies beside the game folders
            const auto priority = std::pair{f, g};
            for (auto it = std::filesystem::recursive_directory_iterator(
                     game, std::filesystem::directory_options::skip_permission_denied, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
                std::error_code kind;
                if (it->is_directory(kind)) {
                    // A converted Dolphin pack's own files; beside this game's folders, any release's folder.
                    const std::string name = ascii_lower(it->path().filename());
                    if (name == kDolphinKept ||
                        (beside && name.starts_with(region_free) && (name.size() == region_free.size() || name.size() == id.size()))) {
                        it.disable_recursion_pending();
                    }
                    continue;
                }
                if (!it->is_regular_file(kind)) continue;
                const std::string ext = ascii_lower(it->path().extension());
                const bool dds = ext == ".dds";
                if (!dds && ext != ".png") continue;
                const std::string stem = display(it->path().stem());
                const std::filesystem::path relative = it->path().lexically_relative(game);
                // Beside the game folders only the pictures of the game's textures are the pack's, not its other pictures.
                if (!beside) ++index->files;
                if (galaxy::textures::is_dolphin_pack_name(stem)) {
                    if (!beside) index->dolphin.push_back(galaxy::generic_path_text(relative));
                    continue;
                }
                const std::string folder = galaxy::generic_path_text(relative.parent_path());
                const std::optional<galaxy::textures::PackFileName> name = galaxy::textures::parse_pack_file(folder, stem);
                if (!name) continue;
                std::array<std::uint64_t, 2> keys = name->keys;
                if (index->named) {
                    const std::uint64_t key = galaxy::textures::pack_file_key(*name);
                    if (galaxy::textures::find_name(key) == nullptr) {
                        if (name->level == 0u && !beside) index->unknown.push_back(galaxy::generic_path_text(relative));
                        continue;
                    }
                    keys = {key, key};
                }
                if (beside) ++index->files;
                using galaxy::textures::Category;
                const Category category = galaxy::textures::category_of_pack_texture(keys[0], folder);
                if ((off & galaxy::textures::category_bit(category)) != 0u) continue;
                // What is drawn texel for texel: its hard edges and small writing stay whole.
                const bool plain = category == Category::Hud || category == Category::Menus || category == Category::Icons ||
                                   category == Category::Fonts;
                found.push_back({it->path(), keys, name->level, name->arbitrary, dds, plain, priority});
            }
        }
    }
    // Deterministic: the latest folder first, a DDS before a PNG of the same name, then by path.
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        if (a.folder != b.folder) return a.folder > b.folder;
        if (a.dds != b.dds) return a.dds;
        return a.path < b.path;
    });
    for (const Found& f : found) {
        if (f.level != 0u) continue;
        bool added = false;
        for (std::size_t k = 0; k < f.keys.size(); ++k) {
            if (k != 0u && f.keys[k] == f.keys[0]) break;
            if (index->names.count(f.keys[k]) != 0u) {
                if (k == 0u) ++index->shadowed;
                continue;
            }
            if (!added) {
                Record record{};
                record.file = f.path;
                record.dds = f.dds;
                record.arbitrary = f.arbitrary;
                record.plain = f.plain;
                index->records.push_back(std::move(record));
                added = true;
            }
            index->names.emplace(f.keys[k], static_cast<std::uint32_t>(index->records.size() - 1u));
        }
    }
    // Custom lower levels (PNG): _mip<n> beside a PNG base of the same folder.
    for (const Found& f : found) {
        if (f.level == 0u || f.dds) continue;
        const auto it = index->names.find(f.keys[0]);
        if (it == index->names.end()) continue;
        Record& record = index->records[it->second];
        if (record.dds || record.file.parent_path() != f.path.parent_path()) continue;
        if (record.mips.size() <= f.level) record.mips.resize(f.level + 1u);
        if (record.mips[f.level].empty()) {
            record.mips[f.level] = f.path;
            ++index->levels;
        }
    }
    index->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return index;
}

std::uint32_t TexturePacks::find(std::uint64_t name) const noexcept {
    if (!enabled() || name == 0u) return kNone;
    const auto it = index_->names.find(name);
    return it != index_->names.end() ? it->second : kNone;
}

TexturePacks::Replacing TexturePacks::replacing() const noexcept {
    if (!configured_ || !settings_.enabled || settings_.packs.empty()) return Replacing::Off;
    return index_ != nullptr && index_->generation == generation_ ? Replacing::Live : Replacing::Pending;
}

const TextureReplacement* TexturePacks::resident(std::uint32_t slot) const noexcept {
    return slot < slots_.size() && slots_[slot].state == SlotState::Resident ? &slots_[slot].replacement : nullptr;
}

std::filesystem::path TexturePacks::file(std::uint32_t slot) const {
    return index_ && slot < index_->records.size() ? index_->records[slot].file : std::filesystem::path{};
}

void TexturePacks::add_user(std::uint32_t slot) {
    if (slot >= slots_.size()) return;
    Slot& s = slots_[slot];
    ++s.users;
    s.last_use = frame_;
    if (s.state == SlotState::Idle) {
        s.state = SlotState::Wanted;
        s.no_room = false;
        s.asked = ++asks_;
        ++wanted_;
    }
}

void TexturePacks::remove_user(std::uint32_t slot) noexcept {
    if (slot >= slots_.size() || slots_[slot].users == 0u) return;
    Slot& s = slots_[slot];
    --s.users;
    s.last_use = frame_;
    if (s.users == 0u) {
        weigh_at_ = 0u;
        if (s.state == SlotState::Wanted) {
            s.state = SlotState::Idle;
            --wanted_;
        }
    }
}

void TexturePacks::request(std::uint32_t slot) {
    if (!index_ || slot >= slots_.size()) return;
    Slot& s = slots_[slot];
    if (s.state != SlotState::Idle && s.state != SlotState::Wanted) return;
    if (s.state == SlotState::Wanted) --wanted_;
    s.state = SlotState::Loading;
    s.no_room = false;
    s.reserved = s.bytes;
    reserved_bytes_ += s.reserved;
    ++outstanding_;
    const std::shared_ptr<const Index> index = index_;
    const std::uint64_t generation = generation_;
    submit([this, index, slot, generation] {
        std::unique_ptr<Load> result;
        try {
            result = load(index->records[slot], slot, generation);
        } catch (const std::exception& error) {
            std::cerr << "[texture-pack] skipped " << display(index->records[slot].file.filename()) << ": " << error.what() << '\n';
        } catch (...) {
            std::cerr << "[texture-pack] skipped " << display(index->records[slot].file.filename()) << '\n';
        }
        if (!result) {
            // It has ended all the same: else its slot stays on its way, and one of the outstanding loads, for good.
            result = std::make_unique<Load>();
            result->slot = slot;
            result->generation = generation;
            result->failed = true;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        finished_.push_back(std::move(result));
    });
}

// Asks for the loads of the wanted slots, those the scene draws first, else in the order they came. One the budget has no
// room for, even in the place of all that is worth less, is not loaded: it is weighed again when room was given back, and
// every kWeighFrames, for what is drawn changes.
void TexturePacks::ask_wanted() {
    if (wanted_ == 0u || !index_) return;
    const bool weigh = frame_ >= weigh_at_;
    std::vector<std::pair<Worth, std::uint32_t>> wanted;
    for (std::uint32_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].state == SlotState::Wanted && (weigh || !slots_[i].no_room)) wanted.emplace_back(worth(slots_[i]), i);
    }
    if (wanted.empty()) return;
    if (weigh) weigh_at_ = frame_ + kWeighFrames;
    std::sort(wanted.begin(), wanted.end(), [this](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : slots_[a.second].asked < slots_[b.second].asked;
    });
    const std::uint64_t most = budget();
    const Less lesser = less();
    for (const auto& [value, i] : wanted) {
        Slot& s = slots_[i];
        // A size not known yet counts as one byte: the load says it.
        if (most != 0u && taken_bytes() + std::max<std::uint64_t>(s.bytes, 1u) > most + lesser.than(value)) {
            s.no_room = true;
            continue;
        }
        if (outstanding_ >= kWantedOutstanding) {
            if (weigh) weigh_at_ = 0u;  // the rest is weighed when a load has ended
            break;
        }
        request(i);
    }
}

std::unique_ptr<TexturePacks::Load> TexturePacks::load(const Record& record, std::uint32_t slot,
                                                       std::uint64_t generation) {
    // A crash while this image loads names it (NEB-T01).
    const galaxy::crash::ScopedActivity activity(galaxy::crash::Activity::TexturePack, record.file);
    const auto start = std::chrono::steady_clock::now();
    auto result = std::make_unique<Load>();
    result->slot = slot;
    result->generation = generation;
    std::string error;
    // A PNG arrives in its smaller form when the cache has it. Else it arrives as it is, and is cooked afterwards: no
    // picture waits for the encoder, and none changes while it is shown.
    TexturePackCache::Key key;
    TexturePackCache::Found cached = TexturePackCache::Found::None;
    if (!record.dds && !record.plain && (block_forms_.bc7 || block_forms_.rgb565) && cache_.on()) {
        std::vector<std::filesystem::path> sources{record.file};
        sources.insert(sources.end(), record.mips.begin(), record.mips.end());
        key = cache_.key(sources, block_forms_);
        cached = cache_.read(key, result->pixels);
    }
    bool odd = false;
    if (cached == TexturePackCache::Found::Cooked) {
        ++from_cache_;
    } else if (record.dds ? !load_texture_pack_image(record.file, true, result->pixels, &error, block_forms_)
                          : !load_png(record, result->pixels, &error, odd)) {
        std::cerr << "[texture-pack] skipped " << display(record.file.filename()) << ": " << error << '\n';
        result->failed = true;
    } else if (cached == TexturePackCache::Found::None && !key.file.empty() && !odd) {
        cook_later(record, key);
    }
    if (!result->failed && stager_) {
        // Staged here: the render thread then only records the copies (a 2048x8192 chain is 89 MB to write).
        TexturePackPixels& pixels = result->pixels;
        pixels.level_count = static_cast<std::uint32_t>(pixels.levels.size());
        const std::uint64_t size = texture_pack_staging_layout(pixels.format, pixels.width, pixels.height,
                                                               pixels.level_count, pixels.offsets, pixels.pitches);
        try {
            TextureBackend::UploadChunk chunk = take_staging(size);
            if (chunk.cpu_base != nullptr) {
                for (std::uint32_t l = 0; l < pixels.level_count; ++l) {
                    const std::uint32_t bytes = pixels.row_bytes(l);
                    for (std::uint32_t row = 0; row < pixels.rows(l); ++row) {
                        std::memcpy(chunk.cpu_base + pixels.offsets[l] + static_cast<std::uint64_t>(row) * pixels.pitches[l],
                                    pixels.levels[l].data() + static_cast<std::size_t>(row) * bytes, bytes);
                    }
                }
                pixels.levels.clear();
                pixels.levels.shrink_to_fit();
                pixels.staging = std::move(chunk);
            }
        } catch (const std::exception& error) {
            // Out of upload memory: the render thread stages it (or fails it) instead.
            std::cerr << "[texture-pack] staging " << display(record.file.filename()) << ": " << error.what() << '\n';
            pixels.offsets.clear();
            pixels.pitches.clear();
        }
        if (pixels.staging && maker_) {
            // Its texture too: new GPU memory takes the driver milliseconds, which here no frame waits for.
            try {
                TextureBackend::MadeTexture made = maker_(pixels);
                if (made.texture) pixels.made = std::move(made);
            } catch (const std::exception& error) {
                // Out of video memory now: the render thread tries again when it uploads it.
                std::cerr << "[texture-pack] texture for " << display(record.file.filename()) << ": " << error.what() << '\n';
            }
        }
    }
    result->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}

std::uint64_t TexturePacks::budget() const noexcept {
    const std::uint64_t set = settings_.budget_bytes;
    if (frame_ >= refused_until_) return set;
    return set == 0u ? refused_bytes_ : std::min(set, refused_bytes_);
}

TexturePacks::Less TexturePacks::less() const noexcept {
    Less out;
    for (const Slot& s : slots_) {
        if (s.state != SlotState::Resident) continue;
        const Worth value = worth(s);
        if (value == Worth::Unused) out.than_held += s.replacement.bytes;
        if (value != Worth::Drawn) out.than_drawn += s.replacement.bytes;
    }
    return out;
}

void TexturePacks::evict(std::uint32_t slot) {
    Slot& s = slots_[slot];
    resident_bytes_ -= s.replacement.bytes;
    --resident_count_;
    ++evictions_;
    // Entries that bound it hold their own reference: the GPU keeps it until their fence.
    s.replacement = {};
    if (s.users == 0u) {
        s.state = SlotState::Idle;
        return;
    }
    s.state = SlotState::Wanted;
    s.no_room = true;
    s.asked = ++asks_;
    ++wanted_;
    given_back_.push_back(slot);
}

void TexturePacks::evict_until(std::uint64_t incoming, std::vector<std::uint32_t> from) {
    const auto rank = [this](std::uint32_t i) {
        const Slot& s = slots_[i];
        const std::uint64_t drawn = s.users == 0u || s.drawn == kNever ? 0u : s.drawn + 1u;
        return std::tuple{worth(s), drawn, s.last_use, i};
    };
    std::sort(from.begin(), from.end(), [&rank](std::uint32_t a, std::uint32_t b) { return rank(a) < rank(b); });
    for (const std::uint32_t slot : from) {
        if (taken_bytes() + incoming <= budget()) break;
        evict(slot);
    }
}

bool TexturePacks::make_room(std::uint64_t incoming, Worth value) {
    const std::uint64_t most = budget();
    if (most == 0u || taken_bytes() + incoming <= most) return true;
    if (taken_bytes() + incoming > most + less().than(value)) return false;
    std::vector<std::uint32_t> lesser;
    for (std::uint32_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].state == SlotState::Resident && worth(slots_[i]) < value) lesser.push_back(i);
    }
    evict_until(incoming, std::move(lesser));
    return true;
}

// The budget moved: over a smaller one, what is worth the least goes first, and what is drawn too when the rest is not enough.
void TexturePacks::trim() {
    weigh_at_ = 0u;
    if (budget() == 0u || taken_bytes() <= budget()) return;
    std::vector<std::uint32_t> all;
    for (std::uint32_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].state == SlotState::Resident) all.push_back(i);
    }
    evict_until(0u, std::move(all));
}

// A load that found no room: its staging buffer goes back to the loaders.
void TexturePacks::drop_load(Slot& slot) {
    if (slot.ready && slot.ready->pixels.staging) {
        std::vector<TextureBackend::UploadChunk> unused;
        unused.push_back(std::move(*slot.ready->pixels.staging));
        slot.ready->pixels.staging.reset();
        retire_uploads(std::move(unused));
    }
    slot.ready.reset();
}

std::uint64_t texture_pack_staging_layout(TexelFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                          std::vector<std::uint64_t>& offsets, std::vector<std::uint32_t>& pitches) {
    offsets.assign(levels, 0u);
    pitches.assign(levels, 0u);
    std::uint64_t size = 0;
    for (std::uint32_t l = 0; l < levels; ++l) {
        const std::uint32_t lw = std::max<std::uint32_t>(1u, width >> l);
        const std::uint32_t lh = std::max<std::uint32_t>(1u, height >> l);
        size = (size + TextureBackend::kPlacementAlignment - 1u) &
               ~static_cast<std::uint64_t>(TextureBackend::kPlacementAlignment - 1u);
        offsets[l] = size;
        pitches[l] = (texel_row_bytes(format, lw) + TextureBackend::kPitchAlignment - 1u) & ~(TextureBackend::kPitchAlignment - 1u);
        size += static_cast<std::uint64_t>(pitches[l]) * texel_rows(format, lh);
    }
    return size;
}

namespace {
std::mutex s_summary_mutex;
TexturePacks::Summary s_summary;
}  // namespace

void TexturePacks::publish_summary() const {
    Summary summary{};
    if (index_) {
        summary.indexed = true;
        summary.textures = index_->records.size();
        summary.levels = index_->levels;
        summary.folders = index_->folders;
        summary.dolphin = index_->dolphin;
        summary.unknown = index_->unknown;
    }
    const std::lock_guard<std::mutex> lock(s_summary_mutex);
    s_summary = std::move(summary);
}

TexturePacks::Summary TexturePacks::summary() {
    const std::lock_guard<std::mutex> lock(s_summary_mutex);
    return s_summary;
}

bool TexturePacks::uploading(std::uint32_t slot) const noexcept {
    return slot < slots_.size() && slots_[slot].state == SlotState::Uploading;
}

bool TexturePacks::coming(std::uint32_t slot) const noexcept {
    if (slot >= slots_.size()) return false;
    const SlotState state = slots_[slot].state;
    return state == SlotState::Loading || state == SlotState::Ready || state == SlotState::Uploading ||
           (state == SlotState::Wanted && !slots_[slot].no_room);
}

bool TexturePacks::pump(std::vector<std::pair<std::uint32_t, TexturePackPixels>>& uploads, std::uint64_t bytes_most) {
    bool changed = std::exchange(changed_, false);
    std::vector<std::unique_ptr<Load>> finished;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (built_ && built_->generation == generation_) {
            index_ = std::move(built_);
            changed = true;
            clear_slots();
            slots_.resize(index_->records.size());
            preload_start_ns_ = static_cast<std::uint64_t>(
                std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1));
            std::cerr << "[texture-pack] index folders=" << index_->folders << " files=" << index_->files
                      << " textures=" << index_->records.size() << " levels=" << index_->levels
                      << " shadowed=" << index_->shadowed << " dolphin=" << index_->dolphin.size()
                      << " unknown=" << index_->unknown.size() << " named=" << index_->named << " ms=" << index_->ms << '\n';
            for (const std::string& name : index_->dolphin) {
                std::cerr << "[texture-pack] a Dolphin name, left out (import the pack as a mod to convert it): " << name << '\n';
            }
            for (const std::string& name : index_->unknown) {
                std::cerr << "[texture-pack] names none of the game's textures: " << name << '\n';
            }
            publish_summary();
        }
        built_.reset();
        finished.swap(finished_);
    }
    for (auto& load : finished) {
        if (load->generation != generation_ || load->slot >= slots_.size() ||
            slots_[load->slot].state != SlotState::Loading) {
            continue;
        }
        ++loads_;
        load_ms_ += load->ms;
        Slot& s = slots_[load->slot];
        release(s);
        weigh_at_ = 0u;
        if (load->failed) {
            ++load_failures_;
            --outstanding_;
            s.state = SlotState::Failed;
            continue;
        }
        const TexturePackPixels& pixels = load->pixels;
        s.bytes = 0u;
        if (pixels.staging && pixels.level_count != 0u) {
            const std::size_t last = pixels.level_count - 1u;
            s.bytes = pixels.offsets[last] + static_cast<std::uint64_t>(pixels.pitches[last]) * pixels.rows(last);
        }
        for (const auto& level : pixels.levels) s.bytes += level.size();
        s.reserved = s.bytes;
        reserved_bytes_ += s.reserved;
        s.state = SlotState::Ready;
        ready_queue_.push_back(load->slot);
        s.ready = std::move(load);
    }
    ask_wanted();
    hurry(scene_waits_ || drawn_is_late());
    // The rest of the packs, once what is in use is asked for, as far as there is room beside it.
    if (index_ && settings_.preload) {
        const std::uint64_t most = budget();
        preload_full_ = false;
        for (; preload_cursor_ < slots_.size() && outstanding_ < kPreloadOutstanding; ++preload_cursor_) {
            if (slots_[preload_cursor_].state != SlotState::Idle) continue;
            preload_full_ = most != 0u && taken_bytes() + std::max<std::uint64_t>(slots_[preload_cursor_].bytes, 1u) > most;
            if (preload_full_) break;
            request(preload_cursor_);
        }
    }
    std::uint64_t handed = 0;
    const bool hand_out = uploads.empty();
    while (hand_out && !ready_queue_.empty() && handed < bytes_most) {
        const std::uint32_t i = ready_queue_.front();
        ready_queue_.pop_front();
        Slot& s = slots_[i];
        if (s.state != SlotState::Ready || !s.ready) continue;
        --outstanding_;
        release(s);
        if (!make_room(s.bytes, worth(s))) {
            // No room, nor lesser ones enough to make it: the game's own texture stays, and it is asked for again when there
            // is (ask_wanted). One nothing uses waits for the preload to come to it again.
            drop_load(s);
            if (s.users == 0u) {
                s.state = SlotState::Idle;
                preload_cursor_ = std::min(preload_cursor_, i);
            } else {
                s.state = SlotState::Wanted;
                s.no_room = true;
                ++wanted_;
                ++deferred_;
            }
            continue;
        }
        s.reserved = s.bytes;
        reserved_bytes_ += s.reserved;
        s.state = SlotState::Uploading;
        uploads.emplace_back(i, std::move(s.ready->pixels));
        s.ready.reset();
        handed += s.bytes;
    }
    if (settings_.preload && preload_start_ns_ != 0u && outstanding_ == 0u &&
        (preload_cursor_ >= slots_.size() || preload_full_)) {
        const auto now = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1));
        std::cerr << "[texture-pack] preloaded resident=" << resident_count_ << " mb=" << (resident_bytes_ >> 20u)
                  << " ms=" << (now - preload_start_ns_) / 1000000u << " from_cache=" << from_cache_.load() << '\n';
        preload_start_ns_ = 0;
    }
    return changed;
}

void TexturePacks::make_resident(std::uint32_t slot, TextureReplacement&& replacement) {
    if (slot >= slots_.size() || slots_[slot].state != SlotState::Uploading) return;
    Slot& s = slots_[slot];
    release(s);
    if (!replacement.texture) {
        ++load_failures_;
        s.state = SlotState::Failed;
        return;
    }
    s.replacement = std::move(replacement);
    // The LOD shift is the texture store's: it knows the size of each game texture a replacement stands for.
    s.replacement.lod_shift = 0.0f;
    s.replacement.arbitrary = index_ && slot < index_->records.size() && index_->records[slot].arbitrary;
    s.state = SlotState::Resident;
    s.last_use = frame_;
    resident_bytes_ += s.replacement.bytes;
    ++resident_count_;
    ++uploads_;
    upload_bytes_ += s.replacement.bytes;
}

void TexturePacks::refuse(std::uint32_t slot) noexcept {
    if (slot >= slots_.size() || slots_[slot].state != SlotState::Uploading) return;
    Slot& s = slots_[slot];
    release(s);
    ++deferred_;
    if (++s.refusals >= 3u) {
        s.state = SlotState::Failed;
        ++load_failures_;
        return;
    }
    refused_bytes_ = std::max<std::uint64_t>(resident_bytes_, 1u);
    refused_until_ = frame_ + kRefusedFrames;
    s.no_room = true;
    s.state = s.users == 0u ? SlotState::Idle : SlotState::Wanted;
    if (s.users != 0u) ++wanted_;
}

void TexturePacks::dump(std::uint64_t name, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba) {
    if (!dumping() || rgba == nullptr || width == 0u || height == 0u || name == 0u) return;
    if (!dumped_.insert(name).second) return;
    const std::filesystem::path folder = settings_.dumps / texture_pack_game_id();
    std::vector<std::uint8_t> pixels(rgba, rgba + static_cast<std::size_t>(width) * height * 4u);
    submit([this, folder, name, width, height, pixels = std::move(pixels)]() mutable {
        (void)galaxy::textures::wait_for_index();
        const galaxy::textures::TextureName* const known = galaxy::textures::find_name(name);
        if (known == nullptr) {
            std::lock_guard<std::mutex> lock(mutex_);
            ++unnamed_dumps_;
            return;
        }
        // Where a pack puts it: <category>/<model>/<texture>.png or <category>/<file>.png.
        const std::filesystem::path path =
            folder / from_utf8(std::string(galaxy::textures::category_folder(known->category)) + "/" + known->name + ".png");
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (std::filesystem::exists(path, error)) return;
        // Written beside and renamed: a reader never sees a partial file.
        std::filesystem::path partial = path;
        partial += ".part";
        if (write_png(partial, width, height, pixels.data())) {
            std::filesystem::rename(partial, path, error);
            if (!error) {
                std::lock_guard<std::mutex> lock(mutex_);
                ++dumped_count_;
                return;
            }
        }
        std::filesystem::remove(partial, error);
    });
}

void TexturePacks::write_slots(std::ostream& out) const {
    static constexpr const char* kStates[] = {"idle", "wanted", "loading", "loaded", "uploading", "resident", "failed"};
    static constexpr const char* kWorths[] = {"unused", "held", "drawn"};
    for (std::uint32_t i = 0; i < slots_.size(); ++i) {
        const Slot& s = slots_[i];
        if (s.users == 0u || !index_) continue;
        const std::filesystem::path& file = index_->records[i].file;
        out << "[texture-pack] slot " << i << ' ' << display(file.parent_path().filename()) << '/' << display(file.filename())
            << ' ' << kStates[static_cast<unsigned>(s.state)] << (s.state == SlotState::Wanted && s.no_room ? " no-room" : "")
            << ' ' << kWorths[static_cast<unsigned>(worth(s))] << " users=" << s.users << " size=" << s.replacement.width << 'x'
            << s.replacement.height << " levels=" << s.replacement.levels << " bytes=" << (s.replacement.bytes != 0u ? s.replacement.bytes : s.bytes)
            << '\n';
    }
}

TexturePacks::Stats TexturePacks::stats() const noexcept {
    Stats stats{};
    stats.hurried = (hurry_.load(std::memory_order_relaxed) & 1u) != 0u;
    if (index_) {
        stats.names = index_->records.size();
        stats.files = index_->files;
        stats.folders = index_->folders;
        stats.levels = index_->levels;
        stats.dolphin = index_->dolphin.size();
        stats.unknown = index_->unknown.size();
        stats.index_ms = index_->ms;
    }
    stats.loads = loads_;
    stats.load_failures = load_failures_;
    stats.uploads = uploads_;
    stats.upload_bytes = upload_bytes_;
    stats.resident_bytes = resident_bytes_;
    stats.resident = resident_count_;
    stats.evictions = evictions_;
    stats.deferred = deferred_;
    for (std::uint32_t i = 0; i < slots_.size(); ++i) {
        const Slot& s = slots_[i];
        if (s.users == 0u) continue;
        ++stats.in_use;
        stats.coming += coming(i) ? 1u : 0u;
        stats.no_room += s.state == SlotState::Wanted && s.no_room ? 1u : 0u;
    }
    stats.budget_bytes = budget();
    stats.loading = outstanding_;
    stats.load_ms = load_ms_;
    std::lock_guard<std::mutex> lock(mutex_);
    stats.dumped = dumped_count_;
    stats.unnamed_dumps = unnamed_dumps_;
    return stats;
}

}  // namespace galaxy::render
