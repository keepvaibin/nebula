// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// LumaCore's assets service (docs/modding/reference/services/assets.md). Layer 1: `assets`, the game's files by path through
// the host's AssetStore (game.pak, with the mods' store over it). The store is mapped for the whole session and never
// changes once the game runs, so a call is a lookup in its index and a mapped view: nothing is copied, nothing waits.
// Layer 2: files a mod provides, which the game is given before the store's (host_main svc_asset_*). Layer 3: a file
// as the disc has it cooked by the game's cooker on a thread of its own, then provided.
#include "galaxy/luma_assets_service.h"
#include "galaxy/luma_mod_memory.h"
#include "galaxy/mod_identity.h"

#include "galaxy/asset_store.h"

#include <luma_assets.h>
#include <nebula_game_api.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"
#elif !defined(__APPLE__)
#include <dlfcn.h>
#endif

// The importer's run-time cook (assets.md section 4; nebula_import): one file as the disc has it, cooked as
// the store holds it. luma_cook_entry never returns null but for want of memory; luma_cooked_error is null when it
// cooked (else the cooker's words, English UTF-8, valid until free); its items in the store's order, each a path inside
// ("" the file itself) and bytes, or a folder (*folder 1, bytes null); everything valid until luma_cooked_free. Safe to
// call from any one thread while the importer's other calls run on others.
extern "C" {
typedef struct LumaCooked LumaCooked;
}
using LumaCookEntry = LumaCooked* (*)(const char* name, const std::uint8_t* bytes, std::uint64_t size);
using LumaCookedError = const char* (*)(const LumaCooked* cooked);
using LumaCookedCount = std::uint32_t (*)(const LumaCooked* cooked);
using LumaCookedItem = const std::uint8_t* (*)(const LumaCooked* cooked, std::uint32_t index, const char** path,
                                                std::uint64_t* size, std::uint32_t* folder);
using LumaCookedFree = void (*)(LumaCooked* cooked);
#if defined(__APPLE__)
// The importer is linked into the program on Apple (platform/apple/metal.cmake); an importer without the cook leaves
// these null.
extern "C" {
__attribute__((weak_import)) LumaCooked* luma_cook_entry(const char* name, const std::uint8_t* bytes, std::uint64_t size);
__attribute__((weak_import)) const char* luma_cooked_error(const LumaCooked* cooked);
__attribute__((weak_import)) std::uint32_t luma_cooked_count(const LumaCooked* cooked);
__attribute__((weak_import)) const std::uint8_t* luma_cooked_item(const LumaCooked* cooked, std::uint32_t index,
                                                                  const char** path, std::uint64_t* size,
                                                                  std::uint32_t* folder);
__attribute__((weak_import)) void luma_cooked_free(LumaCooked* cooked);
}
#endif

