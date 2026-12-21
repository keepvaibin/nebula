// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// LumaCore's file services (docs/modding/reference/services/fs.md): `fs` (the mod's data folder and its own installed files) and
// `fs.exchange` (the Exchange folder, permission fs.exchange). A request is checked on the game thread, done on one
// worker thread in the order made (started at the first request, services/registry.md 10), and answered at a frame's
// start.

#include "galaxy/luma.h"
#include "galaxy/luma_fs_service.h"
#include "galaxy/luma_mod_memory.h"

#include "luma_fs_tree.h"

#include "galaxy/host_extension.h"
#include "galaxy/mod_log.h"
#include "galaxy/mods.h"
#include "galaxy/path_text.h"
#include "galaxy/platform_paths.h"

#include <luma_fs.h>
#include <luma_modlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace galaxy::luma_fs {
namespace {

namespace stdfs = std::filesystem;
using tree::Entry;
using tree::Folder;
using tree::Kind;
using tree::Name;

constexpr std::size_t kPathMost = 255u;              // bytes of a path (the path rule)
constexpr std::size_t kPartsMost = 16u;              // parts of a path
constexpr std::size_t kPartMost = 64u;               // bytes of a part
constexpr std::uint64_t kFileMost = LUMA_FS_FILE_MOST;
constexpr std::uint64_t kDataSpace = 256ull << 20u;  // a mod's data folder
constexpr std::uint64_t kExchangeSpace = 1ull << 30u; // the Exchange folder
constexpr std::uint64_t kListBytesMost = 1ull << 20u;
constexpr std::size_t kListEntriesMost = 65536u;
constexpr std::uint32_t kRequestsMost = LUMA_FS_REQUESTS_MOST;
// Bytes of writes waiting for the worker (each a copy made at the call): one mod's, and every mod's (M-084). Past
// them a write answers LUMA_E_BUSY until the worker has written what waits.
constexpr std::uint64_t kHeldMost = LUMA_FS_WRITES_HELD_MOST;
constexpr std::uint64_t kHeldAllMost = 4u * LUMA_FS_WRITES_HELD_MOST;

const char* const kFsName = LUMA_FS_NAME;
const char* const kExchangeName = LUMA_FS_EXCHANGE_NAME;

std::atomic<const LumaServiceKernel*> g_kernel{nullptr};

// The kernel a call reads and writes the mod's memory through (M-029). Set while a call runs: enter checks it.
const LumaServiceKernel* mod_kernel() noexcept {
    return g_kernel.load(std::memory_order_acquire);
}
void (*g_log)(const char*) = nullptr;  // set by providers() before the first mod

// ---- The path rule (fs.md) -----------------------------------------------------------------------------------------

char fold(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool same_name(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); i++) {
        if (fold(a[i]) != fold(b[i])) {
            return false;
        }
    }
    return true;
}

bool part_in_rule(std::string_view part) noexcept {
    if (part.empty() || part.size() > kPartMost) {
        return false;
    }
    if (part.front() == ' ' || part.front() == '.' || part.back() == ' ' || part.back() == '.') {
        return false;
    }
    for (const char c : part) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (!letter && !digit && c != ' ' && c != '-' && c != '_' && c != '.') {
            return false;
        }
    }
    // The names Windows keeps for devices, alone or before a '.', in any case.
    const std::string_view stem = part.substr(0, part.find('.'));
    if (same_name(stem, "con") || same_name(stem, "prn") || same_name(stem, "aux") || same_name(stem, "nul")) {
        return false;
    }
    if (stem.size() == 4u && (same_name(stem.substr(0, 3), "com") || same_name(stem.substr(0, 3), "lpt")) &&
        stem[3] >= '1' && stem[3] <= '9') {
        return false;
    }
    // The game's half-written files (atomic_file.cpp): "<name>.tmp.<process>.<sequence>".
    if (const std::size_t at = part.find(".tmp."); at != std::string_view::npos) {
        const std::string_view tail = part.substr(at + 5u);
        if (!tail.empty() && std::all_of(tail.begin(), tail.end(), [](char c) { return (c >= '0' && c <= '9') || c == '.'; })) {
            return false;
        }
    }
    return true;
}

// The parts of a path in the rule into *parts (cleared first); false when it breaks it. "" gives no parts, allowed
// only when `empty_ok`.
bool split_path(std::string_view path, bool empty_ok, std::vector<std::string>* parts) {
    parts->clear();
    if (path.empty()) {
        return empty_ok;
    }
    if (path.size() > kPathMost) {
        return false;
    }
    std::size_t start = 0;
    for (;;) {
        const std::size_t slash = path.find('/', start);
        const std::string_view part = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (!part_in_rule(part) || parts->size() == kPartsMost) {
            parts->clear();
            return false;
        }
        parts->emplace_back(part);
        if (slash == std::string_view::npos) {
            return true;
        }
        start = slash + 1u;
    }
}

// A mod's id as the session names it (a modpack member's "<pack>+<member>" too), by luma.h's rule (a '.' inside an
// id too: M-083).
bool valid_id(std::string_view id) noexcept {
    return galaxy::luma::valid_session_mod_id(id);
}

// ---- The disk (worker thread) --------------------------------------------------------------------------------------

// Files Nebula keeps in these folders for itself, by names no mod can give (a part never starts with '.').
// In a data folder: that Nebula made it, so a link to such a folder may be emptied by FORGET and any other may not (M-15).
constexpr std::string_view kMadeHere = ".nebula-data";
// In the Exchange folder: which mod wrote each file (M-27), a line each, the last one of a path holding.
constexpr std::string_view kWriters = ".nebula-writers";

bool nebulas_own(std::string_view name) noexcept {
    return name == kMadeHere || name == kWriters;
}

// A root (the data folder, the Exchange folder, the installed folder) as the player made it: a link or junction there
// is followed, once (a player may keep one of them elsewhere). Below a root no link is (luma_fs_tree.h).
Kind root_kind_of(const stdfs::path& path) {
    Kind kind = Kind::Missing;
    (void)Folder::root(path, &kind);
    return kind;
}

// The folder's entry named `name` up to letter case, as the folder spells it; empty when there is none. Names in the
// rule are ASCII, so folding ASCII letters is the whole comparison. Two entries equal up to case (made outside Nebula
// where names keep case): the exact spelling, else the first in byte order, so the answer does not hang on the
// folder's order.
Name scan_child(const Folder& folder, const std::string& name) {
    const Entry* found = nullptr;
    std::vector<Entry> entries;
    (void)folder.entries(&entries);
    for (const Entry& entry : entries) {
        if (!same_name(entry.text, name)) {
            continue;
        }
        if (entry.text == name) {
            return entry.name;
        }
        if (found == nullptr || entry.text < found->text) {
            found = &entry;
        }
    }
    return found == nullptr ? Name() : found->name;
}

// Whether `folder` has an entry spelled exactly `name` (byte for byte) other than `self`.
bool other_spelled(const Folder& folder, const std::string& name, const Name& self) {
    std::vector<Entry> entries;
    (void)folder.entries(&entries);
    const std::string own = tree::text_of(self);
    return std::any_of(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.text == name && entry.text != own; });
}

// The child of `folder` named `name` up to letter case (fs.md): the exact name first, else, where the system's
// names keep case (Linux, Android, a case-sensitive Apple volume), the folder's entry of that name up to case. On
// Windows a miss of the exact name is a miss of every case. `spelled`: as the folder spells it (a scan where the system
// ignores case), for a write that keeps the file's case. Empty when there is none. *kind: what it is.
Name find_child(const Folder& folder, const std::string& name, bool spelled, Kind* kind) {
    Name exact = tree::name_of(name);
    *kind = folder.kind(exact);
    if (*kind != Kind::Missing) {
#if defined(_WIN32) || defined(__APPLE__)
        if (spelled) {
            if (Name found = scan_child(folder, name); !found.empty()) {
                return found;
            }
        }
#else
        (void)spelled;
#endif
        return exact;
    }
#if defined(_WIN32)
    return {};
#else
    Name found = scan_child(folder, name);
    *kind = found.empty() ? Kind::Missing : folder.kind(found);
    return found;
#endif
}

