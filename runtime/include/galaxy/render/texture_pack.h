// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Texture packs: higher-resolution replacements for the game's textures, by the game's own texture names (the store's
// names table, galaxy/texture_categories.h):
//   <pack>/[<GameID or its 3-letter prefix>/]**/<model>/<texture>[_arb][_mip<n>].png|.dds   a model's texture
//   <pack>/[<GameID or its 3-letter prefix>/]**/<file>[_arb][_mip<n>].png|.dds              a texture file's (bti, tpl)
// The folders above are the pack's own (dumps sort them by category). _mip<n>: a custom lower level; _arb: levels with
// content of their own. A replacement is sampled with the game texture's normalized coordinates at any size; its sampler
// LOD range shifts by log2 of the scale (TextureHandle::lod_shift). A Dolphin pack (tex1_ names) is converted to these
// names once, when its mod is imported or first found (galaxy/dolphin_pack.h); the index leaves tex1_ files out.
//
// TexturePacks owns the index of every pack folder (the player's pack and the mods' textures/ folders, a later folder
// winning a name; built on a loader thread), the loaders (PNG through stb_image, DDS BC1-BC7 through bcdec or 32-bit
// RGBA/BGRA, to RGBA8 levels, missing levels generated), the resident replacements (shared by the texture cache's
// entries, held to a VRAM budget: Worth) and the dump writer. A PNG is also cooked to BC7 (or RGB565) where nobody sees
// the difference (picture_codecs.h compress_texture_pack_pixels) and kept on the disk (texture_pack_cache.h). The load
// that finds none shows the PNG as it is and cooks it afterwards, for the next time: a first load waits for no encoder. The texture cache uploads finished loads
// through its own staging and backend (any GPU API). Render thread only, except where noted.

#include "galaxy/render/gpu_types.h"
#include "galaxy/render/gpu_texture_backend.h"
#include "galaxy/render/picture_codecs.h"
#include "galaxy/render/texture_pack_cache.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <nebula_cooked_texture.h>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace galaxy::render {

// A pack's picture on its way to the GPU: its levels (picture_codecs.h), and what a loader thread of this renderer made of
// them.
struct TexturePackPixels : DecodedTexturePixels {
    // Staged by a loader thread (TexturePacks::set_stager): the levels in an upload buffer, in the texture cache's
    // layout (offsets and row pitches by level); `levels` is then empty and level_count gives their number.
    std::optional<TextureBackend::UploadChunk> staging;
    std::vector<std::uint64_t> offsets;
    std::vector<std::uint32_t> pitches;
    std::uint32_t level_count = 0;
    // Made by the loader thread with the staging (TexturePacks::set_maker): the texture its levels are copied into.
    std::optional<TextureBackend::MadeTexture> made;
};
// The upload layout of RGBA8 levels: each level at a placement-aligned offset, rows at pitch-aligned strides.
// Returns the total size.
std::uint64_t texture_pack_staging_layout(TexelFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                          std::vector<std::uint64_t>& offsets, std::vector<std::uint32_t>& pitches);

// What replacements may take of the GPU's memory when the player chose no number, followed once a second as the game's own
// use of it moves (its picture's size, ray tracing): what the device's budget leaves beside the rest of the game and an
// eighth kept free; at most half the budget, a quarter where the GPU shares the computer's memory; and never less than
// 2.0.0 gave every device, 2,048 MB or half its budget.
class TexturePackRoom {
public:
    static constexpr std::uint64_t kStep = 256ull << 20u;
    // Looks that have to agree before it moves: textures on their way in or out are counted wrongly for a moment.
    static constexpr unsigned kLooks = 3u;

    [[nodiscard]] static constexpr std::uint64_t least(std::uint64_t budget) noexcept {
        return std::min<std::uint64_t>(2048ull << 20u, budget / 2u);
    }
    // `usage` of `budget` is in use, `held` of it by replacements.
    [[nodiscard]] static constexpr std::uint64_t room(std::uint64_t budget, std::uint64_t usage, std::uint64_t held,
                                                      bool shared) noexcept {
        const std::uint64_t low = least(budget), high = std::max(low, shared ? budget / 4u : budget / 2u);
        const std::uint64_t rest = (usage > held ? usage - held : 0u) + budget / 8u;
        return std::clamp(budget > rest ? budget - rest : 0u, low, high);
    }
    // A look at the device's memory: whether `now` is another number since. Down as soon as kLooks looks agree, up by a step
    // or more only, so that it does not swing.
    bool look(std::uint64_t budget, std::uint64_t usage, std::uint64_t held, bool shared) noexcept {
        const std::uint64_t seen = room(budget, usage, held, shared);
        if (now_ == 0u || seen == now_ || (seen > now_ && seen - now_ < kStep) || (looks_ != 0u && (seen > now_) != (nearest_ > now_))) {
            looks_ = 0u;
            if (now_ != 0u) return false;
            now_ = seen;
            return true;
        }
        nearest_ = looks_ == 0u ? seen : seen > now_ ? std::min(nearest_, seen) : std::max(nearest_, seen);
        if (++looks_ < kLooks) return false;
        now_ = nearest_;
        looks_ = 0u;
        return true;
    }
    [[nodiscard]] std::uint64_t now() const noexcept { return now_; }
    void restart() noexcept { *this = {}; }

private:
    std::uint64_t now_ = 0u;      // 0: not looked yet, or the device tells no budget
    std::uint64_t nearest_ = 0u;  // of the looks that would move it, the one that moves it least
    unsigned looks_ = 0u;
};