namespace galaxy::luma_assets {
namespace {

static_assert(sizeof(LumaAssetInfo) == 32u, "LumaAssetInfo 1.0 is 32 bytes");
static_assert(int{LUMA_ASSET_MODEL} == int{NEBULA_ASSET_KIND_MODEL} &&
                  int{LUMA_ASSET_TEXTURE} == int{NEBULA_ASSET_KIND_TEXTURE} &&
                  int{LUMA_ASSET_LAYOUT_ANIMATION} == int{NEBULA_ASSET_KIND_LAYOUT_ANIMATION} &&
                  int{LUMA_ASSET_LAYOUT_ANIMATION} + 1 == int{NEBULA_ASSET_KIND_COUNT},
              "LumaAssetKind is the importer's kind, value for value");

std::atomic<const LumaServiceKernel*> g_kernel{nullptr};

// The kernel a call reads and writes the mod's memory through (M-029). Set while a call runs: enter checks it.
const LumaServiceKernel* mod_kernel() noexcept {
    return g_kernel.load(std::memory_order_acquire);
}
std::atomic<const assets::AssetStore*> g_store{nullptr};
// A 0-byte file's bytes: a pointer that is not null (header).
constexpr unsigned char kNoBytes[1] = {0};

void report(const LumaMod* mod, const char* where, std::uint32_t code, const char* a = nullptr) noexcept {
    const char* args[1] = {a};
    if (const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire)) {
        kernel->report(mod, where, code, args, a == nullptr ? 0u : 1u);
    }
}

std::int32_t enter(const LumaMod* mod, const char* where) noexcept {
    const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
    if (kernel == nullptr) {
        return LUMA_E_CANCELLED;
    }
    if (mod == nullptr || kernel->mod_id(mod) == nullptr) {
        kernel->unknown_mod(where);
        return LUMA_E_ARGUMENT;
    }
    if (kernel->mod_live(mod) == 0) {
        return LUMA_E_CANCELLED;
    }
    if (kernel->game_thread() == 0) {
        report(mod, where, 100u);  // Service.Thread
        return LUMA_E_THREAD;
    }
    return LUMA_OK;
}

std::int32_t argument(const LumaMod* mod, const char* where, const char* name) noexcept {
    report(mod, where, 101u, name);  // Service.Argument
    return LUMA_E_ARGUMENT;
}

// The checks every call makes: the mod, the thread, the path and the flags. LUMA_OK and `path` in the store's form: a
// mod path `<id>:<path>` (luma.md 5) is the mod's store folder Luma/<id>/<path> (mods.cpp plan_mod_changes).
std::int32_t begin(const LumaMod* mod, const char* where, const char* text, std::uint32_t flags,
                   std::string& path) noexcept {
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    // The mod's path through the kernel (M-029): unreadable, null or longer than the most is a wrong path.
    std::string text_copy;
    try {
        if (galaxy::mod_memory::text(mod_kernel(), mod, text, LUMA_ASSETS_PATH_MOST, &text_copy) != LUMA_OK) {
            return argument(mod, where, "path");
        }
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    if ((flags & ~LUMA_ASSETS_GAME_ONLY) != 0u) {
        return argument(mod, where, "flags");
    }
    try {
        const std::string_view given(text_copy);
        const std::size_t colon = given.find(':');
        if (colon != std::string_view::npos && colon != 0u &&
            given.substr(0, colon).find('/') == std::string_view::npos) {
            path = "Luma/";
            path.append(galaxy::mods::content_id(given.substr(0, colon))).append("/").append(given.substr(colon + 1u));
        } else {
            path = assets::store_path(given);
        }
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    return LUMA_OK;
}

// ---- Layers 2 and 3: the files mods provide. ----
//
// A provide is built (its nodes and one block of its files side by side, in 32-byte steps as the cooker places them)
// off the table's lock, then committed under it. An entry once given keeps its index and its name until the process
// ends, because the game may hold them on any thread. Its bytes stay as long as anyone may hold their address: once a
// view of them was given (bytes, or the game's own view of a sound, movie, font or texture) they stay until the process
// ends and stay counted against the mod. Bytes nobody holds (the game copies a model, an archive or a table it loads)
// are given back when the path is withdrawn or provided again: the mod's count drops at once, and the memory is freed
// cGrace later, past any load that had already opened the entry (sooner when more than LUMA_ASSETS_PROVIDE_MOST waits).
// One mod's count is capped (LUMA_ASSETS_PROVIDE_MOST, counted by its id, so a reload or a take-out and a start again
// adds nothing to it: M-086).

constexpr std::uint64_t kStep = 32u;  // the cooker's file step (cook/mod.rs ALIGN)
constexpr std::align_val_t kBlockAlign{64};

struct BlockFree {
    void operator()(std::uint8_t* p) const noexcept { ::operator delete[](p, kBlockAlign); }
};
using Block = std::unique_ptr<std::uint8_t[], BlockFree>;

// A provide's block: its files' bytes until freed, and whether an address into them was given out.
struct Held {
    Block data;
    std::uint64_t size = 0;
    std::uint32_t nodes = 0;
    std::atomic<bool> shared{false};
};
constexpr std::chrono::seconds cGrace{10};
// What a provide given back still counts for each of its entries (their names and places stay).
constexpr std::uint64_t kEntryCost = 128u;

struct Node {
    std::string name;  // as the mod gave it (a top's: its path's last part)
    std::int32_t parent = -1;
    bool folder = false;
    bool archive = false;
    std::uint8_t kind = 0;
    std::uint64_t position = 0;  // in its top's block; a folder's: its first file's
    std::uint64_t length = 0;    // a file's bytes; a folder's, from its first file to its last one's end
    std::vector<std::int32_t> children;
    Held* held = nullptr;  // its top's block
};

struct Top {
    const LumaMod* mod = nullptr;
    std::int32_t root = -1;
};

// Never destroyed: the game's loading threads may ask until the process ends.
struct Table {
    std::shared_mutex lock;
    std::deque<Node> nodes;  // index kProvidedFirst + i
    std::deque<Held> blocks;
    struct Retired {
        Held* held;
        std::string mod;  // whose count it left
        std::chrono::steady_clock::time_point at;
    };
    std::deque<Retired> retired;
    std::uint64_t retired_bytes = 0;
    std::unordered_map<std::string, Top> tops;  // by key_of_normal
    std::unordered_map<std::string, std::uint64_t> spent;  // by mod id, for the session
};
Table& table() {
    static Table* const t = new Table;
    return *t;
}

std::string spent_key(const LumaMod* mod);
std::atomic<bool> g_any{false};

char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// A path in the store's form with "", "." and ".." parts settled, letters as given ("" for the root or above it).
std::string normal_of(std::string_view path) {
    const std::string store = assets::store_path(path);
    std::vector<std::string_view> parts;
    std::string_view rest = store;
    while (!rest.empty()) {
        const std::size_t slash = rest.find('/');
        const std::string_view part = rest.substr(0, slash);
        rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1u);
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
            continue;
        }
        parts.push_back(part);
    }
    std::string out;
    for (const std::string_view part : parts) {
        if (!out.empty()) {
            out += '/';
        }
        out.append(part);
    }
    return out;
}

std::string key_of_normal(std::string_view normal) {
    std::string key(normal);
    for (char& c : key) {
        c = lower(c);
    }
    return key;
}

// The importer's kind of a file by its name (cook/store.rs resource_kind).
std::uint8_t kind_of(std::string_view name) noexcept {
    const std::size_t slash = name.rfind('/');
    const std::string_view file = slash == std::string_view::npos ? name : name.substr(slash + 1u);
    const std::size_t dot = file.rfind('.');
    if (dot == std::string_view::npos) {
        return 0u;
    }
    char extension[8] = {};
    const std::string_view given = file.substr(dot + 1u);
    if (given.size() >= sizeof(extension)) {
        return 0u;
    }
    for (std::size_t i = 0; i < given.size(); ++i) {
        extension[i] = lower(given[i]);
    }
    static constexpr struct {
        const char* extension;
        std::uint8_t kind;
    } kKinds[] = {{"bdl", 1},  {"bmd", 1},  {"bck", 2},  {"bca", 2},    {"btk", 3},  {"bpk", 4},
                  {"btp", 5},  {"blk", 6},  {"brk", 7},  {"bas", 8},    {"bmt", 9},  {"bva", 10},
                  {"banmt", 11}, {"bti", 12}, {"brlyt", 13}, {"brlan", 14}};
    for (const auto& known : kKinds) {
        if (std::strcmp(extension, known.extension) == 0) {
            return known.kind;
        }
    }
    return 0u;
}

assets::Entry entry_of(const Node& node, std::int32_t index) {
    assets::Entry entry;
    entry.index = index;
    entry.folder = node.folder;
    entry.archive = node.archive;
    entry.kind = node.folder ? 0u : node.kind;
    entry.length = node.length;
    entry.position = node.position;
    entry.children = static_cast<std::uint32_t>(node.children.size());
    entry.from_overlay = true;
    entry.name = node.name.c_str();
    return entry;
}

// One file or folder to provide: a mod's LumaAssetFile, or a cooker's item.
struct Piece {
    std::string_view path;  // inside the folder; "" the top itself
    const std::uint8_t* data = nullptr;
    std::uint64_t bytes = 0;
    bool folder = false;          // a cooker's empty folder
    const LumaMod* mod = nullptr;  // data in this mod's memory (read through the kernel), or null: the host's
};

// A piece's bytes into the block: a mod's through the kernel (M-029), the host's (a cook's) directly. False: the mod's
// data was not all readable.
bool piece_copy(std::uint8_t* to, const Piece& piece) {
    if (piece.bytes == 0u) {
        return true;
    }
    if (piece.mod == nullptr) {
        std::memcpy(to, piece.data, static_cast<std::size_t>(piece.bytes));
        return true;
    }
    return mod_kernel()->copy_in(piece.mod, to, piece.data, piece.bytes) == LUMA_OK;
}

// A provide built off the lock: nodes with indices local to it (0 the top), and its block.
struct Built {
    std::vector<Node> nodes;
    Block block;
    std::uint64_t size = 0;  // the block's bytes, as counted against the mod
};

// Whether a part of a file's path inside the folder is one the table takes.
bool part_ok(std::string_view part) noexcept {
    return !part.empty() && part != "." && part != ".." && part.find('\\') == std::string_view::npos &&
           part.find(':') == std::string_view::npos;
}

// LUMA_OK and `built`; LUMA_E_ARGUMENT with the argument's name in *bad; LUMA_E_LIMIT, the files past the most.
std::int32_t build(std::string_view top_name, const std::vector<Piece>& pieces, Built& built, const char** bad) {
    built.nodes.clear();
    const bool single = pieces.size() == 1u && pieces[0].path.empty() && !pieces[0].folder;
    Node top;
    top.name = std::string(top_name);
    if (single) {
        top.kind = kind_of(top_name);
        top.length = pieces[0].bytes;
    } else {
        top.folder = true;
        top.archive = true;
    }
    built.nodes.push_back(std::move(top));
    // Where each file goes in the block (one file: at 0).
    std::vector<std::uint64_t> at(pieces.size(), 0u);
    std::uint64_t end = 0u;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (pieces[i].folder) {
            continue;
        }
        if (pieces[i].bytes > LUMA_ASSETS_PROVIDE_MOST || end > LUMA_ASSETS_PROVIDE_MOST) {
            return LUMA_E_LIMIT;
        }
        at[i] = (end + kStep - 1u) / kStep * kStep;
        end = at[i] + pieces[i].bytes;
    }
    if (end > LUMA_ASSETS_PROVIDE_MOST) {
        return LUMA_E_LIMIT;
    }
    built.size = std::max<std::uint64_t>(end, 1u);
    built.block.reset(static_cast<std::uint8_t*>(::operator new[](static_cast<std::size_t>(built.size), kBlockAlign)));
    std::memset(built.block.get(), 0, static_cast<std::size_t>(built.size));
    if (single) {
        if (!piece_copy(built.block.get(), pieces[0])) {
            *bad = "files";
            return LUMA_E_ARGUMENT;
        }
        return LUMA_OK;
    }
    // Folders by their lower-case path inside ("" the top), files by theirs.
    std::unordered_map<std::string, std::int32_t> folders{{std::string(), 0}};
    std::unordered_map<std::string, std::int32_t> files;
    const auto folder_for = [&](std::string_view path, std::int32_t& out) -> bool {
        std::int32_t parent = 0;
        std::string key;
        std::string_view rest = path;
        while (!rest.empty()) {
            const std::size_t slash = rest.find('/');
            const std::string_view part = rest.substr(0, slash);
            rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1u);
            if (!part_ok(part)) {
                return false;
            }
            if (!key.empty()) {
                key += '/';
            }
            for (const char c : part) {
                key += lower(c);
            }
            if (files.count(key) != 0u) {
                return false;  // a file where this folder is
            }
            const auto found = folders.find(key);
            if (found != folders.end()) {
                parent = found->second;
                continue;
            }
            Node folder;
            folder.name = std::string(part);
            folder.parent = parent;
            folder.folder = true;
            const std::int32_t index = static_cast<std::int32_t>(built.nodes.size());
            built.nodes[static_cast<std::size_t>(parent)].children.push_back(index);
            built.nodes.push_back(std::move(folder));
            folders.emplace(key, index);
            parent = index;
        }
        out = parent;
        return true;
    };
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const Piece& piece = pieces[i];
        if (piece.folder && piece.path.empty()) {
            continue;  // the cooker's empty archive: the top itself
        }
        if (piece.path.empty() || piece.path.front() == '/' || piece.path.back() == '/') {
            *bad = "files";
            return LUMA_E_ARGUMENT;
        }
        if (piece.folder) {
            std::int32_t ignored = 0;
            if (!folder_for(piece.path, ignored)) {
                *bad = "files";
                return LUMA_E_ARGUMENT;
            }
            continue;
        }
        const std::size_t slash = piece.path.rfind('/');
        const std::string_view name = slash == std::string_view::npos ? piece.path : piece.path.substr(slash + 1u);
        std::int32_t parent = 0;
        if (!part_ok(name) || (slash != std::string_view::npos && !folder_for(piece.path.substr(0, slash), parent))) {
            *bad = "files";
            return LUMA_E_ARGUMENT;
        }
        std::string key;
        for (const char c : piece.path) {
            key += lower(c);
        }
        if (files.count(key) != 0u || folders.count(key) != 0u) {
            *bad = "files";  // given twice, or a file where a folder is
            return LUMA_E_ARGUMENT;
        }
        Node file;
        file.name = std::string(name);
        file.parent = parent;
        file.kind = kind_of(name);
        file.position = at[i];
        file.length = piece.bytes;
        if (!piece_copy(built.block.get() + at[i], piece)) {
            *bad = "files";
            return LUMA_E_ARGUMENT;
        }
        const std::int32_t index = static_cast<std::int32_t>(built.nodes.size());
        built.nodes[static_cast<std::size_t>(parent)].children.push_back(index);
        built.nodes.push_back(std::move(file));
        files.emplace(std::move(key), index);
    }
    // Each folder's span, from its first file to its last one's end: a node comes after its parent in nodes, so a walk
    // from the end widens each parent after all of its own children.
    std::vector<std::uint64_t> first(built.nodes.size(), UINT64_MAX);
    std::vector<std::uint64_t> last(built.nodes.size(), 0u);
    for (std::size_t i = built.nodes.size(); i-- > 0u;) {
        Node& node = built.nodes[i];
        if (!node.folder) {
            first[i] = node.position;
            last[i] = node.position + node.length;
        } else if (first[i] != UINT64_MAX) {
            node.position = first[i];
            node.length = last[i] - first[i];
        }
        if (node.parent >= 0 && first[i] != UINT64_MAX) {
            const std::size_t parent = static_cast<std::size_t>(node.parent);
            first[parent] = std::min(first[parent], first[i]);
            last[parent] = std::max(last[parent], last[i]);
        }
    }
    return LUMA_OK;
}