// Where a path is: the folder that holds its last name, open, and that name (its existing case, or the one to make). The
// root itself ("") is `in` with no name.
struct Place {
    std::int32_t status = LUMA_OK;  // LUMA_OK, LUMA_E_NOT_FOUND, LUMA_E_DENIED, LUMA_E_IO
    Folder in;
    Name name;
    Kind kind = Kind::Missing;
    stdfs::path path;  // the same as a path, for what is given out
};

// Says in a data folder that Nebula made it. A folder from before this was said says so at its first write; one behind a
// link never: Nebula did not make that, and the player may have pointed the link at anything.
void say_made_here(const Folder& folder) {
    if (folder.kind(tree::name_of(kMadeHere)) == Kind::Missing) {
        (void)folder.write(tree::name_of(kMadeHere), "Nebula made this folder for a mod's data. FORGET on the Mods page deletes what is in it.\n");
    }
}

// Walks `parts` from `root`, each folder opened from the one before it, none through a link. A missing last part is a Place
// of kind Missing at the name given; a missing folder before it is NOT_FOUND unless `make` (then it is made).
Place resolve(const stdfs::path& root, const std::vector<std::string>& parts, bool make) {
    Place place;
    place.path = root;
    place.in = Folder::root(root, &place.kind);
    if (place.kind == Kind::Missing && make) {
        std::error_code error;
        stdfs::create_directories(root, error);
        place.in = Folder::root(root, &place.kind);
    }
    if (place.kind != Kind::Folder) {
        place.status = place.kind == Kind::Missing ? LUMA_E_NOT_FOUND : LUMA_E_DENIED;
        return place;
    }
    for (std::size_t i = 0; i < parts.size(); i++) {
        const bool last = i + 1u == parts.size();
        Kind kind = Kind::Missing;
        Name next = find_child(place.in, parts[i], make && last, &kind);
        if (next.empty()) {
            next = tree::name_of(parts[i]);
            if (!last && !make) {
                place.status = LUMA_E_NOT_FOUND;
                return place;
            }
            kind = last ? Kind::Missing : Kind::Folder;
        }
        if (kind == Kind::Other) {
            place.status = LUMA_E_DENIED;
            return place;
        }
        place.path /= next;
        if (last) {
            place.name = std::move(next);
            place.kind = kind;
            return place;
        }
        if (kind != Kind::Folder) {
            place.status = LUMA_E_NOT_FOUND;  // a file where a folder of the path would be
            return place;
        }
        Folder inside = place.in.open(next, make);
        if (!inside) {
            // What was a folder a moment ago is none now, or the system refuses it.
            place.status = place.in.kind(next) == Kind::Missing ? (make ? LUMA_E_IO : LUMA_E_NOT_FOUND) : LUMA_E_DENIED;
            return place;
        }
        place.in = std::move(inside);
        place.kind = Kind::Folder;
    }
    return place;
}

// A folder's bytes, and of the Exchange folder's how many each mod wrote.
struct Use {
    std::uint64_t bytes = 0;
    std::map<std::string, std::uint64_t> of;
};

// Which mod wrote each file of the Exchange folder, by its path in lower case. The folder is the player's and every
// allowed mod's, so a file nobody here wrote has no entry.
using Writers = std::map<std::string, std::string>;

// The bytes of the plain files under `folder` (links not followed, not counted), and of `writers`' files by mod. What
// Nebula keeps at the root for itself is not counted.
void folder_use(const Folder& folder, const std::string& prefix, const Writers& writers, Use* use) {
    std::vector<Entry> entries;
    (void)folder.entries(&entries);
    for (const Entry& entry : entries) {
        if (prefix.empty() && nebulas_own(entry.text)) {
            continue;
        }
        std::string path = prefix + entry.text;
        std::transform(path.begin(), path.end(), path.begin(), fold);
        if (entry.kind == Kind::File) {
            use->bytes += entry.size;
            if (const auto writer = writers.find(path); writer != writers.end()) {
                use->of[writer->second] += entry.size;
            }
        } else if (entry.kind == Kind::Folder) {
            if (const Folder inside = folder.open(entry.name, false)) {
                folder_use(inside, path + '/', writers, use);
            }
        }
    }
}

std::uint64_t folder_bytes(const stdfs::path& root) {
    Kind kind = Kind::Missing;
    Use use;
    if (const Folder folder = Folder::root(root, &kind)) {
        folder_use(folder, {}, {}, &use);
    }
    return use.bytes;
}

// FORGET of a data folder: everything in it goes, then the folder. A link there goes alone unless the folder it leads to is
// one Nebula made (a player moved it to another disk): what the player keeps at the other end of a link is not a mod's
// data (M-15). True when the folder behind a link was left as it is, *left its path.
bool forget_root(const stdfs::path& root, stdfs::path* left) {
    const bool link = tree::is_link(root);
    Kind kind = Kind::Missing;
    bool kept = false;
    {
        const Folder folder = Folder::root(root, &kind);
        if (folder && (!link || folder.kind(tree::name_of(kMadeHere)) == Kind::File)) {
            std::uint64_t files = 0;
            (void)tree::empty(folder, &files);
        } else if (folder) {
            std::error_code error;
            *left = stdfs::canonical(root, error);
            kept = true;
        }
    }
    if (link || kind == Kind::Folder) {
        std::error_code error;
        stdfs::remove(root, error);
    }
    return kept;
}

// The list's lines under `folder` (prefix: the lines' path so far), depth-first; `parts` counts the path's parts so
// far with the asked path's. LUMA_OK or LUMA_E_TOO_LARGE.
std::int32_t list_into(const Folder& folder, const std::string& prefix, std::size_t parts, std::size_t path_bytes,
                       bool recursive, std::vector<std::string>* lines, std::uint64_t* bytes) {
    std::vector<Entry> entries;
    (void)folder.entries(&entries);
    // Only what a path can name: plain files and folders in the rule, within its parts and bytes.
    std::erase_if(entries, [&](const Entry& entry) {
        return (entry.kind != Kind::File && entry.kind != Kind::Folder) || !part_in_rule(entry.text) || parts + 1u > kPartsMost ||
               path_bytes + (path_bytes == 0u ? 0u : 1u) + entry.text.size() > kPathMost;
    });
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.text < b.text; });
    for (const Entry& entry : entries) {
        std::string line = prefix + entry.text;
        if (entry.kind == Kind::Folder) {
            line += '/';
        }
        *bytes += line.size() + 1u;
        lines->push_back(line);
        if (lines->size() > kListEntriesMost || *bytes > kListBytesMost) {
            return LUMA_E_TOO_LARGE;
        }
        if (recursive && entry.kind == Kind::Folder) {
            const std::size_t child_bytes = path_bytes + (path_bytes == 0u ? 0u : 1u) + entry.text.size();
            if (const Folder inside = folder.open(entry.name, false)) {
                if (const std::int32_t status = list_into(inside, line, parts + 1u, child_bytes, true, lines, bytes); status != LUMA_OK) {
                    return status;
                }
            }
        }
    }
    return LUMA_OK;
}

// ---- Requests ------------------------------------------------------------------------------------------------------

enum class Root : std::uint8_t { Data, Package, Exchange };
enum class Op : std::uint8_t { Read, Write, Remove, Move, List, Forget };

struct Request;
struct ModState;

struct Node {
    LumaEventNode event;
    Request* request;
};

struct Request {
    Node node{};
    ModState* owner = nullptr;  // g_lock; null once the mod is gone (then nothing is posted or called for it)
    Request* next = nullptr;    // g_lock: the owner's list
    bool cancelled = false;     // g_lock: the mod cancelled it (no event)
    bool taken = false;         // game thread, in the event's call
    bool exchange = false;      // asked through fs.exchange (the event's service name)
    Root root = Root::Data;
    Op op = Op::Read;
    bool recursive = false;
    std::uint32_t kind = 0;
    LumaHandle handle = 0;
    LumaEventFn fn = nullptr;
    void* user = nullptr;
    stdfs::path folder;  // the root's folder, set on the game thread
    std::vector<std::string> parts;
    std::vector<std::string> to_parts;  // move's
    // In: write's bytes. Out: read's bytes, list's text. Written by the worker before it posts, read on the game
    // thread after.
    std::string bytes;
    std::string id;               // the mod's: whose file a write to the Exchange folder makes, whose data FORGET deletes
    const char* space = nullptr;  // the worker, with LUMA_E_LIMIT: the space that is full, in words
    std::uint64_t held = 0;  // g_lock: a write's bytes counted in ModState::held and g_held until written
    std::uint64_t seq = 0;   // the worker's lock: its place in the order made (1 the first)
    std::int32_t status = LUMA_OK;
    std::uint64_t value = 0;
};

