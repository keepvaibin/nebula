// The game's asset store (game.pak, crates/nebula-import/src/cook/store.rs): its files and folders by path, by index and by
// folder, and its bytes. Paths from the root, '/' returning to it, "." and ".." steps, letters matched in either case. Only
// the index stays in memory; any thread may read at once.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::assets {

struct Entry {
    std::int32_t index = -1;    // 0 is the root folder
    bool folder = false;
    bool archive = false;       // an archive's folder: one block, which a mods' store replaces whole
    std::uint8_t kind = 0;      // a file's NEBULA_ASSET_KIND_*
    std::uint64_t length = 0;   // a file's length in bytes; a folder's, from its first file to its last one's end
    std::uint64_t position = 0; // the first byte in the store
    std::uint32_t children = 0; // a folder's entries
    bool from_overlay = false;  // a mods' store's entry (attach_overlay), not the game's own
    const char* name = nullptr; // valid while the store is open
};

class AssetStore {
public:
    // Mods' cooked files over this store (cook/overlay.rs): found first, by the same paths. False when it cannot be read.
    bool attach_overlay(const std::filesystem::path& path);
    // Dev Mode's tables and messages reloads (CONTRACT-M1-M2 8.3): the mods' store at `path`, cooked again, stands for the
    // newest one attached. A find gives its files from now on, and no longer the old one's; an entry, index or position
    // given out before still reads the old one's bytes, as the old store stays open until this one closes. Any thread
    // may read meanwhile. False, and nothing changed, when none is attached or `path` cannot be read.
    bool replace_overlay(const std::filesystem::path& path);
    // A mods' store is attached (attach_overlay).
    [[nodiscard]] bool has_overlay() const noexcept { return over() != nullptr; }
    AssetStore() = default;
    AssetStore(const AssetStore&) = delete;
    AssetStore& operator=(const AssetStore&) = delete;
    ~AssetStore();

    // False when the file cannot be read or is not a store (it is then empty).
    bool open(const std::filesystem::path& path);
    // A store's whole image in memory, kept by the caller.
    bool load(const std::uint8_t* data, std::size_t size);
    // `size` bytes at `position` of the store.
    bool read(std::uint64_t position, std::size_t size, void* dst) const;
    // `size` bytes at `position` where they are mapped, read-only, while the store is open; the pages are on their
    // way in when this returns, so the first use does not wait for the drive. Null if out of range.
    [[nodiscard]] const std::uint8_t* map(std::uint64_t position, std::size_t size) const;
    // The same bytes as a view of their own, writable, the writes staying in this process's pages. Null when it cannot be
    // had. Ended by unmap_private, or kept while the store is open.
    [[nodiscard]] std::uint8_t* map_private(std::uint64_t position, std::size_t size) const;
    void unmap_private(void* data, std::size_t size) const;
    // `size` bytes at `position` are read into the system's file cache (G10.13): a later map, map_private or read of
    // them does not wait for the drive. It waits for nothing itself beyond asking the system, and changes no byte any
    // view or read gives. Out of range: nothing.
    void read_ahead(std::uint64_t position, std::size_t size) const;
    // How many of the pages under `size` bytes at `position` are not in memory now (a read of them goes to the drive), and
    // how many pages that is in all: Linux and Android (mincore); 0 of 0 elsewhere, and for a store loaded whole. A look
    // only (--diagnostics file-reads, N-1083): it reads nothing.
    struct Residency {
        std::size_t cold = 0;
        std::size_t pages = 0;
    };
    [[nodiscard]] Residency residency(std::uint64_t position, std::size_t size) const;
    // A start-again's hand-over (host_main.cpp finish_and_exit), with every other thread of the process stopped: the
    // store's files are let go (its view, mapping and file, the overlays' too) without freeing anything, so the new
    // process can replace them. Views given out by map_private are the caller's to unmap. Nothing may read the store
    // after; the process ends next.
    void let_go_of_files() noexcept;
    // Tests: the next `count` reads from the drive fail as a failing drive's would (ST7), before the drive is asked.
    static void fail_next_reads(unsigned count) noexcept;
    // The system wants memory: the read-only view's pages leave this process (Linux, Android; they stay in the file
    // cache and come back on the next read, the same bytes at the same addresses). Windows trims a view by itself.
    void release_pages() const noexcept;

