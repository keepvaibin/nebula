#pragma once

// TextureStore: textures by id. A service copies an image's levels into mapped staging memory on the calling thread
// and queues the work; the render thread applies the queue at the first walk of the list submitted after it.
// Replacements (texture packs, movies) take an id's place in `handle`.

#include "galaxy/platform_time.h"
#include "galaxy/windows_api.h"

#include "galaxy/render/device_gate.h"
#include "galaxy/render/gpu_texture_backend.h"
#include "galaxy/render/movie_playback.h"
#include "galaxy/render/texture_pack.h"
#include "galaxy/render/texture_sampler.h"

#include <nebula_frame_list.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <nebula_cooked_texture.h>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct NebulaTexture;
struct NebulaTextureImage;

namespace galaxy::render {

struct RenderConfig;

struct RGBA8 {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

namespace detail {
// One level of a record (nebula_cooked_texture.h: its texels from `texels`, `width` x `height`) as RGBA8.
void expand_record_level(std::uint8_t layout, const std::uint8_t* texels, std::uint32_t width, std::uint32_t height,
                         RGBA8* out);
// Whether a record's levels (`texels`, the first level's first) were drawn by hand rather than made smaller from the
// first. Each level (while it holds 4 texels or more a side) is compared with the first level made smaller by a box
// filter the ways tools make levels: colour in sRGB values or in linear light, straight or premultiplied by alpha, and
// one-bit alpha kept or cut at half again. A level whose mean colour (weighted by alpha) or mean alpha is more than
// kAuthoredLevelsChange 255ths from every such copy's marks the record: Beach Bowl's sea bed (its far levels the water's
// blue) measures 105, a fade into the distance its alpha's change. Of the game's 197 textures with levels, 72 are
// marked; copies made in linear light or premultiplied (smoke, cloud maps) no longer read as drawn by hand.
// The cook makes the same judgement once (cook/texture.rs authored_levels, NEBULA_TEXTURE_AUTHORED_LEVELS); the store
// runs this one only for a record the game made (NEBULA_TEXTURE_MADE), once when it is registered or its bytes change.
inline constexpr double kAuthoredLevelsChange = 8.0;
[[nodiscard]] bool authored_levels(std::uint8_t layout, const std::uint8_t* texels, std::uint32_t width,
                                   std::uint32_t height, std::uint32_t levels);
// Whether an image (a record's image_id) is a picture of lava whose levels were drawn by hand: red with yellow veins at the
// first, one flat yellow at the last, so that the level a draw reads is the lava's colour. The game draws every lava of
// its models with one of four, and which models those are no other data says: Freezeflame's volcano calls its lava "Red_v".
[[nodiscard]] bool lava_picture(std::uint64_t image_id) noexcept;
// How many times authored_levels has run in this process (texture_pack_tests: a restage runs it no more).
[[nodiscard]] std::uint64_t authored_judgements() noexcept;
}  // namespace detail

// What a draw needs to bind one texture map.
struct TextureHandle {
    gpu::TextureObject* resource = nullptr;
    std::uint32_t srv_index = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t mip_levels = 1;
    // Levels below the first were made by the cook, not the game's: what a draw reads of them is the look's
    // (core::take_made_levels).
    bool generated_mips = false;
    // A replacement: width/height stay the game texture's, the resource is larger by 2^(lod_shift / 16) and
    // samplers shift their LOD range by that much.
    float lod_shift = 0.0f;
    bool lod_arbitrary = false;  // its levels pair with the game's by index (make_sampler_key)
    // The game's own levels were drawn by hand (detail::authored_levels): a draw shows the level the game showed.
    bool authored_levels = false;
    // Such levels of a picture of lava (detail::lava_picture), a replacement's too.
    bool lava = false;
};

class TextureStore {
public:
    static constexpr std::uint32_t kTargetBit = 0x80000000u;
    static_assert(kTargetBit == NEBULA_TEXTURE_TARGET, "a target's id as the game reads it (nebula_frame_list.h)");
    [[nodiscard]] static constexpr bool is_target(std::uint32_t id) noexcept { return (id & kTargetBit) != 0u; }

    struct Ops;
    // The operations change an image some draw may show (an update, one made again smaller or whole):
    // a list drawn with them is no repeat of the one before (render_core.cpp list_still_run). Null: none.
    [[nodiscard]] static bool updates_images(const Ops* ops) noexcept;
    // The operations free an id: its image goes when the operations after these are applied (held_frees_). Null: none.
    [[nodiscard]] static bool frees_images(const Ops* ops) noexcept;