struct TexturePackSettings {
    bool enabled = true;
    bool preload = false;
    bool dump = false;
    std::vector<std::filesystem::path> packs;  // pack folders, a later one winning a name
    std::vector<std::uint32_t> pack_categories_off;  // by folder: the categories left out (galaxy::textures)
    std::filesystem::path dumps;               // dumps go to <dumps>/<GameID>
    std::uint64_t budget_bytes = 0;
    // Dev Mode's textures reload (mod_plugins.h texture_reload_asked): another number builds the index again from the
    // files as they are now, with the same folders.
    std::uint64_t reload = 0;
    bool operator==(const TexturePackSettings&) const = default;
};

// A GPU-resident replacement: the cache binds `texture` in place of the decoded game texture.
struct TextureReplacement {
    gpu::TextureRef texture;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 0;
    float lod_shift = 0.0f;  // log2(replacement width / game width); a pack's is set by the texture store as it binds one
    bool arbitrary = false;          // _arb: its level n shows where the game shows its level n
    std::uint64_t bytes = 0;
};

class TexturePacks {
public:
    static constexpr std::uint32_t kNone = ~0u;
    // The game id until the host sets the disc's (set_texture_pack_game_id).
    static constexpr const char* kGameId = "RMGE01";

    TexturePacks() = default;
    TexturePacks(const TexturePacks&) = delete;
    TexturePacks& operator=(const TexturePacks&) = delete;
    ~TexturePacks() { shutdown(); }

    // Applies changed settings: new folders or enabling rebuild the index on a loader thread.
    void configure(const TexturePackSettings& settings);
    // Upload buffers for the loaders (any thread): finished loads arrive staged, so the render thread only records
    // their copies. Without one (tests), loads arrive as levels the caller stages.
    void set_stager(std::function<TextureBackend::UploadChunk(std::uint64_t)> stager) { stager_ = std::move(stager); }
    // The textures for the loaders (any thread): a staged load also arrives with the texture it is copied into (written
    // already where the renderer writes textures from the CPU), so the render thread never waits for new GPU memory or a
    // CPU copy. Set with the stager, before any load.
    using Maker = std::function<TextureBackend::MadeTexture(const TexturePackPixels& staged)>;
    void set_maker(Maker maker) { maker_ = std::move(maker); }
    // A loaded scene waits for its replacements: the loaders run at the normal priority meanwhile, else at the lowest (beside
    // a full processor that is seconds a picture, and the scene would start without them). Render thread, as pump. pump does
    // the same by itself once a replacement of what is drawn has been on its way for longer than kLate: a counter's icons are
    // made after the scene's wait. With processor to spare a load has ended by then, and play goes on beside the lowest.
    void set_hurried(bool scene_waits) noexcept;
    static constexpr std::chrono::milliseconds kLate{250};
    // The block formats the renderer's GPU samples: such DDS files are uploaded as they are. Set with the stager.
    void set_block_forms(BlockForms forms) { block_forms_ = forms; }
    // Where the cooked forms of PNG pictures are kept; empty (the default): they are not kept. Before any load.
    void set_cache_folder(std::filesystem::path folder) { cache_.set_folder(std::move(folder)); }
    void shutdown() noexcept;