struct ModState {
    const LumaMod* mod = nullptr;
    std::string id;
    stdfs::path package;        // game thread: the mod's folder in the Mods folder, found at its first package request
    bool package_looked = false; // game thread
    std::uint32_t open = 0;     // g_lock: requests counted against kRequestsMost
    std::uint64_t held = 0;     // g_lock: bytes of its writes waiting for the worker (kHeldMost)
    bool limit_said = false;    // game thread: LUMA_E_LIMIT of the data folder said on the Mods page
    bool exchange_said = false; // likewise, the Exchange folder
    Request* first = nullptr;   // g_lock
};

// The worker is detached and may still run as the process ends: its lock is made once and never destroyed (M-098).
std::mutex& g_lock = *new std::mutex;
std::uint64_t g_held = 0;  // g_lock: every mod's write bytes waiting (kHeldAllMost)
std::vector<std::unique_ptr<ModState>> g_mods;  // game thread
std::atomic<LumaHandle> g_next_handle{1};
Request* g_in_call = nullptr;  // game thread: the request whose event's call runs

// The worker (M-085): kWorkerThreads threads and a lane per folder. A folder's requests (a mod's data folder, its
// package, the Exchange folder) run one at a time in the order made, so a read after a write gives its bytes; other
// folders' run beside them, so one mod's slow write delays no other mod's data folder. The harness's fixed steps run
// one request at a time in the order made, every mod's events posted in that order each run. Made at the first
// request and never freed, so a request still queued at the process's end meets no destroyed lock.
constexpr std::size_t kWorkerThreads = 4;
struct Worker {
    std::mutex lock;
    std::condition_variable ready;
    std::condition_variable progress;  // a job done (finish and frame_start wait on it)
    std::deque<Request*> jobs;         // waiting, in the order made (seq rising)
    struct Running {
        stdfs::path::string_type lane;  // its folder
        std::uint64_t seq;
    };
    std::vector<Running> running;  // taken and not yet done
    std::uint64_t queued = 0;      // jobs queued (the last seq given)
    std::uint64_t done = 0;        // jobs done
    bool started = false;          // a thread runs
};
Worker* g_worker = nullptr;      // game thread makes it; its fields under its lock
std::mutex g_worker_make;        // forget_data may come from any thread

void answer(Request* request);
void work(Request* request);

bool fixed_steps() noexcept {
    return (galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
}

// With the worker's lock: the first waiting job whose folder has none running (the first of its lane, as every
// earlier one of that lane runs or is done), taken; null with none.
Request* take_locked(Worker& w) {
    if (fixed_steps() && !w.running.empty()) {
        return nullptr;
    }
    for (auto it = w.jobs.begin(); it != w.jobs.end(); ++it) {
        Request* const request = *it;
        const stdfs::path::string_type& lane = request->folder.native();
        const bool busy = std::any_of(w.running.begin(), w.running.end(),
                                      [&lane](const Worker::Running& r) { return r.lane == lane; });
        if (!busy) {
            w.running.push_back(Worker::Running{lane, request->seq});
            w.jobs.erase(it);
            return request;
        }
    }
    return nullptr;
}

// With the worker's lock: the oldest seq not yet done (the largest u64 with none).
std::uint64_t oldest_open_locked(const Worker& w) {
    std::uint64_t oldest = w.jobs.empty() ? std::numeric_limits<std::uint64_t>::max() : w.jobs.front()->seq;
    for (const Worker::Running& r : w.running) {
        oldest = std::min(oldest, r.seq);
    }
    return oldest;
}

void worker_loop(Worker* w) {
    for (;;) {
        Request* request = nullptr;
        std::uint64_t seq = 0;
        {
            std::unique_lock<std::mutex> jobs_lock(w->lock);
            w->ready.wait(jobs_lock, [w, &request] { return (request = take_locked(*w)) != nullptr; });
            seq = request->seq;
        }
        work(request);  // it answers (and may free) the request: only seq is read after
        {
            const std::lock_guard<std::mutex> jobs_lock(w->lock);
            w->running.erase(std::find_if(w->running.begin(), w->running.end(),
                                          [seq](const Worker::Running& r) { return r.seq == seq; }));
            w->done++;
        }
        w->progress.notify_all();
        w->ready.notify_all();  // its lane is free (and, in fixed steps, the next job may go)
    }
}

Worker* worker() {
    const std::lock_guard<std::mutex> lock(g_worker_make);
    if (g_worker == nullptr) {
        g_worker = new (std::nothrow) Worker();
        if (g_worker == nullptr) {
            return nullptr;
        }
        for (std::size_t i = 0; i < kWorkerThreads; i++) {
            try {
                std::thread(worker_loop, g_worker).detach();
                g_worker->started = true;
            } catch (...) {
                break;  // the threads that started serve every lane
            }
        }
        if (!g_worker->started && g_log != nullptr) {
            g_log("LumaCore fs: the worker thread could not start; every request answers LUMA_E_IO");
        }
    }
    return g_worker;
}

// Requests the worker queued and the walks it saved: a folder's bytes measured once and kept up to date by the writes,
// removes and moves done there (one lane each, so only that lane's thread changes its entry), measured again after
// kMeasureAgain (the player may change the folder) and before a write is refused on them (M-085: each write walked the
// whole folder before).
constexpr auto kMeasureAgain = std::chrono::seconds(5);
struct Measured {
    Use use;
    std::chrono::steady_clock::time_point at{};
};
std::mutex& g_measured_lock = *new std::mutex;
std::map<stdfs::path::string_type, Measured>& g_measured = *new std::map<stdfs::path::string_type, Measured>;
std::set<stdfs::path::string_type>& g_said_made = *new std::set<stdfs::path::string_type>;  // data folders say_made_here saw

// The Exchange folder's writers (M-27), read once from its own file there. A change is kept before the file it is about is
// written, so a mod's file is never there without its name.
struct WritersKept {
    std::mutex lock;
    stdfs::path root;  // the folder they were read from
    Writers of;
    std::size_t lines = 0;  // of the file: rewritten once most of them say nothing any more
};
WritersKept& g_writers = *new WritersKept;
constexpr std::uint64_t kWritersMost = 64ull << 20u;

std::string writer_line(const std::string& path, const std::string& id) {
    return path + '\t' + id + '\n';
}

// With its lock: the writers of the Exchange folder `root`, open as `folder`.
Writers& writers_locked(const stdfs::path& root, const Folder& folder) {
    if (g_writers.root == root) {
        return g_writers.of;
    }
    g_writers.of.clear();
    g_writers.lines = 0;
    std::string text;
    if (folder && folder.read(tree::name_of(kWriters), kWritersMost, &text) == LUMA_OK) {
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t end = std::min(text.find('\n', at), text.size());
            const std::string_view line = std::string_view(text).substr(at, end - at);
            at = end + 1u;
            g_writers.lines++;
            const std::size_t tab = line.find('\t');
            if (tab == std::string_view::npos || tab == 0u) {
                continue;  // a line a power cut left half written
            }
            const std::string path(line.substr(0, tab));
            const std::string_view id = line.substr(tab + 1u);
            if (valid_id(id)) {
                g_writers.of[path] = std::string(id);
            } else {
                g_writers.of.erase(path);
            }
        }
        if (!text.empty() && text.back() != '\n') {
            (void)folder.append(tree::name_of(kWriters), "\n");  // the next line starts on its own
        }
    }
    g_writers.root = root;
    return g_writers.of;
}

// With its lock: what changed, given as the lines to add, or the whole file again when it is mostly old lines. False when
// the disk took neither.
bool writers_keep(const Folder& folder, const std::string& added, std::size_t added_lines) {
    const Name name = tree::name_of(kWriters);
    if (g_writers.lines + added_lines > 2u * g_writers.of.size() + 1024u) {
        std::string whole;
        for (const auto& [path, id] : g_writers.of) {
            whole += writer_line(path, id);
        }
        if (folder.write(name, whole)) {
            g_writers.lines = g_writers.of.size();
            return true;
        }
    }
    if (folder.append(name, added)) {
        g_writers.lines += added_lines;
        return true;
    }
    return false;
}