// Under the table's lock: whether the bytes of the provide at `root` can be given back.
Held* returnable(Table& t, std::int32_t root) noexcept {
    Held* const held = t.nodes[static_cast<std::size_t>(root - kProvidedFirst)].held;
    return held != nullptr && held->data != nullptr && !held->shared.load(std::memory_order_acquire) ? held : nullptr;
}

// Under the table's lock: the provide at `root` is no longer at its path; its bytes leave the mod's count when nobody
// holds them.
void retire(Table& t, const std::string& mod, std::int32_t root) {
    Held* const held = returnable(t, root);
    if (held == nullptr) {
        return;
    }
    std::uint64_t& spent = t.spent[mod];
    spent -= std::min(spent, held->size);
    spent += std::uint64_t{held->nodes} * kEntryCost;
    t.retired.push_back({held, mod, std::chrono::steady_clock::now()});
    t.retired_bytes += held->size;
}

// Under the table's lock: the memory given back long enough ago (or over the most that waits) freed. One viewed since it
// was given back stays, and is counted again.
void collect(Table& t) {
    const auto now = std::chrono::steady_clock::now();
    while (!t.retired.empty() && (t.retired_bytes > LUMA_ASSETS_PROVIDE_MOST || now - t.retired.front().at >= cGrace)) {
        const Table::Retired gone = t.retired.front();
        t.retired.pop_front();
        t.retired_bytes -= gone.held->size;
        if (gone.held->shared.load(std::memory_order_acquire)) {
            t.spent[gone.mod] += gone.held->size;
        } else {
            gone.held->data.reset();
        }
    }
}