    [[nodiscard]] bool enabled() const noexcept { return settings_.enabled && index_ != nullptr; }
    [[nodiscard]] bool dumping() const noexcept { return settings_.dump && !settings_.dumps.empty(); }
    // The settings' reload number the live index was built for (0 before any index).
    [[nodiscard]] std::uint64_t live_reload() const noexcept { return index_ != nullptr ? index_->reload : 0u; }
    // The replacement slot for a texture by its name hash (a record's name_hash), or kNone.
    [[nodiscard]] std::uint32_t find(std::uint64_t name) const noexcept;
    // Which of the game's maps the packs replace, as of the newest settings (configure): Off with no pack on; Pending
    // while the index for them is still being built (any map may be replaced then: find answers for the settings
    // before); Live once the live index is theirs (find answers exactly).
    enum class Replacing : std::uint8_t { Off, Pending, Live };
    [[nodiscard]] Replacing replacing() const noexcept;
    // The live index's generation (0: none): another with every index made live.
    [[nodiscard]] std::uint64_t live_generation() const noexcept { return index_ != nullptr ? index_->generation : 0u; }
    // Null until the slot's texture is on the GPU.
    [[nodiscard]] const TextureReplacement* resident(std::uint32_t slot) const noexcept;
    // The file a slot loads from (traces).
    [[nodiscard]] std::filesystem::path file(std::uint32_t slot) const;
    // A cache entry binds (or waits for) the slot: it is loaded as soon as the budget has room for it (pump).
    void add_user(std::uint32_t slot);
    void remove_user(std::uint32_t slot) noexcept;
    // A draw of this frame names a texture the slot stands for.
    void note_drawn(std::uint32_t slot) noexcept {
        if (slot < slots_.size()) slots_[slot].drawn = frame_;
    }

    // Which replacements the budget is for when not all of them fit, the least first: those no loaded texture has; those of
    // a loaded texture nothing drew for kDrawnFrames; those the scene draws. One comes in for lesser ones only, the longest
    // out of use first, never for its equal, so what is drawn stays and two never take each other's place in turn. One that
    // finds no room waits and is asked for again when there is.
    enum class Worth : std::uint8_t { Unused, Held, Drawn };
    static constexpr std::uint64_t kDrawnFrames = 600u;
    // The slots in use that gave their place to one worth more since the last call: their entries show the game's own
    // textures again and wait (they stay the slot's users).
    [[nodiscard]] std::vector<std::uint32_t> take_given_back() { return std::exchange(given_back_, {}); }

    void begin_frame() noexcept { ++frame_; }
    // Called only after the upload fence: large driver allocations retire on a loader, never in a present.
    void retire_uploads(std::vector<TextureBackend::UploadChunk> uploads);
    // Once per frame: publishes a finished index (returns true: every cached texture must be looked up again) and,
    // when `uploads` is empty, hands out finished loads to upload (slot and pixels, up to a byte budget). The cache
    // uploads them over the next frames (uploading()) and calls make_resident for each.
    // `bytes_most`: the most handed out a frame (at least one load).
    static constexpr std::uint64_t kUploadBytesPerFrame = 48ull << 20;
    static constexpr std::uint64_t kUploadBytesHurried = 256ull << 20;
    bool pump(std::vector<std::pair<std::uint32_t, TexturePackPixels>>& uploads,
              std::uint64_t bytes_most = kUploadBytesPerFrame);
    // A slot pump handed out and not yet made resident (false for one of an index replaced since).
    [[nodiscard]] bool uploading(std::uint32_t slot) const noexcept;
    // A slot asked for, loading, loaded or uploading: its replacement is on its way. Not one there is no room for.
    [[nodiscard]] bool coming(std::uint32_t slot) const noexcept;
    // The uploaded replacement of a slot pump handed out (one without a texture failed for good).
    void make_resident(std::uint32_t slot, TextureReplacement&& replacement);
    // The bytes of the replacements on the GPU and of those on their way there.
    [[nodiscard]] std::uint64_t held_bytes() const noexcept { return taken_bytes(); }
    // The device had no memory for a slot pump handed out: it waits as if over the budget, which is held to what is
    // resident for kRefusedFrames.
    void refuse(std::uint32_t slot) noexcept;
    static constexpr std::uint64_t kRefusedFrames = 600u;

    // Dump mode: writes a texture's base level once, by its name hash, as <dumps>/<GameID>/<category folder>/<name>.png
    // (on a loader thread; a hash the names table lacks is counted, not written).
    void dump(std::uint64_t name, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba);