std::string lower_path(const std::vector<std::string>& parts) {
    std::string path;
    for (const std::string& part : parts) {
        path += (path.empty() ? "" : "/") + part;
    }
    std::transform(path.begin(), path.end(), path.begin(), fold);
    return path;
}

// `path` of the Exchange folder is `id`'s from here on.
bool writer_is(const stdfs::path& root, const Folder& folder, const std::string& path, const std::string& id) {
    const std::lock_guard<std::mutex> lock(g_writers.lock);
    Writers& of = writers_locked(root, folder);
    if (const auto was = of.find(path); was != of.end() && was->second == id) {
        return true;
    }
    of[path] = id;
    return writers_keep(folder, writer_line(path, id), 1u);
}

// `from` (a file, or a folder with what is in it) is gone, or is `to` now.
void writer_went(const stdfs::path& root, const Folder& folder, const std::string& from, const std::string* to) {
    const std::lock_guard<std::mutex> lock(g_writers.lock);
    Writers& of = writers_locked(root, folder);
    std::vector<std::pair<std::string, std::string>> moved;
    std::string added;
    std::size_t lines = 0;
    for (auto it = of.lower_bound(from); it != of.end() && it->first.starts_with(from);) {
        if (it->first.size() != from.size() && it->first[from.size()] != '/') {
            ++it;  // "a b", between "a" and "a/b"
            continue;
        }
        added += writer_line(it->first, {});
        lines++;
        if (to != nullptr) {
            moved.emplace_back(*to + it->first.substr(from.size()), it->second);
        }
        it = of.erase(it);
    }
    for (auto& [path, id] : moved) {
        added += writer_line(path, id);
        lines++;
        of[path] = std::move(id);
    }
    if (lines != 0u) {
        (void)writers_keep(folder, added, lines);
    }
}

// Queues `request` for the worker; without one it is answered LUMA_E_IO at once.
void queue(Request* request) {
    Worker* w = worker();
    if (w == nullptr || !w->started) {
        request->status = LUMA_E_IO;
        answer(request);
        return;
    }
    try {
        const std::lock_guard<std::mutex> lock(w->lock);
        w->jobs.push_back(request);
        request->seq = ++w->queued;
    } catch (...) {
        request->status = LUMA_E_MEMORY;  // linked and counted already: answered, so its event closes it
        answer(request);
        return;
    }
    w->ready.notify_all();  // a thread that can take it (another may wait on a busy lane)
}

void report(const LumaMod* mod, const char* where, std::uint32_t code, const char* a = nullptr, const char* b = nullptr) noexcept {
    const char* args[2] = {a, b};
    const std::uint32_t count = a == nullptr ? 0u : b == nullptr ? 1u : 2u;
    if (const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire)) {
        kernel->report(mod, where, code, args, count);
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

ModState* state_of(const LumaMod* mod) noexcept {
    for (const std::unique_ptr<ModState>& state : g_mods) {
        if (state->mod == mod) {
            return state.get();
        }
    }
    return nullptr;
}

void unlink(Request* request) noexcept {  // g_lock
    if (request->owner == nullptr) {
        return;
    }
    for (Request** at = &request->owner->first; *at != nullptr; at = &(*at)->next) {
        if (*at == request) {
            *at = request->next;
            break;
        }
    }
    request->next = nullptr;
    request->owner = nullptr;
}

void deliver(LumaEventNode* node);
void drop(LumaEventNode* node);

// A cancelled read or list gives its place back at the cancel (the worker skips it; it holds no bytes); a cancelled
// write, remove or move still happens, holding its bytes, so its place is given back when the worker is done with it:
// the 32 bound memory too.
bool freed_at_cancel(const Request& request) noexcept {
    return request.cancelled && (request.op == Op::Read || request.op == Op::List);
}

// The worker's answer (once): the event for the frame's start, or the request freed when its mod is gone.
void answer(Request* request) {
    const std::lock_guard<std::mutex> lock(g_lock);
    if (request->owner == nullptr) {
        delete request;  // the mod is gone: nothing is posted for it (luma_service_provider.h, mod_gone)
        return;
    }
    const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
    if (kernel == nullptr || kernel->post(&request->node.event) != LUMA_OK) {
        if (!freed_at_cancel(*request) && request->owner->open > 0u) {
            request->owner->open--;
        }
        unlink(request);
        delete request;
    }
}

// Game thread, at the frame's start: the event unless the request was cancelled or its mod is gone; then it is closed.
void deliver(LumaEventNode* node) {
    Request* const request = reinterpret_cast<Node*>(node)->request;
    bool call = false;
    ModState* owner = nullptr;  // game thread: live until mod_end, which comes after mod_gone unlinked everything
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        if (request->owner != nullptr) {
            owner = request->owner;
            call = !request->cancelled;
            if (!freed_at_cancel(*request) && owner->open > 0u) {
                owner->open--;
            }
            unlink(request);
        }
    }
    // A full folder is said on the Mods page once a session for each mod and folder (header, LUMA_E_LIMIT).
    if (call && request->status == LUMA_E_LIMIT) {
        bool& said = request->exchange ? owner->exchange_said : owner->limit_said;
        if (!said) {
            said = true;
            report(node->mod, request->exchange ? "fs.exchange.write" : "fs.write", 104u,
                   request->space == nullptr ? "256 MiB" : request->space);  // Service.Limit
        }
    }
    const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire);
    if (call && kernel != nullptr) {
        LumaEvent event{};
        event.size = sizeof(event);
        event.kind = request->kind;
        event.status = request->status;
        event.handle = request->handle;
        event.value = request->status == LUMA_OK ? request->value : 0u;
        g_in_call = request;
        kernel->call(node->mod, request->exchange ? kExchangeName : kFsName, request->fn, request->user, &event);
        g_in_call = nullptr;
    }
    delete request;
}

// Game thread: the mod is gone and the node was queued.
void drop(LumaEventNode* node) {
    Request* const request = reinterpret_cast<Node*>(node)->request;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        unlink(request);
    }
    delete request;
}

// ---- The worker's part ---------------------------------------------------------------------------------------------

std::int32_t do_read(Request& request) {
    const Place place = resolve(request.folder, request.parts, false);
    if (place.status != LUMA_OK) {
        return place.status;
    }
    if (place.kind != Kind::File) {
        return LUMA_E_NOT_FOUND;  // missing, or a folder
    }
    const std::int32_t status = place.in.read(place.name, kFileMost, &request.bytes);
    request.value = status == LUMA_OK ? request.bytes.size() : 0u;
    return status;
}

// What the folder holds: kept (g_measured), or walked when older than kMeasureAgain or `again`. `shared`: the Exchange
// folder, where each mod's part is counted too.
Use measured_use(const stdfs::path& root, bool shared, bool again) {
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard<std::mutex> lock(g_measured_lock);
        const auto it = g_measured.find(root.native());
        if (!again && it != g_measured.end() && now - it->second.at < kMeasureAgain) {
            return it->second.use;
        }
    }
    Use use;
    Kind kind = Kind::Missing;
    if (const Folder folder = Folder::root(root, &kind)) {
        if (shared) {
            const std::lock_guard<std::mutex> lock(g_writers.lock);
            folder_use(folder, {}, writers_locked(root, folder), &use);
        } else {
            folder_use(folder, {}, {}, &use);
        }
    }
    const std::lock_guard<std::mutex> lock(g_measured_lock);
    g_measured[root.native()] = Measured{use, now};
    return use;
}

// A file of `old` bytes that was `was`'s (empty: no mod's) is one of `now` bytes of `id`'s; kept only if measured.
void measured_write(const stdfs::path& folder, const std::string& was, std::uint64_t old, const std::string& id, std::uint64_t now) {
    const std::lock_guard<std::mutex> lock(g_measured_lock);
    const auto it = g_measured.find(folder.native());
    if (it == g_measured.end()) {
        return;
    }
    Use& use = it->second.use;
    use.bytes = use.bytes - std::min(use.bytes, old) + now;
    if (const auto part = use.of.find(was); part != use.of.end()) {
        part->second -= std::min(part->second, old);
    }
    if (!id.empty()) {
        use.of[id] += now;
    }
}