// Under the table's lock: LUMA_OK and the provide in the table (the mod's own earlier provide at the key replaced), or
// an answer: LUMA_E_EXISTS, LUMA_E_FORMAT, LUMA_E_LIMIT.
std::int32_t commit(Table& t, const LumaMod* mod, const std::string& key, Built& built) {
    const assets::AssetStore* store = g_store.load(std::memory_order_acquire);
    // Inside an archive (the game's, a mods' store's, a provided one) or under a file: the game reads the archive whole
    // and never looks this path up.
    for (std::size_t slash = key.find('/'); slash != std::string::npos; slash = key.find('/', slash + 1u)) {
        const std::string prefix = key.substr(0, slash);
        const auto top = t.tops.find(prefix);
        if (top != t.tops.end()) {
            const Node& node = t.nodes[static_cast<std::size_t>(top->second.root - kProvidedFirst)];
            if (!node.folder || node.archive) {
                return LUMA_E_FORMAT;
            }
        }
        if (store != nullptr) {
            const std::optional<assets::Entry> found = store->find(prefix);
            if (found && (!found->folder || found->archive)) {
                return LUMA_E_FORMAT;
            }
        }
    }
    // What the game has at the path decides its form first: a plain folder, or a file where this is an archive (or
    // the other way), is never provided, whoever provides what under it (2804).
    const bool folder = built.nodes[0].folder;
    if (store != nullptr) {
        if (const std::optional<assets::Entry> game = store->find(key)) {
            if ((game->folder && !game->archive) || game->folder != folder) {
                return LUMA_E_FORMAT;
            }
        }
    }
    // A path under this one provided already would be hidden by it.
    const std::string under = key + '/';
    for (const auto& [other, top] : t.tops) {
        if (other.size() > under.size() && other.compare(0, under.size(), under) == 0) {
            return LUMA_E_EXISTS;
        }
    }
    const auto same = t.tops.find(key);
    if (same != t.tops.end() && same->second.mod != mod) {
        return LUMA_E_EXISTS;
    }
    collect(t);
    const std::string id = spent_key(mod);
    std::uint64_t& spent = t.spent[id];
    // The mod's earlier provide at the path leaves its count, when nobody holds it.
    const Held* const earlier = same != t.tops.end() ? returnable(t, same->second.root) : nullptr;
    const std::uint64_t back = earlier != nullptr ? std::min(spent, earlier->size) : 0u;
    if (spent - back + built.size > LUMA_ASSETS_PROVIDE_MOST ||
        t.nodes.size() + built.nodes.size() > static_cast<std::size_t>(INT32_MAX - kProvidedFirst)) {
        return LUMA_E_LIMIT;
    }
    const std::int32_t base = kProvidedFirst + static_cast<std::int32_t>(t.nodes.size());
    if (same != t.tops.end()) {
        retire(t, id, same->second.root);
    }
    Held& block = t.blocks.emplace_back();
    block.data = std::move(built.block);
    block.size = built.size;
    block.nodes = static_cast<std::uint32_t>(built.nodes.size());
    for (Node& node : built.nodes) {
        node.parent = node.parent >= 0 ? base + node.parent : -1;
        for (std::int32_t& child : node.children) {
            child += base;
        }
        node.held = &block;
        t.nodes.push_back(std::move(node));
    }
    spent += built.size;
    t.tops[key] = Top{mod, base};
    g_any.store(true, std::memory_order_release);
    return LUMA_OK;
}

// Builds and commits `normal` (normal_of's form): LUMA_OK (*held the mod's provided bytes now), an answer (EXISTS,
// FORMAT), or LIMIT and ARGUMENT (*bad) for the caller to report.
std::int32_t provide_pieces(const LumaMod* mod, const std::string& normal, const std::vector<Piece>& pieces,
                            std::uint64_t* held, const char** bad) {
    const std::size_t slash = normal.rfind('/');
    const std::string_view name = slash == std::string::npos ? std::string_view(normal) : std::string_view(normal).substr(slash + 1u);
    Built built;
    if (const std::int32_t status = build(name, pieces, built, bad); status != LUMA_OK) {
        return status;
    }
    const std::string key = key_of_normal(normal);
    Table& t = table();
    const std::unique_lock lock(t.lock);
    const std::int32_t status = commit(t, mod, key, built);
    if (status == LUMA_OK && held != nullptr) {
        *held = t.spent[spent_key(mod)];
    }
    return status;
}

// The key a mod's provided bytes are counted under: its id (the same across its reloads).
std::string spent_key(const LumaMod* mod) {
    const LumaServiceKernel* const kernel = g_kernel.load(std::memory_order_acquire);
    const char* const id = kernel != nullptr ? kernel->mod_id(mod) : nullptr;
    return id != nullptr ? std::string(id) : std::string();
}

void withdraw_all(const LumaMod* mod) {
    Table& t = table();
    const std::unique_lock lock(t.lock);
    const std::string id = spent_key(mod);
    for (auto it = t.tops.begin(); it != t.tops.end();) {
        if (it->second.mod != mod) {
            ++it;
            continue;
        }
        retire(t, id, it->second.root);
        it = t.tops.erase(it);
    }
    collect(t);
}

