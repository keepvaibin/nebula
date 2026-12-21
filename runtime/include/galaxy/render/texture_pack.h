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
// entries, unused ones evicted under a VRAM budget) and the dump writer. The texture cache uploads finished loads
// through its own staging and backend (any GPU API). Render thread only, except where noted.

#include "galaxy/render/gpu_types.h"
#include "galaxy/render/gpu_texture_backend.h"

#include <array>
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
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace galaxy::render {

// A DDS file's layout: levels are contiguous after the header(s).
enum class DdsFormat : std::uint8_t { Unknown, BC1, BC2, BC3, BC4, BC5, BC7, RGBA8, BGRA8 };
struct DdsLayout {
    DdsFormat format = DdsFormat::Unknown;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 0;
    std::array<std::size_t, NEBULA_TEXTURE_MAX_LEVELS> level_offset{};
    std::array<std::uint32_t, NEBULA_TEXTURE_MAX_LEVELS> row_bytes{};  // bytes of one row of blocks (or pixels)
    std::array<std::uint32_t, NEBULA_TEXTURE_MAX_LEVELS> rows{};       // rows of blocks (or pixels)
};
// BC1-BC5 and BC7 (DXT1/DXT3/DXT5/ATI1/ATI2/BC4U/BC5U or a DX10 header; sRGB forms as UNORM), DX10 R8G8B8A8 and
// B8G8R8A8, DX9 A8R8G8B8 and A8B8G8R8. False for anything else or a truncated file.
[[nodiscard]] bool parse_dds(std::span<const std::uint8_t> file, DdsLayout& out) noexcept;

// An image as RGBA8 levels (rows tightly packed, 4 bytes a texel): a PNG (stb_image) or a DDS (its levels decoded;
// generated below them when it has one). False when the file is unreadable or not a supported image.
struct TexturePackPixels {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::vector<std::uint8_t>> levels;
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
std::uint64_t texture_pack_staging_layout(std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                                          std::vector<std::uint64_t>& offsets, std::vector<std::uint32_t>& pitches);
[[nodiscard]] bool load_texture_pack_image(const std::filesystem::path& file, bool dds, TexturePackPixels& out,
                                           std::string* error);
// A mod's picture (its icon, banner or screenshots, as luma.json names them): a PNG or a JPEG, as levels. Refused,
// before it is decoded, when its header gives a side over `side_most`.
[[nodiscard]] bool load_mod_picture(const std::filesystem::path& file, std::uint32_t side_most, TexturePackPixels& out,
                                    std::string* error);
// RGBA8 rows (tightly packed) as a PNG file (stb_image_write); false when it could not be written.
bool write_png(const std::filesystem::path& file, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba);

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
    // A cache entry binds (or waits for) the slot: loads it if needed and keeps it resident.
    void add_user(std::uint32_t slot);
    void remove_user(std::uint32_t slot) noexcept;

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
    // A slot loading, loaded or uploading: its replacement is on its way.
    [[nodiscard]] bool coming(std::uint32_t slot) const noexcept;
    // The uploaded replacement of a slot pump handed out.
    void make_resident(std::uint32_t slot, TextureReplacement&& replacement);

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
        std::uint64_t uploads = 0;
        std::uint64_t upload_bytes = 0;
        std::uint64_t resident_bytes = 0;
        std::uint64_t resident = 0;
        std::uint64_t evictions = 0;
        std::uint64_t deferred = 0;
        std::uint64_t dumped = 0;
        std::uint64_t unnamed_dumps = 0;
        double index_ms = 0.0;
        double load_ms = 0.0;  // loader thread time of finished loads
    };
    [[nodiscard]] Stats stats() const noexcept;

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
    enum class SlotState : std::uint8_t { Idle, Loading, Ready, Uploading, Resident, Failed };
    struct Slot {
        SlotState state = SlotState::Idle;
        std::uint32_t users = 0;
        std::uint64_t last_use = 0;
        TextureReplacement replacement;
        std::unique_ptr<Load> ready;
    };

    std::unique_ptr<Load> load(const Record& record, std::uint32_t slot, std::uint64_t generation);
    void request(std::uint32_t slot);
    void evict_to_budget(std::uint64_t incoming);
    void clear_slots() noexcept;
    void publish_summary() const;
    void start_workers();
    void submit(std::function<void()> job);
    void worker_main();
    TextureBackend::UploadChunk take_staging(std::uint64_t size);
    std::vector<TextureBackend::UploadChunk> free_staging_;
    std::uint64_t free_staging_bytes_ = 0;
    void stop_workers() noexcept;

    TexturePackSettings settings_;
    std::function<TextureBackend::UploadChunk(std::uint64_t)> stager_;
    Maker maker_;
    std::shared_ptr<const Index> index_;
    std::vector<Slot> slots_;
    std::deque<std::uint32_t> ready_queue_;
    std::uint32_t outstanding_ = 0;  // slots loading or waiting for their upload
    std::uint32_t preload_cursor_ = 0;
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
    std::vector<std::unique_ptr<Load>> finished_;
    std::shared_ptr<Index> built_;
    std::uint64_t dumped_count_ = 0;
    std::uint64_t unnamed_dumps_ = 0;
    bool stopping_ = false;
    std::vector<std::thread> workers_;
};

}  // namespace galaxy::render