// The folder changed in a way not counted (a remove, a move, a forget): measured again at its next write.
void measured_forget(const stdfs::path& folder) {
    const std::lock_guard<std::mutex> lock(g_measured_lock);
    g_measured.erase(folder.native());
}

std::int32_t do_write(Request& request) {
    const bool shared = request.root == Root::Exchange;
    const std::string path = shared ? lower_path(request.parts) : std::string();
    Kind kind = Kind::Missing;
    // The folder's bytes, the file's own old bytes not counted (it is replaced). Kept between writes and measured
    // again every kMeasureAgain, and before a refusal: the player may change the folder between two writes.
    Place place = resolve(request.folder, request.parts, false);
    std::uint64_t old = 0;
    std::string was;  // whose the file is until now
    if (place.status == LUMA_OK && place.kind == Kind::File) {
        (void)place.in.kind(place.name, &old);
        if (shared) {
            const Folder folder = Folder::root(request.folder, &kind);
            const std::lock_guard<std::mutex> lock(g_writers.lock);
            const Writers& of = writers_locked(request.folder, folder);
            if (const auto writer = of.find(path); writer != of.end()) {
                was = writer->second;
            }
        }
    }
    const auto fits = [&](bool again) {
        const Use use = measured_use(request.folder, shared, again);
        if (shared) {
            const auto part = use.of.find(request.id);
            const std::uint64_t mine = part == use.of.end() ? 0u : part->second;
            if (mine - (was == request.id ? std::min(mine, old) : 0u) + request.bytes.size() > kExchangeShare) {
                request.space = "256 MiB";
                return false;
            }
        }
        request.space = shared ? "1 GiB" : "256 MiB";
        return use.bytes - std::min(use.bytes, old) + request.bytes.size() <= (shared ? kExchangeSpace : kDataSpace);
    };
    if (!fits(false) && !fits(true)) {
        return LUMA_E_LIMIT;
    }
    place = resolve(request.folder, request.parts, true);
    if (place.status != LUMA_OK) {
        return place.status;
    }
    if (place.kind == Kind::Folder) {
        return LUMA_E_EXISTS;
    }
    if (shared) {
        const Folder folder = Folder::root(request.folder, &kind);
        if (!folder || !writer_is(request.folder, folder, path, request.id)) {
            return LUMA_E_IO;  // a file that would be counted for nobody is not written
        }
    } else {
        bool first = false;
        {
            const std::lock_guard<std::mutex> lock(g_measured_lock);
            first = g_said_made.insert(request.folder.native()).second;
        }
        if (first && !tree::is_link(request.folder)) {
            if (const Folder folder = Folder::root(request.folder, &kind)) {
                say_made_here(folder);
            }
        }
    }
    if (!place.in.write(place.name, request.bytes)) {
        measured_forget(request.folder);  // what stayed is not known
        return LUMA_E_IO;
    }
    measured_write(request.folder, was, old, shared ? request.id : std::string(), request.bytes.size());
    request.value = request.bytes.size();
    request.bytes.clear();
    request.bytes.shrink_to_fit();
    return LUMA_OK;
}

std::int32_t do_remove(Request& request) {
    measured_forget(request.folder);
    const Place place = resolve(request.folder, request.parts, false);
    if (place.status != LUMA_OK) {
        // An empty data folder never made: nothing to remove ("" is the folder itself).
        return request.parts.empty() && place.status == LUMA_E_NOT_FOUND ? LUMA_OK : place.status;
    }
    if (place.kind == Kind::Missing) {
        return LUMA_E_NOT_FOUND;
    }
    std::uint64_t files = 0;
    bool ok = true;
    std::vector<Entry> entries;
    if (request.parts.empty()) {
        // "": the data folder's contents; the folder stays, with what Nebula says in it.
        ok = place.in.entries(&entries);
        std::erase_if(entries, [](const Entry& entry) { return nebulas_own(entry.text); });
    } else {
        entries.push_back(Entry{place.name, {}, place.kind, 0u});
    }
    for (const Entry& entry : entries) {
        if (entry.kind == Kind::Folder) {
            if (const Folder inside = place.in.open(entry.name, false)) {
                ok = tree::empty(inside, &files) && ok;
            }
        }
        // A file gone meanwhile (the player, another mod's request) is not a failure: it is not there either way.
        bool was = false;
        ok = place.in.remove(entry.name, &was) && ok;
        files += was && entry.kind == Kind::File ? 1u : 0u;
    }
    if (request.root == Root::Exchange && ok) {
        Kind kind = Kind::Missing;
        if (const Folder folder = Folder::root(request.folder, &kind)) {
            writer_went(request.folder, folder, lower_path(request.parts), nullptr);
        }
    }
    request.value = files;
    return ok ? LUMA_OK : LUMA_E_IO;
}

std::int32_t do_move(Request& request) {
    measured_forget(request.folder);
    const Place from = resolve(request.folder, request.parts, false);
    if (from.status != LUMA_OK) {
        return from.status;
    }
    if (from.kind == Kind::Missing) {
        return LUMA_E_NOT_FOUND;
    }
    // Only the letter case changes: the same file, given the new case in place.
    bool same = request.parts.size() == request.to_parts.size();
    for (std::size_t i = 0; same && i < request.parts.size(); i++) {
        same = same_name(request.parts[i], request.to_parts[i]);
    }
    if (same) {
        // Where names keep case, a different file may already be spelled as the target: never replaced.
        if (other_spelled(from.in, request.to_parts.back(), from.name)) {
            return LUMA_E_EXISTS;
        }
        return from.in.rename(from.name, from.in, tree::name_of(request.to_parts.back()));
    }
    // The target's folders are made only for a move that goes ahead (not for one onto an existing `to`).
    Place to = resolve(request.folder, request.to_parts, false);
    if (to.status == LUMA_E_NOT_FOUND) {
        to = resolve(request.folder, request.to_parts, true);
    }
    if (to.status != LUMA_OK) {
        return to.status;
    }
    if (to.kind != Kind::Missing) {
        return LUMA_E_EXISTS;
    }
    const std::int32_t status = from.in.rename(from.name, to.in, to.name);
    if (status == LUMA_OK && request.root == Root::Exchange) {
        // It stays its writer's, under its new name.
        Kind kind = Kind::Missing;
        if (const Folder folder = Folder::root(request.folder, &kind)) {
            const std::string now = lower_path(request.to_parts);
            writer_went(request.folder, folder, lower_path(request.parts), &now);
        }
    }
    return status;
}

std::int32_t do_list(Request& request) {
    const Place place = resolve(request.folder, request.parts, false);
    if (place.status != LUMA_OK) {
        // A data folder never made lists empty; any other missing folder is NOT_FOUND.
        if (request.parts.empty() && place.status == LUMA_E_NOT_FOUND) {
            request.value = 0;
            return LUMA_OK;
        }
        return place.status;
    }
    if (place.kind != Kind::Folder) {
        return LUMA_E_NOT_FOUND;
    }
    std::size_t path_bytes = 0;
    for (const std::string& part : request.parts) {
        path_bytes += (path_bytes == 0u ? 0u : 1u) + part.size();
    }
    std::vector<std::string> lines;
    std::uint64_t bytes = 0;
    const Folder inside = request.parts.empty() ? Folder() : place.in.open(place.name, false);
    if (!request.parts.empty() && !inside) {
        return LUMA_E_DENIED;
    }
    if (const std::int32_t status = list_into(request.parts.empty() ? place.in : inside, {}, request.parts.size(), path_bytes,
                                              request.recursive, &lines, &bytes);
        status != LUMA_OK) {
        return status;
    }
    // Byte order over whole paths: a folder's line ("a/") before what it holds ("a/b"), since it is their start.
    std::sort(lines.begin(), lines.end());
    try {
        request.bytes.reserve(static_cast<std::size_t>(bytes));
        for (const std::string& line : lines) {
            request.bytes += line;
            request.bytes += '\n';
        }
    } catch (...) {
        request.bytes.clear();
        return LUMA_E_MEMORY;
    }
    request.value = request.bytes.size();
    return LUMA_OK;
}