    bool initialize(gpu::Device* device, DeviceGate& gate);
    void shutdown();
    // After shutdown, on a new device with the gate closed: every live image queued again under its id.
    void restart(gpu::Device* device);

    // Any thread. The image's bytes are read before these return.
    [[nodiscard]] std::uint32_t register_image(const NebulaTextureImage& image);
    void update_image(std::uint32_t id, const void* bytes, std::uint32_t size);
    void free_image(std::uint32_t id);
    // Any thread. A registered image's mean colour, each texel weighted by its alpha (R << 24 | G << 16 | B << 8 | A,
    // A the mean alpha), from its smallest level of at most kMeanTexels texels, worked out at the first ask and kept
    // until its bytes change; 0 for an id with no image, a target, or one too large to read at once (the tracer's
    // particle lamps: rt_effect_lamps, the colour a sprite gives its light).
    [[nodiscard]] std::uint32_t mean_colour(std::uint32_t id);
    static constexpr std::uint32_t kMeanTexels = 4096u;
    [[nodiscard]] std::uint32_t new_target();
    // Render thread, each frame after begin_frame and once before the first picture: whether the look samples the levels
    // the cook made (Enhanced and Ray Traced; Original reads the first alone: core::take_made_levels). A picture staged
    // from then on has them or not by it, and one made the other way is made again while it draws as it is, at most
    // kFollowPerFrame pictures or kFollowBytesPerFrame a frame, so a change of look holds no frame up.
    void follow_made_levels(bool wanted);
    static constexpr std::uint64_t kFollowBytesPerFrame = 8ull << 20u;
    static constexpr std::uint32_t kFollowPerFrame = 32u;
    // What was queued since the last call: the render thread applies it when the list after it first walks.
    [[nodiscard]] std::shared_ptr<Ops> take_ops();

    // Render thread.
    void begin_frame(unsigned frame_slot, unsigned frames_in_flight);
    // Applies `ops` through this frame's upload list, after release_held. Its frees are held while the list they came
    // with walks.
    void apply_ops(Ops& ops, std::vector<std::uint32_t>& freed);
    // At each list's first walk: the frees the last list came with go, and their ids, targets too, join `freed`.
    void release_held(std::vector<std::uint32_t>& freed);
    [[nodiscard]] TextureHandle handle(std::uint32_t id);
    // Bumps whenever `handle` of a live id changes.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    // A list that keeps its texture handles from walk to walk (Vulkan's bound tables) names texture `id` again by this.
    void touch(std::uint32_t id) noexcept {
        if (id < entries_.size() && entries_[id] != nullptr) {
            entries_[id]->named = frame_;
            if (entries_[id]->pack_slot != TexturePacks::kNone) packs_.note_drawn(entries_[id]->pack_slot);
            backend_.note_named(entries_[id]->current.resource);
        }
    }
    // At a frame boundary, with the adapter's video memory `usage` and its `budget` (0: not known): past the budget, the textures
    // that no frame in flight names give back their top levels, the least recently named first, the largest first among equals,
    // at most kReduceBytesPerBatch freed a batch and one batch every kReduceBatchFrames. A texture is never blank: the old one
    // draws until the smaller one (made from the game's image with its top levels left out, by the next take_ops) takes its place,
    // and a texture a walk names again is made whole again the same way while there is room (up to 90 % of the budget; past
    // that the textures nothing names make it). Memory comes back as the frames that
    // may read the old texture finish (and, on Direct3D 12, when a whole heap empties). Render thread.
    void enforce_budget(std::uint64_t usage, std::uint64_t budget);
    static constexpr std::uint64_t kReduceBytesPerBatch = 64ull << 20u;
    static constexpr std::uint64_t kRestoreBytesPerFrame = 32ull << 20u;
    // Frames after the device refuses a texture for want of video memory with no texture made whole again (10 s at 60).
    static constexpr std::uint64_t kRefusedHoldFrames = 600u;
    static constexpr std::uint64_t kReduceBatchFrames = 12u;
    struct BudgetStats {
        std::uint32_t resident = 0, reduced = 0;  // ids with a texture, ids whose top levels are left out now
        std::uint64_t resident_bytes = 0, reduced_bytes = 0;  // what the textures hold; what the reduced ones leave out
        std::uint64_t reductions = 0, freed_bytes = 0, restores = 0;  // since the start
        // Ids whose record's lower levels the cook made, and of them those whose lower levels are on the GPU now.
        std::uint32_t made = 0, made_held = 0;
    };
    [[nodiscard]] BudgetStats budget_stats() const;
    // The bytes of the staging chunks that exist now (in use, kept for frames in flight, or spare), any thread.
    [[nodiscard]] static std::uint64_t staging_bytes() noexcept;