std::optional<assets::Entry> provided_at(std::string_view path) {
    if (!g_any.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    const std::string key = key_of_normal(normal_of(path));
    Table& t = table();
    const std::shared_lock lock(t.lock);
    const auto top = t.tops.find(key);
    if (top == t.tops.end()) {
        return std::nullopt;
    }
    return entry_of(t.nodes[static_cast<std::size_t>(top->second.root - kProvidedFirst)], top->second.root);
}

// Under the table's lock (shared): the node of a provided index, or null.
const Node* node_at(const Table& t, std::int32_t index) noexcept {
    if (!is_provided(index)) {
        return nullptr;
    }
    const std::size_t at = static_cast<std::size_t>(index - kProvidedFirst);
    return at < t.nodes.size() ? &t.nodes[at] : nullptr;
}

// What is at a path: with GAME_ONLY the game's own; else a mod's provided file first, then the store's (merged).
std::optional<assets::Entry> look(const assets::AssetStore& store, std::string_view path, std::uint32_t flags) {
    if ((flags & LUMA_ASSETS_GAME_ONLY) != 0u) {
        return store.find_game(path);
    }
    if (std::optional<assets::Entry> provided = provided_at(path)) {
        return provided;
    }
    return store.find(path);
}

// How many entries the mods add to a game folder (added_child's indices).
std::uint32_t added_count(const assets::AssetStore& store, std::string_view path) {
    std::uint32_t count = 0u;
    while (store.added_child(path, count)) {
        ++count;
    }
    return count;
}

// A folder's entries as `entry` gives them: a mod's folder its own; the game's its own and then the mods' additions
// (none with GAME_ONLY).
std::uint32_t entries_of(const assets::AssetStore& store, const assets::Entry& folder, std::string_view path,
                         std::uint32_t flags) {
    if (!folder.folder) {
        return 0u;
    }
    if (folder.from_overlay || (flags & LUMA_ASSETS_GAME_ONLY) != 0u) {
        return folder.children;
    }
    return folder.children + added_count(store, path);
}

// *out from an entry (only the bytes the mod's struct has: `size`, read by info_size), through the kernel. False: the
// mod's struct cannot take it.
bool fill(const LumaMod* mod, const assets::AssetStore& store, const assets::Entry& found, std::string_view path,
          std::uint32_t flags, LumaAssetInfo* out, std::uint32_t size) {
    LumaAssetInfo info{};
    info.folder = found.folder ? 1u : 0u;
    info.archive = found.archive ? 1u : 0u;
    info.kind = found.folder ? 0u : found.kind;
    info.from_mod = found.from_overlay ? 1u : 0u;
    info.entries = entries_of(store, found, path, flags);
    info.bytes = found.folder ? 0u : found.length;
    return luma_struct_out(mod_kernel(), mod, out, size, info) == LUMA_OK;
}

// The size of the mod's LumaAssetInfo (at least its first 8 bytes). False: unreadable or too small.
bool info_size(const LumaMod* mod, const LumaAssetInfo* out, std::uint32_t* size) {
    return luma_struct_size(mod_kernel(), mod, out, size) == LUMA_OK && *size >= 8u;
}

std::int32_t assets_find(const LumaMod* mod, const char* text, std::uint32_t flags, LumaAssetInfo* out) noexcept {
    static constexpr const char* where = "assets.find";
    std::string path;
    if (const std::int32_t status = begin(mod, where, text, flags, path); status != LUMA_OK) {
        return status;
    }
    std::uint32_t size = 0;
    if (!info_size(mod, out, &size)) {
        return argument(mod, where, "out");
    }
    const assets::AssetStore* store = g_store.load(std::memory_order_acquire);
    try {
        const std::optional<assets::Entry> found = store != nullptr ? look(*store, path, flags) : std::nullopt;
        if (!found) {
            return LUMA_E_NOT_FOUND;
        }
        if (!fill(mod, *store, *found, path, flags, out, size)) {
            return argument(mod, where, "out");
        }
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    return LUMA_OK;
}

std::int32_t assets_bytes(const LumaMod* mod, const char* text, std::uint32_t flags, const void** data,
                          std::uint64_t* bytes) noexcept {
    static constexpr const char* where = "assets.bytes";
    std::string path;
    if (const std::int32_t status = begin(mod, where, text, flags, path); status != LUMA_OK) {
        return status;
    }
    if (luma_out_ready(mod_kernel(), mod, data) != LUMA_OK) {
        return argument(mod, where, "data");
    }
    if (luma_out_ready(mod_kernel(), mod, bytes) != LUMA_OK) {
        return argument(mod, where, "bytes");
    }
    const assets::AssetStore* store = g_store.load(std::memory_order_acquire);
    try {
        const std::optional<assets::Entry> found = store != nullptr ? look(*store, path, flags) : std::nullopt;
        if (!found) {
            return LUMA_E_NOT_FOUND;
        }
        if (found->folder) {
            return LUMA_E_FORMAT;
        }
        if (found->length == 0u) {
            (void)luma_value_out(mod_kernel(), mod, data, static_cast<const void*>(kNoBytes));
            (void)luma_value_out(mod_kernel(), mod, bytes, std::uint64_t{0});
            return LUMA_OK;
        }
        const std::uint8_t* const mapped = is_provided(found->index)
                                               ? provided_view(found->index)
                                               : store->map(found->position, static_cast<std::size_t>(found->length));
        if (mapped == nullptr) {
            return LUMA_E_IO;
        }
        (void)luma_value_out(mod_kernel(), mod, data, static_cast<const void*>(mapped));
        (void)luma_value_out(mod_kernel(), mod, bytes, std::uint64_t{found->length});
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    return LUMA_OK;
}

std::int32_t assets_entry(const LumaMod* mod, const char* text, std::uint32_t flags, std::uint32_t index, char* name,
                          std::uint32_t name_size, std::uint32_t* needed, LumaAssetInfo* out) noexcept {
    static constexpr const char* where = "assets.entry";
    std::string path;
    if (const std::int32_t status = begin(mod, where, text, flags, path); status != LUMA_OK) {
        return status;
    }
    if (name == nullptr && name_size != 0u) {
        return argument(mod, where, "name");
    }
    std::uint32_t out_size = 0;
    if (out != nullptr && !info_size(mod, out, &out_size)) {
        return argument(mod, where, "out");
    }
    if (needed != nullptr && luma_out_ready(mod_kernel(), mod, needed) != LUMA_OK) {
        return argument(mod, where, "needed");
    }
    const assets::AssetStore* store = g_store.load(std::memory_order_acquire);
    try {
        const std::optional<assets::Entry> folder = store != nullptr ? look(*store, path, flags) : std::nullopt;
        if (!folder) {
            return LUMA_E_NOT_FOUND;
        }
        if (!folder->folder) {
            return LUMA_E_FORMAT;
        }
        std::optional<assets::Entry> found;
        if (index < folder->children) {
            found = is_provided(folder->index) ? provided_child(folder->index, index) : store->child(folder->index, index);
        } else if (!folder->from_overlay && (flags & LUMA_ASSETS_GAME_ONLY) == 0u) {
            found = store->added_child(path, index - folder->children);
        }
        if (!found || found->name == nullptr) {
            return LUMA_E_NOT_FOUND;
        }
        const std::string_view entry_name(found->name);
        // The game's entry of a game folder may be a mod's file now: what the game reads at that path.
        std::string full = path;
        if (!full.empty() && full.back() != '/') {
            full += '/';
        }
        full += entry_name;
        if (!found->from_overlay && (flags & LUMA_ASSETS_GAME_ONLY) == 0u) {
            if (std::optional<assets::Entry> merged = look(*store, full, flags)) {
                found = merged;
            }
        }
        if (out != nullptr && !fill(mod, *store, *found, full, flags, out, out_size)) {
            return argument(mod, where, "out");
        }
        const std::uint32_t size = static_cast<std::uint32_t>(entry_name.size()) + 1u;
        if (name_size < size) {
            if (needed != nullptr) {
                (void)luma_value_out(mod_kernel(), mod, needed, size);
            }
            const char end = '\0';
            if (name_size != 0u && mod_kernel()->copy_out(mod, name, &end, 1u) != LUMA_OK) {
                return argument(mod, where, "name");
            }
            return LUMA_E_TOO_LARGE;
        }
        const std::string written(entry_name);  // with its 0
        if (mod_kernel()->copy_out(mod, name, written.c_str(), written.size() + 1u) != LUMA_OK) {
            return argument(mod, where, "name");
        }
        if (needed != nullptr) {
            (void)luma_value_out(mod_kernel(), mod, needed, size);
        }
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    return LUMA_OK;
}

// ---- Layer 3: cook. ----
//
// The game's cooker (nebula_import, the same one the start's cook runs, part of the game) turns a file
// as the disc has it into the game's form: luma_cook_entry, the importer's cook_entry behind a C call
// (services/assets.md 6). One thread cooks, one file at a time, in the order asked; the answer is posted to the mod and
// provided on the game thread when it is delivered, so the table's rules apply to the game as it is then.

struct Cooker {
    LumaCookEntry entry = nullptr;
    LumaCookedError error = nullptr;
    LumaCookedCount count = nullptr;
    LumaCookedItem item = nullptr;
    LumaCookedFree free = nullptr;
};

// The importer's cook calls, or null when this game's importer has none (loaded once, kept loaded).
const Cooker* cooker() {
    static const Cooker* const found = []() -> const Cooker* {
        Cooker c;
#if defined(__APPLE__)
        c.entry = &luma_cook_entry;
        c.error = &luma_cooked_error;
        c.count = &luma_cooked_count;
        c.item = &luma_cooked_item;
        c.free = &luma_cooked_free;
#else
#if defined(_WIN32)
        // As mod_start_check.cpp loads it: its own C runtime comes from System32.
        HMODULE const library =
            ::galaxy::win::load_beside_program(L"nebula_import.dll");
        const auto symbol = [library](const char* name) -> void* {
            return library != nullptr ? reinterpret_cast<void*>(GetProcAddress(library, name)) : nullptr;
        };
#else
        void* const library = dlopen("libnebula_import.so", RTLD_NOW | RTLD_LOCAL);
        const auto symbol = [library](const char* name) -> void* {
            return library != nullptr ? dlsym(library, name) : nullptr;
        };
#endif
        c.entry = reinterpret_cast<LumaCookEntry>(symbol("luma_cook_entry"));
        c.error = reinterpret_cast<LumaCookedError>(symbol("luma_cooked_error"));
        c.count = reinterpret_cast<LumaCookedCount>(symbol("luma_cooked_count"));
        c.item = reinterpret_cast<LumaCookedItem>(symbol("luma_cooked_item"));
        c.free = reinterpret_cast<LumaCookedFree>(symbol("luma_cooked_free"));
#endif
        if (c.entry == nullptr || c.error == nullptr || c.count == nullptr || c.item == nullptr || c.free == nullptr) {
            return nullptr;
        }
        return new Cooker(c);
    }();
    return found;
}

struct CookJob;
// The kernel's node and its job: standard layout, so deliver and drop get the link from the node, and the job from it.
struct CookLink {
    LumaEventNode node;
    CookJob* job;
};

struct CookJob {
    CookLink link{};
    const LumaMod* mod = nullptr;
    std::string normal;  // where it goes (normal_of)
    std::string name;    // the path as the mod gave it (".arc" and all): the cooker's name for the file
    std::vector<std::uint8_t> source;
    LumaEventFn fn = nullptr;
    void* user = nullptr;
    LumaHandle request = 0;
    enum class State { Waiting, Cooking, Posted } state = State::Waiting;
    bool cancelled = false;  // the mod is gone while it cooks: the cooking thread forgets it
    // The cooker's answer.
    std::int32_t status = LUMA_OK;
    std::string words;
    struct Item {
        std::string path;
        std::vector<std::uint8_t> bytes;
        bool folder = false;
    };
    std::vector<Item> items;
};

// Never destroyed: the cooking thread waits on it until the process ends.
struct Cooks {
    std::mutex lock;
    std::condition_variable wake;
    std::condition_variable settled;  // a cook posted or forgotten (frame_start waits on it)
    std::vector<std::unique_ptr<CookJob>> jobs;  // waiting, cooking, or posted and not yet delivered or dropped
    bool thread = false;
};
Cooks& cooks() {
    static Cooks* const c = new Cooks;
    return *c;
}
std::atomic<std::uint64_t> g_requests{0};

void forget_locked(Cooks& c, const CookJob* job) {
    for (auto it = c.jobs.begin(); it != c.jobs.end(); ++it) {
        if (it->get() == job) {
            c.jobs.erase(it);
            return;
        }
    }
}

void cook_one(const Cooker& cooker, CookJob& job) {
    LumaCooked* const cooked = cooker.entry(job.name.c_str(), job.source.data(), job.source.size());
    if (cooked == nullptr) {
        job.status = LUMA_E_MEMORY;
        return;
    }
    if (const char* const words = cooker.error(cooked)) {
        job.status = LUMA_E_FORMAT;
        job.words = words;
    } else {
        const std::uint32_t count = cooker.count(cooked);
        job.items.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const char* path = nullptr;
            std::uint64_t size = 0;
            std::uint32_t folder = 0;
            const std::uint8_t* const bytes = cooker.item(cooked, i, &path, &size, &folder);
            CookJob::Item item;
            item.path = path != nullptr ? path : "";
            item.folder = folder != 0u;
            if (!item.folder && bytes != nullptr) {
                item.bytes.assign(bytes, bytes + size);
            }
            job.items.push_back(std::move(item));
        }
    }
    cooker.free(cooked);
}

std::atomic<ShaderBuilder> g_shader_builder{nullptr};

// The programs the cook's materials need and the game lacks come as "%shader/<file>" items: built here, then dropped.
void build_shaders(CookJob& job) {
    constexpr std::string_view prefix = "%shader/";
    ShaderFiles files;
    std::erase_if(job.items, [&](CookJob::Item& item) {
        if (!std::string_view(item.path).starts_with(prefix)) {
            return false;
        }
        files.emplace_back(item.path.substr(prefix.size()), std::move(item.bytes));
        return true;
    });
    if (files.empty() || job.status != LUMA_OK) {
        return;
    }
    const ShaderBuilder build = g_shader_builder.load(std::memory_order_acquire);
    std::string why = build != nullptr ? build(files) : "this game cannot build a new shader while it runs";
    if (!why.empty()) {
        job.status = LUMA_E_FORMAT;
        job.words = "its material needs a shader that could not be built (" + why + "); ship it in the mod's assets/";
        job.items.clear();
    }
}

void cook_loop() {
    Cooks& c = cooks();
    const Cooker& found = *cooker();
    for (;;) {
        CookJob* job = nullptr;
        {
            std::unique_lock lock(c.lock);
            c.wake.wait(lock, [&c, &job] {
                for (const std::unique_ptr<CookJob>& waiting : c.jobs) {
                    if (waiting->state == CookJob::State::Waiting) {
                        job = waiting.get();
                        return true;
                    }
                }
                return false;
            });
            job->state = CookJob::State::Cooking;
        }
        try {
            cook_one(found, *job);
            build_shaders(*job);
        } catch (...) {
            job->status = LUMA_E_MEMORY;
            job->items.clear();
        }
        job->source = {};
        {
            const std::lock_guard lock(c.lock);
            const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
            // Posting under the lock: mod_gone takes it too, so after it returns nothing posts for the mod.
            if (job->cancelled || kernel == nullptr || kernel->post(&job->link.node) != LUMA_OK) {
                forget_locked(c, job);
            } else {
                job->state = CookJob::State::Posted;
            }
        }
        c.settled.notify_all();
    }
}

// 1.2: a modern source (.glb, .gltf, .png, .wav): the cooker answers with whole game paths, one or several, instead of
// paths inside the path given.
bool modern_name(std::string_view name) noexcept {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const std::string ending = key_of_normal(name.substr(dot));
    return ending == ".glb" || ending == ".gltf" || ending == ".png" || ending == ".wav";
}

// The mod's own archive already at `key`: its files that `fresh` does not name, so that a model and then its collision,
// cooked one after the other, stand in one archive as an install makes it.
void kept_of(const LumaMod* mod, const std::string& key, const std::vector<Piece>& fresh, std::deque<CookJob::Item>& out) {
    Table& t = table();
    const std::shared_lock lock(t.lock);
    const auto top = t.tops.find(key);
    if (top == t.tops.end() || top->second.mod != mod) {
        return;
    }
    const auto walk = [&](const auto& self, std::int32_t index, const std::string& inside) -> void {
        const Node& node = t.nodes[static_cast<std::size_t>(index - kProvidedFirst)];
        for (const std::int32_t child : node.children) {
            const Node& at = t.nodes[static_cast<std::size_t>(child - kProvidedFirst)];
            const std::string path = inside.empty() ? at.name : inside + '/' + at.name;
            if (at.folder) {
                self(self, child, path);
                continue;
            }
            const std::string lowered = key_of_normal(path);
            const bool replaced = std::any_of(fresh.begin(), fresh.end(),
                                              [&](const Piece& piece) { return key_of_normal(piece.path) == lowered; });
            if (replaced || at.held == nullptr || at.held->data == nullptr) {
                continue;
            }
            const std::uint8_t* const bytes = at.held->data.get() + at.position;
            out.push_back(CookJob::Item{path, std::vector<std::uint8_t>(bytes, bytes + at.length), false});
        }
    };
    const Node& root = t.nodes[static_cast<std::size_t>(top->second.root - kProvidedFirst)];
    if (root.folder) {
        walk(walk, top->second.root, std::string());
    }
}

// A modern cook's files provided, each archive among them whole.
std::int32_t provide_modern(const CookJob& job, std::uint64_t* held, const char** bad) {
    std::vector<std::pair<std::string, std::vector<Piece>>> tops;
    for (const CookJob::Item& item : job.items) {
        if (item.folder) {
            continue;
        }
        std::string_view path(item.path);
        std::string_view inside;
        const std::string lowered = key_of_normal(path);
        if (const std::size_t at = lowered.find(".arc/"); at != std::string::npos) {
            inside = path.substr(at + 5u);
            path = path.substr(0, at + 4u);
        }
        const std::string top = normal_of(path);
        auto found = std::find_if(tops.begin(), tops.end(), [&](const auto& t) { return t.first == top; });
        if (found == tops.end()) {
            tops.push_back({top, {}});
            found = std::prev(tops.end());
        }
        found->second.push_back(Piece{inside, item.bytes.data(), item.bytes.size(), false});
    }
    if (tops.empty()) {
        return LUMA_E_ARGUMENT;
    }
    for (auto& [top, pieces] : tops) {
        std::deque<CookJob::Item> kept;
        if (!pieces.front().path.empty()) {
            kept_of(job.mod, key_of_normal(top), pieces, kept);
            for (const CookJob::Item& item : kept) {
                pieces.push_back(Piece{item.path, item.bytes.data(), item.bytes.size(), false});
            }
        }
        if (const std::int32_t status = provide_pieces(job.mod, top, pieces, held, bad); status != LUMA_OK) {
            return status;
        }
    }
    return LUMA_OK;
}

// Game thread: the cook's answer, provided first when it cooked.
void cook_deliver(LumaEventNode* node) {
    CookJob* const job = reinterpret_cast<CookLink*>(node)->job;
    std::int32_t status = job->status;
    std::uint64_t held = 0;
    if (status == LUMA_OK) {
        std::vector<Piece> pieces;
        pieces.reserve(job->items.size());
        for (const CookJob::Item& item : job->items) {
            pieces.push_back(Piece{item.path, item.bytes.data(), item.bytes.size(), item.folder});
        }
        const char* bad = nullptr;
        try {
            status = modern_name(job->name) ? provide_modern(*job, &held, &bad)
                                            : provide_pieces(job->mod, job->normal, pieces, &held, &bad);
        } catch (...) {
            status = LUMA_E_MEMORY;
        }
        if (status == LUMA_E_LIMIT) {
            report(job->mod, "assets.cook", 104u, "268435456");  // Service.Limit, as provide reports it
        }
        if (status == LUMA_E_ARGUMENT) {
            status = LUMA_E_FORMAT;  // the cooker gave paths the table does not take: the file's fault, not the mod's
            job->words = "the cooker gave a file path the game cannot hold";
        }
    }
    LumaEvent event{};
    event.size = sizeof(LumaEvent);
    event.kind = LUMA_ASSETS_EVENT_COOKED;
    event.status = status;
    event.handle = job->request;
    if (status == LUMA_E_FORMAT && !job->words.empty()) {
        event.data = job->words.data();
        event.data_size = job->words.size();
    }
    event.value = held;
    if (const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire)) {
        kernel->call(job->mod, LUMA_ASSETS_NAME, job->fn, job->user, &event);
    }
    Cooks& c = cooks();
    const std::lock_guard lock(c.lock);
    forget_locked(c, job);
}

void cook_drop(LumaEventNode* node) {
    Cooks& c = cooks();
    const std::lock_guard lock(c.lock);
    forget_locked(c, reinterpret_cast<CookLink*>(node)->job);
}

void cancel_cooks(const LumaMod* mod) {
    Cooks& c = cooks();
    const std::lock_guard lock(c.lock);
    for (auto it = c.jobs.begin(); it != c.jobs.end();) {
        CookJob& job = **it;
        if (job.mod != mod) {
            ++it;
        } else if (job.state == CookJob::State::Waiting) {
            it = c.jobs.erase(it);
        } else {
            // Cooking: the thread forgets it when done. Posted: the kernel drops the node (cook_drop).
            job.cancelled = true;
            ++it;
        }
    }
}

// ---- The service's calls for layers 2 and 3. ----

std::int32_t assets_provide(const LumaMod* mod, const char* text, const LumaAssetFile* files_given,
                            std::uint32_t count) noexcept {
    static constexpr const char* where = "assets.provide";
    std::string path;
    if (const std::int32_t status = begin(mod, where, text, 0u, path); status != LUMA_OK) {
        return status;
    }
    if (files_given == nullptr) {
        return argument(mod, where, "files");
    }
    if (count == 0u || count > LUMA_ASSETS_PROVIDE_FILES_MOST) {
        return argument(mod, where, "count");
    }
    try {
        // The mod's files and their paths through the kernel (M-029); their data is read as build copies it.
        std::vector<LumaAssetFile> files(count);
        if (mod_kernel()->copy_in(mod, files.data(), files_given, std::uint64_t{count} * sizeof(LumaAssetFile)) != LUMA_OK) {
            return argument(mod, where, "files");
        }
        std::vector<std::string> paths(count);  // never grows: the pieces' views stay
        const std::string normal = normal_of(path);
        if (normal.empty()) {
            return argument(mod, where, "path");
        }
        std::vector<Piece> pieces;
        pieces.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const LumaAssetFile& file = files[i];
            if (file.data == nullptr && file.bytes != 0u) {
                return argument(mod, where, "files");
            }
            if (file.path != nullptr &&
                galaxy::mod_memory::text(mod_kernel(), mod, file.path, LUMA_ASSETS_PATH_MOST, &paths[i]) != LUMA_OK) {
                return argument(mod, where, "files");
            }
            const std::string_view inside(paths[i]);
            if (inside.empty() && count != 1u) {
                return argument(mod, where, "files");
            }
            pieces.push_back(Piece{inside, static_cast<const std::uint8_t*>(file.data), file.bytes, false, mod});
        }
        const char* bad = "files";
        const std::int32_t status = provide_pieces(mod, normal, pieces, nullptr, &bad);
        if (status == LUMA_E_ARGUMENT) {
            return argument(mod, where, bad);
        }
        if (status == LUMA_E_LIMIT) {
            report(mod, where, 104u, "268435456");  // Service.Limit: LUMA_ASSETS_PROVIDE_MOST bytes
        }
        return status;
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::int32_t assets_withdraw(const LumaMod* mod, const char* text) noexcept {
    static constexpr const char* where = "assets.withdraw";
    std::string path;
    if (const std::int32_t status = begin(mod, where, text, 0u, path); status != LUMA_OK) {
        return status;
    }
    try {
        const std::string key = key_of_normal(normal_of(path));
        Table& t = table();
        const std::unique_lock lock(t.lock);
        const auto top = t.tops.find(key);
        if (top == t.tops.end() || top->second.mod != mod) {
            return LUMA_E_NOT_FOUND;
        }
        retire(t, spent_key(mod), top->second.root);
        t.tops.erase(top);
        collect(t);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    return LUMA_OK;
}

std::int32_t assets_cook(const LumaMod* mod, const char* text, const void* data, std::uint64_t bytes, LumaEventFn fn,
                         void* user, LumaHandle* request) noexcept {
    static constexpr const char* where = "assets.cook";
    std::string path;
    if (const std::int32_t status = begin(mod, where, text, 0u, path); status != LUMA_OK) {
        return status;
    }
    if (!galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        return argument(mod, where, "fn");
    }
    if (luma_out_ready(mod_kernel(), mod, request) != LUMA_OK) {
        return argument(mod, where, "request");
    }
    if (data == nullptr || bytes == 0u) {
        return argument(mod, where, "data");
    }
    if (bytes > LUMA_ASSETS_PROVIDE_MOST) {
        report(mod, where, 104u, "268435456");  // Service.Limit
        return LUMA_E_TOO_LARGE;
    }
    {
        // A waiting cook holds its copy (M-084): the mod's at most LUMA_ASSETS_PROVIDE_MOST bytes, every mod's four
        // times that, checked before the copy is made. Only this thread adds; the cooking thread only lets go.
        Cooks& c = cooks();
        const std::lock_guard lock(c.lock);
        std::uint64_t mine = 0u;
        std::uint64_t all = 0u;
        for (const std::unique_ptr<CookJob>& job : c.jobs) {
            all += job->source.size();
            mine += job->mod == mod && !job->cancelled ? job->source.size() : 0u;
        }
        if (mine + bytes > LUMA_ASSETS_PROVIDE_MOST || all + bytes > 4u * LUMA_ASSETS_PROVIDE_MOST) {
            return LUMA_E_BUSY;
        }
    }
    try {
        // The mod's data through the kernel (M-029), before the cooks' lock: a large one takes a while.
        std::vector<std::uint8_t> source(static_cast<std::size_t>(bytes));
        if (mod_kernel()->copy_in(mod, source.data(), data, bytes) != LUMA_OK) {
            return argument(mod, where, "data");
        }
        std::string normal = normal_of(path);
        if (normal.empty()) {
            return argument(mod, where, "path");
        }
        if (cooker() == nullptr) {
            return LUMA_E_ABSENT;
        }
        Cooks& c = cooks();
        const std::lock_guard lock(c.lock);
        std::uint32_t waiting = 0u;
        for (const std::unique_ptr<CookJob>& job : c.jobs) {
            waiting += job->mod == mod && !job->cancelled ? 1u : 0u;
        }
        if (waiting >= LUMA_ASSETS_COOKS_MOST) {
            return LUMA_E_BUSY;
        }
        auto job = std::make_unique<CookJob>();
        job->link.job = job.get();
        job->link.node.mod = mod;
        job->link.node.deliver = cook_deliver;
        job->link.node.drop = cook_drop;
        job->mod = mod;
        job->normal = std::move(normal);
        job->name = path;
        job->source = std::move(source);
        job->fn = fn;
        job->user = user;
        job->request = g_requests.fetch_add(1u, std::memory_order_relaxed) + 1u;
        (void)luma_value_out(mod_kernel(), mod, request, job->request);
        c.jobs.push_back(std::move(job));
        if (!c.thread) {
            std::thread(cook_loop).detach();
            c.thread = true;
        }
        c.wake.notify_one();
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    return LUMA_PENDING;
}

void assets_mod_gone(void*, const LumaMod* mod) {
    withdraw_all(mod);
    cancel_cooks(mod);
}

void assets_mod_end(void*, const LumaMod*) {
    // Nothing: its bytes stay (the game may hold them), and so does their count under its id (M-086).
}

void registered(void*, const LumaServiceKernel* kernel) {
    g_kernel.store(kernel, std::memory_order_release);
}

void (*g_log)(const char*) = nullptr;  // set by providers() before the first mod

// Deterministic mode (luma_service_provider.h frame_start), game thread, at each frame's start: every cook asked before
// it is cooked and its event posted before the frame's events are taken, so a cook asked in one frame is answered at
// the next frame's start every run, however long the cooking takes (the cooking thread runs in real time, the frames
// as fast as the game makes them). Only the game thread asks, so no cook is added while this waits.
constexpr auto kCookWaitMost = std::chrono::seconds(60);
void frame_start(void*) {
    Cooks& c = cooks();
    std::unique_lock lock(c.lock);
    const auto settled = [&c] {
        return std::none_of(c.jobs.begin(), c.jobs.end(),
                            [](const std::unique_ptr<CookJob>& job) { return job->state != CookJob::State::Posted; });
    };
    if (c.settled.wait_for(lock, kCookWaitMost, settled)) {
        return;
    }
    lock.unlock();
    static bool said = false;
    if (!said && g_log != nullptr) {
        said = true;
        g_log("LumaCore assets: cooks asked before a frame were not done after 60 s; the frame went on");
    }
}

const LumaAssetsService kAssets = {
    {sizeof(LumaAssetsService), LUMA_ASSETS_MAJOR, LUMA_ASSETS_MINOR},
    assets_find,
    assets_bytes,
    assets_entry,
    assets_provide,
    assets_withdraw,
    assets_cook,
};

// assets reports only the registry's rows (100, 101, 104). A mod's stop withdraws what it provides and cancels its
// cooks; its end forgets its count.
const LumaServiceProvider kAssetsProvider = {
    sizeof(LumaServiceProvider), LUMA_ASSETS_NAME, &kAssets.base, nullptr, nullptr, 0u, nullptr,
    nullptr, assets_mod_gone, assets_mod_end, registered, frame_start,
};
const LumaServiceProvider* const kProviders[] = {&kAssetsProvider};

}  // namespace

void set_shader_builder(ShaderBuilder builder) noexcept {
    g_shader_builder.store(builder, std::memory_order_release);
}

void set_store(const galaxy::assets::AssetStore* store) noexcept {
    g_store.store(store, std::memory_order_release);
}

std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept {
    g_log = log;
    return kProviders;
}

std::optional<galaxy::assets::Entry> provided_find(std::string_view path) {
    try {
        return provided_at(path);
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<galaxy::assets::Entry> provided_entry(std::int32_t index) {
    if (!is_provided(index)) {
        return std::nullopt;
    }
    Table& t = table();
    const std::shared_lock lock(t.lock);
    const Node* const node = node_at(t, index);
    return node != nullptr ? std::optional<galaxy::assets::Entry>(entry_of(*node, index)) : std::nullopt;
}

std::optional<galaxy::assets::Entry> provided_child(std::int32_t folder, std::uint32_t child) {
    if (!is_provided(folder)) {
        return std::nullopt;
    }
    Table& t = table();
    const std::shared_lock lock(t.lock);
    const Node* const node = node_at(t, folder);
    if (node == nullptr || !node->folder || child >= node->children.size()) {
        return std::nullopt;
    }
    const std::int32_t index = node->children[child];
    return entry_of(*node_at(t, index), index);
}

const std::uint8_t* provided_view(std::int32_t index) noexcept {
    if (!is_provided(index)) {
        return nullptr;
    }
    Table& t = table();
    const std::shared_lock lock(t.lock);
    const Node* const node = node_at(t, index);
    if (node == nullptr || node->held == nullptr || node->held->data == nullptr) {
        return nullptr;
    }
    node->held->shared.store(true, std::memory_order_release);
    return node->held->data.get() + node->position;
}

bool provided_read(std::int32_t index, std::uint64_t offset, std::uint32_t size, void* dst) noexcept {
    if (!is_provided(index)) {
        return false;
    }
    Table& t = table();
    const std::shared_lock lock(t.lock);
    const Node* const node = node_at(t, index);
    if (node == nullptr || node->held == nullptr || node->held->data == nullptr || offset > node->length ||
        node->length - offset < size) {
        return false;
    }
    if (size != 0u) {
        std::memcpy(dst, node->held->data.get() + node->position + offset, size);
    }
    return true;
}

}  // namespace galaxy::luma_assets