void work(Request* request) {
    if (request->op == Op::Forget) {
        // The player's FORGET (no mod, no event): the folder goes after every request queued before.
        try {
            stdfs::path left;
            if (forget_root(request->folder, &left)) {
                const std::string path = galaxy::path_text(left);
                if (g_log != nullptr) {
                    g_log(("LumaCore fs: the data folder of " + request->id + " was a link to " + path +
                           ", which Nebula did not make: the link was removed, the folder was not touched")
                              .c_str());
                }
                galaxy::modlog::add_row(LUMA_MODLOG_CODE, LUMA_MODLOG_NOTE, request->id, 163u, path, "Mods.ForgotLink", {{"path", path}});
            }
        } catch (...) {
            // std::filesystem's paths allocate: what is left goes with the next FORGET.
        }
        measured_forget(request->folder);
        {
            const std::lock_guard<std::mutex> lock(g_measured_lock);
            g_said_made.erase(request->folder.native());
        }
        delete request;
        return;
    }
    bool skip = false;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        // A read or list nobody waits for is not done; a write, remove or move keeps its place in the order whatever
        // happened to its mod.
        skip = (request->owner == nullptr || request->cancelled) && (request->op == Op::Read || request->op == Op::List);
    }
    std::int32_t status = LUMA_E_CANCELLED;
    if (!skip) {
        try {
            switch (request->op) {
            case Op::Read:
                status = do_read(*request);
                break;
            case Op::Write:
                status = do_write(*request);
                break;
            case Op::Remove:
                status = do_remove(*request);
                break;
            case Op::Move:
                status = do_move(*request);
                break;
            case Op::List:
                status = do_list(*request);
                break;
            case Op::Forget:
                break;
            }
        } catch (...) {
            status = LUMA_E_MEMORY;  // std::filesystem's paths allocate
        }
    }
    request->status = status;
    if (status != LUMA_OK || request->held != 0u) {
        request->bytes.clear();  // a write's copy, written (or not): nothing reads it after
        request->bytes.shrink_to_fit();
        if (status != LUMA_OK) {
            request->value = 0;
        }
    }
    if (request->held != 0u) {
        const std::lock_guard<std::mutex> lock(g_lock);
        g_held -= std::min(g_held, request->held);
        if (request->owner != nullptr) {
            request->owner->held -= std::min(request->owner->held, request->held);
        }
        request->held = 0;
    }
    answer(request);
}

// ---- The functions (game thread) -----------------------------------------------------------------------------------

stdfs::path data_root() {
    const stdfs::path base = galaxy::nebula_data_directory();
    if (base.empty()) {
        return stdfs::path();
    }
    return base / "mod-data";
}

// The checks every request shares: the mod, fn and out, the permission's grant (fs.exchange is bound only when
// granted, so this holds), the limit. Null: the status in *status.
ModState* request_enter(const LumaMod* mod, const char* where, LumaEventFn fn, LumaHandle* out, std::int32_t* status) {
    *status = enter(mod, where);
    if (*status != LUMA_OK) {
        return nullptr;
    }
    // The mod's function and out through the kernel (M-029).
    if (!galaxy::mod_memory::code(mod_kernel(), mod, reinterpret_cast<const void*>(fn))) {
        *status = argument(mod, where, "fn");
        return nullptr;
    }
    if (luma_out_ready(mod_kernel(), mod, out) != LUMA_OK) {
        *status = argument(mod, where, "out");
        return nullptr;
    }
    ModState* state = state_of(mod);
    if (state == nullptr) {
        *status = LUMA_E_CANCELLED;
        return nullptr;
    }
    std::uint32_t open = 0;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        open = state->open;
    }
    if (open >= kRequestsMost) {
        report(mod, where, 104u, "32");  // Service.Limit
        *status = LUMA_E_LIMIT;
        return nullptr;
    }
    return state;
}

// A path argument's parts; LUMA_OK, or LUMA_E_ARGUMENT reported naming `name`.
std::int32_t path_argument(const LumaMod* mod, const char* where, const char* name, const char* path, bool empty_ok,
                           std::vector<std::string>* parts) {
    // The mod's path through the kernel (M-029): unreadable, null or longer than the most is a wrong path.
    std::string copy;
    if (galaxy::mod_memory::text(mod_kernel(), mod, path, kPathMost, &copy) != LUMA_OK ||
        !split_path(std::string_view(copy), empty_ok, parts)) {
        parts->clear();
        return argument(mod, where, name);
    }
    return LUMA_OK;
}

// Makes, links and queues the request; LUMA_PENDING with its handle in *out, or LUMA_E_MEMORY.
std::int32_t start(ModState& state, const LumaMod* mod, Request* request, LumaEventFn fn, void* user, LumaHandle* out) {
    request->node.event.mod = mod;
    request->node.event.deliver = deliver;
    request->node.event.drop = drop;
    request->node.request = request;
    request->handle = g_next_handle.fetch_add(1u, std::memory_order_relaxed);
    request->fn = fn;
    request->user = user;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        request->owner = &state;
        request->next = state.first;
        state.first = request;
        state.open++;
        if (request->op == Op::Write) {
            request->held = request->bytes.size();
            state.held += request->held;
            g_held += request->held;
        }
    }
    (void)luma_value_out(mod_kernel(), mod, out, request->handle);
    queue(request);
    return LUMA_PENDING;
}

stdfs::path root_folder(ModState& state, Root root) {
    switch (root) {
    case Root::Data: {
        const stdfs::path base = data_root();
        return base.empty() || !valid_id(state.id) ? stdfs::path() : base / state.id;
    }
    case Root::Package:
        // Looked up at the first package request only: a copy of the session's list for each mod at its begin would
        // cost every mod, used or not.
        if (!state.package_looked) {
            state.package_looked = true;
            const galaxy::mods::SessionMods session = galaxy::mods::session_mods();
            for (const galaxy::mods::ModInfo& info : session.started_with) {
                if (info.id == state.id) {
                    state.package = info.path;
                    break;
                }
            }
        }
        return state.package;
    case Root::Exchange:
        return exchange_folder();
    }
    return {};
}