    struct Stats {
        std::uint64_t names = 0;
        std::uint64_t files = 0;
        std::uint64_t folders = 0;
        std::uint64_t levels = 0;
        std::uint64_t dolphin = 0;
        std::uint64_t unknown = 0;
        std::uint64_t loads = 0;
        std::uint64_t load_failures = 0;
        bool hurried = false;  // the loaders run at the normal priority (set_hurried)
        std::uint64_t uploads = 0;
        std::uint64_t upload_bytes = 0;
        std::uint64_t resident_bytes = 0;
        std::uint64_t resident = 0;
        std::uint64_t evictions = 0;
        std::uint64_t deferred = 0;   // loads that found no room, since the start
        std::uint64_t loading = 0;    // loads on their way, those nothing uses too
        std::uint64_t in_use = 0;     // slots a loaded texture has
        std::uint64_t coming = 0;     // of them, those on their way
        std::uint64_t no_room = 0;    // of them, those waiting for room
        std::uint64_t budget_bytes = 0;
        std::uint64_t dumped = 0;
        std::uint64_t unnamed_dumps = 0;
        double index_ms = 0.0;
        double load_ms = 0.0;  // loader thread time of finished loads
    };
    [[nodiscard]] Stats stats() const noexcept;
    // A line a slot in use: its file, state, worth and bytes (--diagnostics memory, every ten seconds).
    void write_slots(std::ostream& out) const;

    // The last index's census for the settings menu (any thread): textures, custom levels, files left out.
    struct Summary {
        bool indexed = false;
        std::uint64_t textures = 0;
        std::uint64_t levels = 0;
        std::uint64_t folders = 0;
        std::vector<std::string> dolphin;  // tex1_ files not converted (a pack outside the mods)
        std::vector<std::string> unknown;  // files naming none of the game's textures
    };
    [[nodiscard]] static Summary summary();

    // The index of these folders (tests: synchronous).
    struct Record {
        std::filesystem::path file;
        bool dds = false;
        bool arbitrary = false;                   // _arb
        bool plain = false;                       // of the HUD, a menu, an icon or a font: stays RGBA8
        std::vector<std::filesystem::path> mips;  // custom lower levels (_mip<n>) by level; empty where absent
    };
    struct Index {
        std::vector<Record> records;
        std::unordered_map<std::uint64_t, std::uint32_t> names;  // name hash -> record
        std::uint64_t files = 0;
        std::uint64_t folders = 0;
        std::uint64_t levels = 0;     // custom lower levels (_mip<n>) of the textures
        std::uint64_t shadowed = 0;   // names an earlier pack also has (the later pack's file is used)
        bool named = false;           // the game's names were known: each file has one name, unknown ones are listed
        std::vector<std::string> dolphin;  // tex1_ files (not converted)
        std::vector<std::string> unknown;  // files naming none of the game's textures
        double ms = 0.0;
        std::uint64_t generation = 0;
        std::uint64_t reload = 0;  // the settings' reload number it was built for
    };
    // build_index, or an empty index when it threw: replacing() is Pending no longer than the packs are being read.
    [[nodiscard]] static std::shared_ptr<Index> read_packs(std::span<const std::filesystem::path> packs,
                                                           std::span<const std::uint32_t> categories_off,
                                                           std::uint64_t generation);
    [[nodiscard]] static std::shared_ptr<Index> build_index(std::span<const std::filesystem::path> packs,
                                                            std::span<const std::uint32_t> categories_off,
                                                            std::uint64_t generation);

private:
    struct Load {
        std::uint32_t slot = kNone;
        std::uint64_t generation = 0;
        TexturePackPixels pixels;
        double ms = 0.0;
        bool failed = false;
    };
    // Wanted: a texture has it and its load is not asked for yet (or not again: no_room).
    enum class SlotState : std::uint8_t { Idle, Wanted, Loading, Ready, Uploading, Resident, Failed };
    static constexpr std::uint64_t kNever = ~std::uint64_t{0};
    struct Slot {
        SlotState state = SlotState::Idle;
        bool no_room = false;  // Wanted: the budget had no room for it when it was last weighed
        std::uint8_t refusals = 0;  // refuse(): the third is final
        std::uint32_t users = 0;
        std::uint64_t last_use = 0;
        std::uint64_t drawn = kNever;   // the frame a draw last named it
        std::uint64_t asked = 0;        // its place among the wanted ones
        std::uint64_t bytes = 0;        // what its levels take, known from its first load on
        std::uint64_t reserved = 0;     // of the budget, for a load or an upload on its way
        TextureReplacement replacement;
        std::unique_ptr<Load> ready;
    };