    [[nodiscard]] std::optional<Entry> entry(std::int32_t index) const;
    [[nodiscard]] std::optional<Entry> find(std::string_view path) const;
    // The game's own file or folder at `path`, under any mod's.
    [[nodiscard]] std::optional<Entry> find_game(std::string_view path) const { return find_own(path); }
    // The index-th entry of a folder.
    [[nodiscard]] std::optional<Entry> child(std::int32_t folder, std::uint32_t index) const;
    // What the mods add to a folder of the game: `find` has the game's folder, so its children don't list these.
    [[nodiscard]] std::optional<Entry> added_child(std::string_view path, std::uint32_t index) const;
    [[nodiscard]] std::string_view game_id() const noexcept { return game_id_; }
    [[nodiscard]] unsigned revision() const noexcept { return revision_; }
    // The language folders at the root ("UsEnglish", ...): the game's in the store's order, then those the mods add.
    [[nodiscard]] std::vector<std::string> language_folders() const;

private:
    struct Node {
        std::uint64_t position;
        std::uint64_t size;
        std::uint32_t name;
        std::uint32_t parent;
        std::uint32_t flags;
        std::uint32_t first;
        std::uint32_t children;
        std::uint32_t reserved;
    };
    struct Hash {
        std::uint64_t hash;
        std::uint32_t node;
        std::uint32_t reserved;
    };

    void close();
    [[nodiscard]] std::optional<Entry> find_own(std::string_view path) const;
    [[nodiscard]] std::optional<Entry> find_merged(std::string_view path) const;
    bool parse(const std::uint8_t* header, const std::uint8_t* index, std::uint64_t index_at, std::uint64_t size);

    // Positions past this are the overlay's; indices past count_ are its nodes.
    static constexpr std::uint64_t kOverlayPosition = std::uint64_t{1} << 50u;
    // The mods' store over this one (attach_overlay, replace_overlay), owned by overlay_owned_. Read by any thread: set
    // before it is published, and never taken away while this store is open.
    std::atomic<AssetStore*> overlay_{nullptr};
    std::unique_ptr<AssetStore> overlay_owned_;
    // Replaced by a newer mods' store (replace_overlay): a find no longer gives this store's own entries, though one
    // given out before still reads them.
    std::atomic<bool> retired_{false};
    [[nodiscard]] AssetStore* over() const noexcept { return overlay_.load(std::memory_order_acquire); }
    // With mods: the game's own language folder (its English, else its first) that a language a mod adds falls back to.
    std::string language_fallback_;
    std::vector<std::uint8_t> index_;
    const std::uint8_t* image_ = nullptr;
    const std::uint8_t* view_ = nullptr;
    std::uint64_t size_ = 0;
#if defined(_WIN32)
    void* file_ = nullptr;
    void* mapping_ = nullptr;
#else
    int file_ = -1;
#endif
    const Node* nodes_ = nullptr;
    const Hash* hashes_ = nullptr;
    const char* names_ = nullptr;
    std::uint32_t count_ = 0;
    std::string game_id_;
    unsigned revision_ = 0;
};

// An address inside a view of an open store's file: the read-only view or one map_private gave, of the game's store or
// a mods' (Windows; elsewhere false). An in-page error there is the drive failing to give the store's bytes (the
// drive gone, asleep or failing): the game content could not be read (NEB-S08), whichever code touched it, not a fault
// of the game's. No heap and no lock: the crash handler's. The views are known by the file they map (the system's name
// for it, taken when the store opened), so a view made and let go later needs no list of its own.
[[nodiscard]] bool in_store_view(std::uintptr_t address) noexcept;

// The store's name for a game or mod path (cook/store.rs store_path): an archive or compressed file loses its ".arc" or
// ".szs", and an archive in a stage's folder (StageData/<S>/<S>Scenario.arc) is in StageData. A store path maps to itself.
[[nodiscard]] std::string store_path(std::string_view path);

// The store's first bytes hold this.
inline constexpr char kStoreMagic[8] = {'N', 'B', 'S', 'T', 'O', 'R', 'E', '\0'};

// The disc's game id ("RMGE01") in the header of the store at `path`, read without opening the store; empty when the
// file is not a store (or cannot be read).
[[nodiscard]] std::string store_game_id(const std::filesystem::path& path);
// The store's contents' form (store_version.inc, which the importer writes): a store of another version needs
// importing again.
inline constexpr std::uint32_t kStoreVersion =
#include "store_version.inc"
    ;

}  // namespace galaxy::assets