std::int32_t ask_checked(const LumaMod* mod, const char* where, Root root, Op op, const char* path, const char* to,
                         const void* data, std::uint64_t bytes, std::uint32_t recursive, LumaEventFn fn, void* user,
                         LumaHandle* out) {
    std::int32_t status = LUMA_OK;
    ModState* state = request_enter(mod, where, fn, out, &status);
    if (state == nullptr) {
        return status;
    }
    std::unique_ptr<Request> request(new (std::nothrow) Request());
    if (request == nullptr) {
        return LUMA_E_MEMORY;
    }
    request->root = root;
    request->op = op;
    request->exchange = root == Root::Exchange;
    request->id = state->id;
    // "" is the folder itself for list and for fs's remove; the Exchange folder is the player's to empty.
    const bool empty_ok = op == Op::List || (op == Op::Remove && root == Root::Data);
    if (const std::int32_t checked = path_argument(mod, where, op == Op::Move ? "from" : "path", path, empty_ok,
                                                   &request->parts);
        checked != LUMA_OK) {
        return checked;
    }
    switch (op) {
    case Op::Read:
        request->kind = LUMA_FS_EVENT_READ;
        break;
    case Op::Write:
        if (data == nullptr && bytes > 0u) {
            return argument(mod, where, "data");
        }
        if (bytes > kFileMost) {
            char most[24];
            std::snprintf(most, sizeof(most), "%llu", static_cast<unsigned long long>(kFileMost));
            report(mod, where, 104u, most);  // Service.Limit: the file's bytes
            return LUMA_E_TOO_LARGE;
        }
        {
            const std::lock_guard<std::mutex> lock(g_lock);
            if (state->held + bytes > kHeldMost || g_held + bytes > kHeldAllMost) {
                return LUMA_E_BUSY;  // an answer (the header): the writes before it are written first (M-084)
            }
        }
        try {
            if (bytes > 0u) {  // a null data with 0 bytes is an empty file
                request->bytes.resize(static_cast<std::size_t>(bytes));
                if (mod_kernel()->copy_in(mod, request->bytes.data(), data, bytes) != LUMA_OK) {
                    return argument(mod, where, "data");
                }
            }
        } catch (...) {
            return LUMA_E_MEMORY;
        }
        request->kind = LUMA_FS_EVENT_WRITE;
        break;
    case Op::Remove:
        request->kind = LUMA_FS_EVENT_REMOVE;
        break;
    case Op::Move: {
        if (const std::int32_t checked = path_argument(mod, where, "to", to, false, &request->to_parts);
            checked != LUMA_OK) {
            return checked;
        }
        // `to` inside `from` (up to case): a folder cannot hold itself.
        bool inside = request->to_parts.size() > request->parts.size();
        for (std::size_t i = 0; inside && i < request->parts.size(); i++) {
            inside = same_name(request->parts[i], request->to_parts[i]);
        }
        if (inside) {
            return argument(mod, where, "to");
        }
        request->kind = LUMA_FS_EVENT_MOVE;
        break;
    }
    case Op::List:
        if (recursive > 1u) {
            return argument(mod, where, "recursive");
        }
        request->recursive = recursive == 1u;
        request->kind = LUMA_FS_EVENT_LIST;
        break;
    case Op::Forget:
        return LUMA_E_ARGUMENT;
    }
    try {
        request->folder = root_folder(*state, root);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
    if (request->folder.empty()) {
        return LUMA_E_ABSENT;  // no data folder on this platform, or a mod with no installed folder: an answer
    }
    return start(*state, mod, request.release(), fn, user, out);
}

// Every request function: nothing thrown reaches the mod (a path's parts and a write's copy allocate).
std::int32_t ask(const LumaMod* mod, const char* where, Root root, Op op, const char* path, const char* to,
                 const void* data, std::uint64_t bytes, std::uint32_t recursive, LumaEventFn fn, void* user,
                 LumaHandle* out) noexcept {
    try {
        return ask_checked(mod, where, root, op, path, to, data, bytes, recursive, fn, user, out);
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

// The take of a READ or LIST event's call.
std::int64_t take(const LumaMod* mod, const char* where, LumaHandle handle, std::uint32_t kind, void* buf,
                  std::uint64_t size) {
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    Request* request = g_in_call;
    if (request == nullptr || request->handle != handle || request->node.event.mod != mod || request->kind != kind ||
        request->status != LUMA_OK || request->taken) {
        report(mod, where, 102u);  // Service.Handle
        return LUMA_E_HANDLE;
    }
    if (buf == nullptr && size > 0u) {
        return argument(mod, where, "buf");
    }
    const std::uint64_t length = request->bytes.size();
    if (buf == nullptr) {
        return static_cast<std::int64_t>(length);  // the length first (D12.4); not the take
    }
    const std::uint64_t copied = std::min(length, size);
    if (copied != 0u && mod_kernel()->copy_out(mod, buf, request->bytes.data(), copied) != LUMA_OK) {
        return argument(mod, where, "buf");  // not taken: a right buf may take it still
    }
    request->taken = true;
    return static_cast<std::int64_t>(length);
}

std::int32_t cancel_request(const LumaMod* mod, LumaHandle handle, bool exchange, const char* where) {
    if (const std::int32_t status = enter(mod, where); status != LUMA_OK) {
        return status;
    }
    ModState* state = state_of(mod);
    if (state == nullptr) {
        return LUMA_E_CANCELLED;
    }
    bool found = false;
    {
        const std::lock_guard<std::mutex> lock(g_lock);
        for (Request* request = state->first; request != nullptr; request = request->next) {
            if (request->handle == handle && request->exchange == exchange && !request->cancelled) {
                // It stays linked until the worker answers and the node is delivered: then it is freed, no call.
                request->cancelled = true;
                found = true;
                if (freed_at_cancel(*request) && state->open > 0u) {
                    state->open--;
                }
                break;
            }
        }
    }
    if (!found) {
        report(mod, where, 102u);  // Service.Handle
        return LUMA_E_HANDLE;
    }
    return LUMA_OK;
}

// fs

std::int32_t fs_read(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.read", Root::Data, Op::Read, path, nullptr, nullptr, 0u, 0u, fn, user, out);
}
std::int32_t fs_read_package(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.read_package", Root::Package, Op::Read, path, nullptr, nullptr, 0u, 0u, fn, user, out);
}
std::int64_t fs_take_read(const LumaMod* mod, LumaHandle request, void* buf, std::uint64_t size) {
    return take(mod, "fs.take_read", request, LUMA_FS_EVENT_READ, buf, size);
}
std::int32_t fs_write(const LumaMod* mod, const char* path, const void* data, std::uint64_t bytes, LumaEventFn fn,
                      void* user, LumaHandle* out) {
    return ask(mod, "fs.write", Root::Data, Op::Write, path, nullptr, data, bytes, 0u, fn, user, out);
}
std::int32_t fs_remove(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.remove", Root::Data, Op::Remove, path, nullptr, nullptr, 0u, 0u, fn, user, out);
}
std::int32_t fs_move(const LumaMod* mod, const char* from, const char* to, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.move", Root::Data, Op::Move, from, to, nullptr, 0u, 0u, fn, user, out);
}
std::int32_t fs_list(const LumaMod* mod, const char* path, std::uint32_t recursive, LumaEventFn fn, void* user,
                     LumaHandle* out) {
    return ask(mod, "fs.list", Root::Data, Op::List, path, nullptr, nullptr, 0u, recursive, fn, user, out);
}
std::int32_t fs_list_package(const LumaMod* mod, const char* path, std::uint32_t recursive, LumaEventFn fn, void* user,
                             LumaHandle* out) {
    return ask(mod, "fs.list_package", Root::Package, Op::List, path, nullptr, nullptr, 0u, recursive, fn, user, out);
}
std::int64_t fs_take_list(const LumaMod* mod, LumaHandle request, char* buf, std::uint64_t size) {
    return take(mod, "fs.take_list", request, LUMA_FS_EVENT_LIST, buf, size);
}
std::int32_t fs_cancel(const LumaMod* mod, LumaHandle request) {
    return cancel_request(mod, request, false, "fs.cancel");
}

// fs.exchange

std::int32_t ex_read(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.exchange.read", Root::Exchange, Op::Read, path, nullptr, nullptr, 0u, 0u, fn, user, out);
}
std::int64_t ex_take_read(const LumaMod* mod, LumaHandle request, void* buf, std::uint64_t size) {
    return take(mod, "fs.exchange.take_read", request, LUMA_FS_EVENT_READ, buf, size);
}
std::int32_t ex_write(const LumaMod* mod, const char* path, const void* data, std::uint64_t bytes, LumaEventFn fn,
                      void* user, LumaHandle* out) {
    return ask(mod, "fs.exchange.write", Root::Exchange, Op::Write, path, nullptr, data, bytes, 0u, fn, user, out);
}
std::int32_t ex_remove(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.exchange.remove", Root::Exchange, Op::Remove, path, nullptr, nullptr, 0u, 0u, fn, user, out);
}
std::int32_t ex_move(const LumaMod* mod, const char* from, const char* to, LumaEventFn fn, void* user, LumaHandle* out) {
    return ask(mod, "fs.exchange.move", Root::Exchange, Op::Move, from, to, nullptr, 0u, 0u, fn, user, out);
}
std::int32_t ex_list(const LumaMod* mod, const char* path, std::uint32_t recursive, LumaEventFn fn, void* user,
                     LumaHandle* out) {
    return ask(mod, "fs.exchange.list", Root::Exchange, Op::List, path, nullptr, nullptr, 0u, recursive, fn, user, out);
}
std::int64_t ex_take_list(const LumaMod* mod, LumaHandle request, char* buf, std::uint64_t size) {
    return take(mod, "fs.exchange.take_list", request, LUMA_FS_EVENT_LIST, buf, size);
}
std::int32_t ex_cancel(const LumaMod* mod, LumaHandle request) {
    return cancel_request(mod, request, true, "fs.exchange.cancel");
}

// ---- The providers -------------------------------------------------------------------------------------------------

void mod_begin(void*, const LumaMod* mod) {
    if (state_of(mod) != nullptr) {
        return;  // the two providers share one record a mod
    }
    auto state = std::make_unique<ModState>();
    state->mod = mod;
    if (const LumaServiceKernel* kernel = g_kernel.load(std::memory_order_acquire)) {
        if (const char* id = kernel->mod_id(mod)) {
            state->id = id;
        }
    }
    g_mods.push_back(std::move(state));
}

// After the mod's stop: its requests are the worker's to finish (answer frees them) or the kernel's to drop; nothing is
// posted or called for the mod from here on. Its writes still land, in order.
void mod_gone(void*, const LumaMod* mod) {
    ModState* state = state_of(mod);
    if (state == nullptr) {
        return;
    }
    const std::lock_guard<std::mutex> lock(g_lock);
    while (state->first != nullptr) {
        unlink(state->first);
    }
    state->open = 0;
    state->held = 0;  // its writes still go (and leave g_held as they are written)
}

void mod_end(void*, const LumaMod* mod) {
    for (auto it = g_mods.begin(); it != g_mods.end(); ++it) {
        if ((*it)->mod == mod) {
            g_mods.erase(it);
            return;
        }
    }
}

void registered(void*, const LumaServiceKernel* kernel) {
    g_kernel.store(kernel, std::memory_order_release);
}

// Deterministic mode (luma_service_provider.h frame_start), game thread, at each frame's start: every request queued
// before it is done and its event posted before the frame's events are taken, so a request made in one frame is
// answered at the next frame's start every run, however fast the disk (the worker runs in real time, the frames as
// fast as the game makes them). One worker serves fs and fs.exchange: fs's provider alone has this.
constexpr auto kFrameWaitMost = std::chrono::seconds(10);
void frame_start(void*) {
    Worker* w = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_worker_make);
        w = g_worker;
    }
    if (w == nullptr || !w->started) {
        return;
    }
    std::unique_lock<std::mutex> lock(w->lock);
    const std::uint64_t asked = w->queued;
    if (w->progress.wait_for(lock, kFrameWaitMost, [w, asked] { return oldest_open_locked(*w) > asked; })) {
        return;
    }
    lock.unlock();
    static bool said = false;
    if (!said && g_log != nullptr) {
        said = true;
        g_log("LumaCore fs: requests made before a frame were not done after 10 s; the frame went on");
    }
}

const LumaFsService kFs = {
    {sizeof(LumaFsService), LUMA_FS_MAJOR, LUMA_FS_MINOR},
    fs_read,
    fs_read_package,
    fs_take_read,
    fs_write,
    fs_remove,
    fs_move,
    fs_list,
    fs_list_package,
    fs_take_list,
    fs_cancel,
};

const LumaFsExchangeService kExchange = {
    {sizeof(LumaFsExchangeService), LUMA_FS_EXCHANGE_MAJOR, LUMA_FS_EXCHANGE_MINOR},
    ex_read,
    ex_take_read,
    ex_write,
    ex_remove,
    ex_move,
    ex_list,
    ex_take_list,
    ex_cancel,
};

// fs reports only the registry's rows (100-104): no rows of its own.
const LumaServiceProvider kFsProvider = {
    sizeof(LumaServiceProvider), LUMA_FS_NAME, &kFs.base, nullptr, nullptr, 0u, nullptr,
    mod_begin, mod_gone, mod_end, registered, frame_start,
};
const LumaServiceProvider kExchangeProvider = {
    sizeof(LumaServiceProvider), LUMA_FS_EXCHANGE_NAME, &kExchange.base, nullptr, nullptr, 0u, nullptr,
    mod_begin, mod_gone, mod_end, registered,
    nullptr,  // fs's frame_start waits for the one worker of both
};
const LumaServiceProvider* const kProviders[] = {&kFsProvider, &kExchangeProvider};

}  // namespace