    std::unique_ptr<Load> load(const Record& record, std::uint32_t slot, std::uint64_t generation);
    // Puts a PNG's cooked form in the cache, after the loads that wait and one picture at a time.
    void cook_later(const Record& record, const TexturePackCache::Key& key);
    void request(std::uint32_t slot);
    [[nodiscard]] Worth worth(const Slot& slot) const noexcept {
        if (slot.users == 0u) return Worth::Unused;
        return slot.drawn != kNever && frame_ - slot.drawn <= kDrawnFrames ? Worth::Drawn : Worth::Held;
    }
    [[nodiscard]] std::uint64_t budget() const noexcept;
    // Resident, or promised to a load or an upload on its way.
    [[nodiscard]] std::uint64_t taken_bytes() const noexcept { return resident_bytes_ + reserved_bytes_; }
    // What the resident replacements worth less than each worth hold.
    struct Less {
        std::uint64_t than_held = 0, than_drawn = 0;
        [[nodiscard]] std::uint64_t than(Worth worth) const noexcept {
            return worth == Worth::Drawn ? than_drawn : worth == Worth::Held ? than_held : 0u;
        }
    };
    [[nodiscard]] Less less() const noexcept;
    // Lesser replacements than `worth` go until `incoming` bytes fit; false, and none goes, when they are not enough.
    bool make_room(std::uint64_t incoming, Worth worth);
    // Those of `from` go, those worth the least first and of these the longest out of use, until `incoming` bytes fit.
    void evict_until(std::uint64_t incoming, std::vector<std::uint32_t> from);
    void evict(std::uint32_t slot);
    void trim();
    void ask_wanted();
    void drop_load(Slot& slot);
    void release(Slot& slot) noexcept {
        reserved_bytes_ -= slot.reserved;
        slot.reserved = 0u;
    }
    void clear_slots() noexcept;
    void publish_summary() const;
    void start_workers();
    void submit(std::function<void()> job);
    void hurry(bool on) noexcept;
    void settle_priority(std::uint32_t& seen) noexcept;  // the calling loader's, for hurry_
    [[nodiscard]] bool drawn_is_late() noexcept;
    void worker_main();
    TextureBackend::UploadChunk take_staging(std::uint64_t size);
    std::vector<TextureBackend::UploadChunk> free_staging_;
    std::uint64_t free_staging_bytes_ = 0;
    void stop_workers() noexcept;

    TexturePackSettings settings_;
    std::function<TextureBackend::UploadChunk(std::uint64_t)> stager_;
    std::atomic<std::uint32_t> hurry_{0u};  // counts hurry's changes: odd while someone waits for the loaders
    bool scene_waits_ = false;
    std::optional<std::chrono::steady_clock::time_point> drawn_waits_;  // since when a drawn texture's load is on its way
    Maker maker_;
    BlockForms block_forms_;
    TexturePackCache cache_;
    std::atomic<std::uint32_t> from_cache_{0u};  // PNG pictures read cooked (the preload's line)
    std::shared_ptr<const Index> index_;
    std::vector<Slot> slots_;
    std::deque<std::uint32_t> ready_queue_;
    std::uint32_t outstanding_ = 0;  // slots loading or waiting for their upload
    std::uint32_t wanted_ = 0;       // slots Wanted
    std::uint64_t asks_ = 0;
    std::uint64_t weigh_at_ = 0;     // the frame the wanted slots without room are weighed again; earlier when room was made
    std::uint64_t reserved_bytes_ = 0;
    std::uint64_t refused_until_ = 0;  // refuse(): the budget is refused_bytes_ until this frame
    std::uint64_t refused_bytes_ = 0;
    std::vector<std::uint32_t> given_back_;
    std::uint32_t preload_cursor_ = 0;
    bool preload_full_ = false;  // the next slot to preload has no room
    std::uint64_t preload_start_ns_ = 0;  // steady clock at the index swap; 0 once the preload is reported
    bool configured_ = false;
    bool changed_ = false;  // the cache must look its textures up again
    std::uint64_t generation_ = 0;
    std::uint64_t frame_ = 0;
    std::uint64_t resident_bytes_ = 0;
    std::uint64_t resident_count_ = 0;
    std::uint64_t uploads_ = 0;
    std::uint64_t upload_bytes_ = 0;
    std::uint64_t evictions_ = 0;
    std::uint64_t deferred_ = 0;
    std::uint64_t loads_ = 0;
    std::uint64_t load_failures_ = 0;
    double load_ms_ = 0.0;
    std::unordered_set<std::uint64_t> dumped_;

    // Shared with the loader threads (mutex_).
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    std::deque<std::function<void()>> cooks_;
    std::unordered_set<std::filesystem::path::string_type> to_cook_;  // entries in cooks_ or being cooked
    bool cooking_ = false;
    std::uint32_t cooked_now_ = 0u;  // since the last line in the log
    std::vector<std::unique_ptr<Load>> finished_;
    std::shared_ptr<Index> built_;
    std::uint64_t dumped_count_ = 0;
    std::uint64_t unnamed_dumps_ = 0;
    bool stopping_ = false;
    std::vector<std::thread> workers_;
};

}  // namespace galaxy::render