    // A view slot for a picture the renderer owns; retire_view returns both after the frame's fence.
    [[nodiscard]] std::uint32_t allocate_view() {
        ++views_changed_;
        return allocate_srv_index();
    }
    void retire_view(std::uint32_t index, gpu::TextureRef picture) {
        ++views_changed_;
        retire(std::move(picture), index);
    }
    // Counts the renderer's own views made and given up: a target's picture moved to another view, came or went
    // (core::TargetSlots are written again after one).
    [[nodiscard]] std::uint64_t views_changed() const noexcept { return views_changed_; }

    [[nodiscard]] const TextureBackend& backend() const noexcept { return backend_; }
    [[nodiscard]] TextureBackend& backend() noexcept { return backend_; }

    // Texture packs (texture_pack.h). apply_texture_packs runs once per frame after the upload list is set: uploads
    // finished replacements and swaps them in; a new index or a changed dump mode looks every texture up again.
    void configure_texture_packs(const TexturePackSettings& settings);
    void apply_texture_packs();
    // A loaded scene waits for the replacements of the textures it made (NEBULA_OPTION_SCENE_TEXTURES). Any thread: the
    // texture operations queued so far (a count that only grows), those the render thread has applied, and the
    // replacements of applied textures still loading or uploading (not 0 either while the packs are still being read).
    [[nodiscard]] std::uint64_t queued_ops();
    [[nodiscard]] std::uint64_t applied_ops() const noexcept { return applied_ops_.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint32_t replacements_coming() const noexcept {
        return replacements_coming_.load(std::memory_order_acquire);
    }
    // While a scene waits for them behind its loading screen: more of each frame goes to their uploads.
    void set_replacements_hurried(bool hurried) noexcept { replacements_hurried_.store(hurried, std::memory_order_relaxed); }
    [[nodiscard]] TexturePacks::Stats texture_pack_stats() const noexcept { return packs_.stats(); }
    [[nodiscard]] std::uint64_t texture_pack_bytes() const noexcept { return packs_.held_bytes(); }
    [[nodiscard]] std::uint64_t texture_pack_live_reload() const noexcept { return packs_.live_reload(); }
    // What the packs replace, for the tracer's cooked micromaps (core/rt_glue.cpp): 0 with no pack on, kPackPending while
    // the index for the newest settings is built (every map may be replaced), else the live index's generation (then
    // texture_pack_replaces answers exactly). A change of key decides every cooked micromap again.
    static constexpr std::uint64_t kPackPending = ~std::uint64_t{0};
    [[nodiscard]] std::uint64_t texture_pack_replace_key() const noexcept {
        switch (packs_.replacing()) {
        case TexturePacks::Replacing::Off: return 0u;
        case TexturePacks::Replacing::Pending: return kPackPending;
        case TexturePacks::Replacing::Live: break;
        }
        return packs_.live_generation();
    }
    // Whether the live packs replace the game's map of this name hash (a record's name_hash).
    [[nodiscard]] bool texture_pack_replaces(std::uint64_t name_hash) const noexcept { return packs_.find(name_hash) != TexturePacks::kNone; }

    // The movie: `frame`'s planes as textures NEBULA_TEXTURE_MOVIE_Y, _U and _V until the next call; null: none.
    void set_movie_override(const MovieFrameMark& mark, const MovieFrame* frame);
    [[nodiscard]] bool movie_override_active() const noexcept { return movie_active_; }
    // The shown movie's MovieFrame::chroma_siting; 0 with none. Its draw reads it in view_flags (movie.hlsl).
    [[nodiscard]] std::uint8_t movie_chroma_siting() const noexcept { return movie_active_ ? movie_siting_ : 0u; }

private:
    using ChunkRef = std::shared_ptr<TextureBackend::UploadChunk>;
    // A stage whose levels the load workers write (stage's `defer`; texture_store.cpp).
    struct Pending;
    struct Staged {
        ChunkRef chunk;
        std::uint64_t offset = 0u;
        std::uint32_t width = 0u, height = 0u;
        std::uint32_t levels = 0u;
        TexelFormat format = TexelFormat::Rgba8;
        std::uint8_t layout = 0u;
        std::array<std::uint64_t, NEBULA_TEXTURE_MAX_LEVELS> offsets{};
        std::array<std::uint32_t, NEBULA_TEXTURE_MAX_LEVELS> pitches{};
        // Its levels still to write: finish() before anything reads the chunk (apply_ops), null once written in stage.
        std::shared_ptr<Pending> pending;
    };
    // A texture's name in the game (its record's name_hash; texture packs and dumps go by it) and source format. Images
    // the game makes (render targets, generated art) have none.
    struct PackName {
        std::uint64_t hash = 0u;
        std::uint8_t format = 0u;
        bool named = false;
    };
    struct Op {
        enum class Kind : std::uint8_t { Create, Update, Free, FreeTarget };
        Kind kind = Kind::Create;
        std::uint32_t id = 0u;
        Staged staged;
        PackName name;
        bool generated = false;
        bool authored = false;  // the record's levels drawn by hand: its cook's bit, or detail::authored_levels
        bool lava = false;      // and its image a picture of lava (detail::lava_picture)
        // `trimmed`: a record's first level alone, its generated levels left out (the look reads the first level only:
        // follow_made_levels).
        // `full_levels`: the levels the image has.
        bool trimmed = false;
        std::uint32_t full_levels = 1u;
        // A Create with `resize` makes an existing id's texture again with its `drop` top levels left out (0: whole). It is
        // dropped if the id is gone or already has that many dropped and is trimmed as it is.
        bool resize = false;
        std::uint32_t drop = 0u;
    };
    struct Entry {
        gpu::TextureRef texture;
        TextureHandle own;
        TextureHandle current;
        // What stands in for it, with its own view.
        gpu::TextureRef shown;
        PackName name;
        std::uint32_t pack_slot = TexturePacks::kNone;
        bool pack_waiting = false;
        // The frame a walk last named it, the bytes its own texture holds, and what the budget made of it: the top levels left
        // out of its own texture (`dropped`; own.width and own.height stay the game's), the levels and bytes it has whole.
        std::uint64_t named = 0u;
        std::uint64_t bytes = 0u;
        std::uint64_t full_bytes = 0u;
        std::uint64_t asked_at = ~std::uint64_t{0};  // the frame a resize of it was last asked for
        std::uint64_t demanded_at = ~std::uint64_t{0};  // the frame a walk last wanted it whole with no room for it
        std::uint32_t dropped = 0u;
        std::uint32_t full_levels = 0u;
        bool trimmed = false;  // its generated levels left out (Op::trimmed)
    };
    struct ResizeRequest {
        std::uint32_t id = 0u;
        std::uint32_t drop = 0u;
    };
    struct Retired {
        gpu::TextureRef texture;
        std::uint32_t view = ~0u;
        std::uint64_t evicted_bytes = 0u;  // what a budget resize freed: counted in evicting_bytes_ until it is released
    };
    struct LinearImage {
        std::uint32_t width = 0u, height = 0u;
        std::uint8_t format = 0u;
    };
    // The game's memory, valid until the image is freed.
    struct Source {
        const void* bytes = nullptr;
        std::uint32_t size = 0u;
        std::uint32_t width = 0u, height = 0u;
        std::uint8_t format = 0u;
        bool authored = false;  // decided when it was registered or its bytes changed (Op::authored)
    };

    // `defer`: levels that are converted for the GPU (block images it has not the form of) are written by the load
    // workers and the stage returns at once (G3.7, N-1083); the texels must stay as they are until the stage is finished.
    [[nodiscard]] Staged stage(const std::uint8_t* texels, std::uint32_t width, std::uint32_t height,
                               std::uint32_t levels, std::uint8_t layout, bool defer = false);
    // The staged levels written from `texels` (stage's work, on the caller or a load worker).
    static void write_levels(const Staged& staged, const std::uint8_t* texels);
    // A deferred stage written: by the caller when no load worker has started it, else waited for. Any thread.
    static void finish(const Staged& staged);
    // Image `id`'s deferred stage finished and forgotten, before its bytes may change or go (update_image, free_image).
    void finish_pending(std::uint32_t id);
    [[nodiscard]] ChunkRef allocate_staging(std::uint64_t bytes, std::uint64_t& offset);
    // `drop` leaves that many top levels out of a record (false when it has no more levels than that, or is a single image).
    // `registered`: the image's source as registered, whose answer on levels drawn by hand stands (a restage judges nothing).
    bool stage_image(Op& op, const void* bytes, std::uint32_t size, std::uint32_t width, std::uint32_t height,
                     std::uint8_t format, std::uint32_t drop = 0u, const Source* registered = nullptr, bool defer = false);
    void create_entry(Op& op);
    // `once`: the texture's levels are written once (a new id), so it may be a direct-write texture; an id that is updated
    // keeps a texture the GPU copies into.
    void make_own(Entry& entry, const Op& op, bool once);
    void update_entry(Op& op);
    void resize_entry(Op& op);
    // Whether `entry`'s own texture holds the cook's levels otherwise than follow_made_levels last said. A reduced one
    // holds what is below its top and is judged again when it comes back whole.
    [[nodiscard]] bool made_levels_differ(const Entry& entry) const noexcept;
    // An applied texture that differs (staged before the look changed): a later follow_made_levels comes to it.
    void follow_again(std::uint32_t id, const Entry& entry) noexcept;
    void free_entry(std::uint32_t id);
    void dump_base_level(const Staged& staged, const PackName& name);
    void keep(ChunkRef chunk);
    void look_up(std::uint32_t id, Entry& entry);
    void show(Entry& entry, const TextureReplacement& replacement, std::uint32_t slot);
    void stop_showing(Entry& entry);
    void retire(gpu::TextureRef texture, std::uint32_t view, std::uint64_t evicted_bytes = 0u);
    // Asks the next take_ops for texture `id` made again with `drop` top levels left out.
    void request_resize(std::uint32_t id, Entry& entry, std::uint32_t drop);
    [[nodiscard]] std::uint32_t allocate_srv_index();

    // Calling threads, under lock_.
    std::mutex lock_;
    std::shared_ptr<Ops> queued_;
    std::uint32_t next_image_ = 1u, next_target_ = 1u;
    std::unordered_map<std::uint32_t, LinearImage> linear_images_;
    std::unordered_map<std::uint32_t, Source> sources_;
    std::unordered_map<std::uint32_t, std::uint32_t> means_;  // mean_colour's answers, by id
    // register_image's stages that the load workers write, by id, until applied, freed or updated.
    std::unordered_map<std::uint32_t, std::shared_ptr<Pending>> pending_;
    std::vector<ResizeRequest> resize_requests_;  // the budget's and follow_made_levels': staged by the next take_ops
    // follow_made_levels' last word, for the calling threads' staging.
    std::atomic<bool> made_levels_{false};
    DeviceGate* gate_ = nullptr;
    ChunkRef arena_chunk_;
    std::uint64_t arena_used_ = 0u;
    std::vector<ChunkRef> free_chunks_;
    // A request for staging came since the last begin_frame, and the frames since one did (the spare chunks go when none for long).
    bool staging_requested_ = false;
    std::uint64_t staging_quiet_since_ = 0u;  // idle_clock() at the last staging request

    // Render thread. Ids are never used again, so a table naming a freed image reads nothing, not another image.
    std::vector<std::unique_ptr<Entry>> entries_;
    std::uint64_t revision_ = 1u;
    std::uint64_t views_changed_ = 0u;
    // Budget: frames begun, bytes of replaced textures still held by frames in flight, the bytes a walk may still ask to have
    // back this frame, the frame the next batch of reductions may start, and the counts since the start. (Render thread.)
    std::uint64_t frame_ = 0u;
    std::uint64_t evicting_bytes_ = 0u;
    std::uint64_t restore_room_ = 0u;
    std::uint64_t restore_free_ = 0u;    // all there is room for: what one texture larger than a frame's share may have
    std::uint64_t restore_demand_ = 0u;  // bytes walks wanted whole this frame with no room: the next enforce_budget makes room
    std::uint64_t reduce_after_frame_ = 0u;
    // follow_made_levels: what it was last told, the next id it looks at (past the last: none left), and whether the
    // memory in use stood over 90 % of the budget at the last enforce_budget (no level is added then). (Render thread.)
    bool made_wanted_ = false;
    std::uint32_t follow_at_ = ~0u;
    bool near_budget_ = false;
    // Out of video memory (make_own made a texture smaller than asked): nothing is made whole again before this frame, and
    // the next enforce_budget reduces what nothing names. The refusals since the start.
    std::uint64_t refused_until_frame_ = 0u;
    bool refused_ = false;
    std::uint64_t refusals_ = 0u;
    std::uint64_t reductions_ = 0u, freed_bytes_total_ = 0u, restores_ = 0u;
    // The images drawn blank that never came, each reported once. An image freed (free_entry) is marked in freed_images_
    // instead, one bit an id: drawn after, it is blank and has lost nothing. Ids are never given again, so a set of the
    // freed ones grew by a node with every image the game let go of (P-343: 2,700 a soak lap).
    std::unordered_set<std::uint32_t> blank_images_;
    std::vector<std::uint64_t> freed_images_;
    // The frees the list walking now came with.
    std::vector<std::uint32_t> held_frees_;
    std::vector<std::vector<Retired>> retired_;
    std::vector<std::vector<ChunkRef>> kept_;
    unsigned frame_slot_ = 0u;

    TexturePacks packs_;
    bool stager_set_ = false;
    // Whether textures are dumped (packs_.dumping()), for the calling threads' stage: set by configure_texture_packs.
    std::atomic<bool> dumping_{false};
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> pack_waiters_;
    std::vector<std::pair<std::uint32_t, TexturePackPixels>> pack_uploads_;
    std::vector<std::vector<TextureBackend::UploadChunk>> pack_staging_;
    std::uint64_t pack_named_ = 0u, pack_bound_ = 0u, pack_swapped_ = 0u, pack_stats_frame_ = 0u;
    galaxy::ClockInterval pack_stats_report_{10'000};  // [texture-pack] every ten seconds
    std::uint64_t pack_apply_ns_ = 0u, pack_apply_max_ns_ = 0u;
    std::uint64_t taken_ops_ = 0u;  // under lock_: the operations take_ops has handed out
    std::atomic<std::uint64_t> applied_ops_{0u};
    std::atomic<std::uint32_t> replacements_coming_{0u};
    std::atomic<bool> replacements_hurried_{false};
    void publish_replacements_coming();
    void wait_for(std::uint32_t slot, std::uint32_t id);
    void give_back(std::uint32_t slot);
    std::uint64_t pack_no_room_ = 0u;        // replacements in use without room, as the log last said
    std::uint32_t pack_slow_reported_ = 0u;  // frames over the replacements budget written to the log

    struct MoviePlane {
        gpu::TextureRef texture;
        std::uint32_t srv_index = ~0u;
        std::uint32_t width = 0u, height = 0u;
        bool hdr10 = false;
        bool uploaded = false;
    };
    static constexpr unsigned kMovieRing = 4u;  // frames a plane's texture rests before it is written again
    std::array<std::array<MoviePlane, 3>, kMovieRing> movie_ring_{};
    unsigned movie_ring_at_ = 0u;
    bool movie_active_ = false;
    std::int32_t movie_frame_ = -1;
    std::uint8_t movie_siting_ = 0;
    const void* movie_staging_seen_ = nullptr;
    std::array<std::uint32_t, 3> movie_ids_{};
    std::array<TextureHandle, 3> movie_handles_{};
    std::vector<std::vector<std::shared_ptr<TextureBackend::UploadChunk>>> movie_staging_;
    // The movie's planes before its first picture: the quad is drawn from the frame the movie opens, the decoder's first
    // picture comes a frame or more later. Black (Y 0, U and V 128: the movie's conversion gives 0, 0, 0), made once;
    // without them the planes sampled 0, which that conversion draws dark green.
    std::array<MoviePlane, 3> movie_black_{};
    ChunkRef movie_black_staging_;
    [[nodiscard]] TextureHandle movie_black(unsigned plane);

    TextureBackend backend_;
    static constexpr std::uint32_t kViewPageSize = 65536u;
    std::uint32_t next_srv_index_ = 0u;
    std::vector<std::uint32_t> free_srv_indices_;
};

// The calling thread's time so far turning block images (BC1, ASTC 4x4) on the CPU into a format the GPU samples, where
// it has not theirs; counted only under --diagnostics scene-loads (the game API's load_cost, G10.13).
[[nodiscard]] std::uint64_t texture_convert_ns() noexcept;

}  // namespace galaxy::render