std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept {
    g_log = log;
    return kProviders;
}

std::filesystem::path data_folder(std::string_view id) {
    const stdfs::path base = data_root();
    return base.empty() || !valid_id(id) ? stdfs::path() : base / std::string(id);
}

std::filesystem::path exchange_folder() {
    const stdfs::path base = galaxy::nebula_data_directory();
    if (base.empty()) {
        return stdfs::path();
    }
    return base / "Exchange";
}

bool path_in_rule(std::string_view path, bool empty_ok) noexcept {
    try {
        std::vector<std::string> parts;
        return split_path(path, empty_ok, &parts);
    } catch (...) {
        return false;
    }
}

std::int32_t find_data_file(std::string_view id, std::string_view path, std::filesystem::path* out) {
    try {
        std::vector<std::string> parts;
        const stdfs::path folder = data_folder(id);
        if (folder.empty() || !split_path(path, false, &parts)) {
            return LUMA_E_NOT_FOUND;
        }
        const Place place = resolve(folder, parts, false);
        if (place.status != LUMA_OK) {
            return place.status;
        }
        if (place.kind != Kind::File) {
            return LUMA_E_NOT_FOUND;
        }
        *out = place.path;  // given out as a path: who opens it does so on a screen that pauses the game
        return LUMA_OK;
    } catch (...) {
        return LUMA_E_MEMORY;
    }
}

std::uint64_t data_bytes(std::string_view id) {
    try {
        const stdfs::path folder = data_folder(id);
        return folder.empty() ? 0u : folder_bytes(folder);
    } catch (...) {
        return 0u;
    }
}

bool has_data_folder(std::string_view id) {
    try {
        const stdfs::path folder = data_folder(id);
        return !folder.empty() && root_kind_of(folder) == Kind::Folder;
    } catch (...) {
        return false;
    }
}

void data_ids(std::vector<std::string>& out) {
    out.clear();
    try {
        const stdfs::path base = data_root();
        if (base.empty()) {
            return;
        }
        std::error_code error;
        for (stdfs::directory_iterator it(base, error), end; !error && it != end; it.increment(error)) {
            std::string name = galaxy::path_text(it->path().filename());
            if (valid_id(name) && root_kind_of(it->path()) == Kind::Folder) {
                out.push_back(std::move(name));
            }
        }
    } catch (...) {
        out.clear();
    }
}

void exchange_use(std::vector<ExchangeUse>& out) {
    out.clear();
    try {
        const stdfs::path folder = exchange_folder();
        if (folder.empty()) {
            return;
        }
        for (const auto& [id, bytes] : measured_use(folder, true, true).of) {
            if (bytes != 0u) {
                out.push_back({id, bytes});
            }
        }
        std::stable_sort(out.begin(), out.end(), [](const ExchangeUse& a, const ExchangeUse& b) { return a.bytes > b.bytes; });
    } catch (...) {
        out.clear();
    }
}

void forget_data(std::string_view id) {
    try {
        const stdfs::path folder = data_folder(id);
        if (folder.empty()) {
            return;
        }
        Request* request = new (std::nothrow) Request();
        if (request == nullptr) {
            return;
        }
        std::unique_ptr<Request> made(request);
        request->op = Op::Forget;
        request->folder = folder;
        request->id = std::string(id);
        Worker* w = worker();
        if (w == nullptr || !w->started) {
            return;
        }
        {
            const std::lock_guard<std::mutex> lock(w->lock);
            w->jobs.push_back(request);
            request->seq = ++w->queued;
            (void)made.release();
        }
        w->ready.notify_all();
    } catch (...) {
    }
}

std::size_t finish(unsigned stall_ms) noexcept {
    try {
        Worker* w = nullptr;
        {
            const std::lock_guard<std::mutex> lock(g_worker_make);
            w = g_worker;
        }
        if (w == nullptr || !w->started) {
            return 0;
        }
        std::unique_lock<std::mutex> lock(w->lock);
        const auto idle = [w] { return w->jobs.empty() && w->running.empty(); };
        while (!idle()) {
            const std::uint64_t seen = w->done;
            if (!w->progress.wait_for(lock, std::chrono::milliseconds(stall_ms), [&] { return idle() || w->done != seen; })) {
                const std::size_t left = w->jobs.size() + w->running.size();
                lock.unlock();
                if (g_log != nullptr) {
                    g_log("LumaCore fs: the disk did no request for a while at the end; the mods' requests still queued "
                          "are not done");
                }
                return left;
            }
        }
    } catch (...) {
        // A lock or a wait that failed: nothing more can be waited for.
    }
    return 0;
}

}  // namespace galaxy::luma_fs
