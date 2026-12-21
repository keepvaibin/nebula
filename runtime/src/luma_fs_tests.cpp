// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The file services (luma_fs.cpp) through their own tables, with a kernel of this test's: what FORGET does to a data folder
// that is a link (M-15), a folder of a path made a link while a mod writes through it (M-24), and what one mod may take of
// the Exchange folder (M-27). Then the folder layer under them (luma_fs_tree.h).
#include "luma_fs_tree.h"

#include "galaxy/asset_store.h"
#include "galaxy/launch_args.h"
#include "galaxy/luma_fs_service.h"
#include "galaxy/test_temp.h"

#include <luma_fs.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace tree = galaxy::luma_fs::tree;

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what.c_str());
}

void put(const fs::path& path, std::string_view text) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream(path, std::ios::binary) << text;
}

std::string get(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// A link to a folder that needs no right of its own: a junction on Windows.
bool link_folder(const fs::path& link, const fs::path& to) {
#if defined(_WIN32)
    const std::wstring line = L"mklink /J \"" + link.wstring() + L"\" \"" + to.wstring() + L"\" >nul 2>nul";
    return _wsystem(line.c_str()) == 0;
#else
    std::error_code error;
    fs::create_directory_symlink(to, link, error);
    return !error;
#endif
}

// ---- The kernel ----

struct TestMod {
    const char* id;
};
const TestMod g_one{"one-mod"}, g_two{"two-mod"};
const LumaMod* as_mod(const TestMod& mod) { return reinterpret_cast<const LumaMod*>(&mod); }

std::mutex g_posted_lock;
std::vector<LumaEventNode*> g_posted;
std::string g_reports;

const LumaServiceKernel& kernel() {
    static const LumaServiceKernel k = [] {
        LumaServiceKernel out{};
        out.size = sizeof(out);
        out.mod_id = [](const LumaMod* mod) { return reinterpret_cast<const TestMod*>(mod)->id; };
        out.mod_order = [](const LumaMod*) -> std::int32_t { return 0; };
        out.granted = [](const LumaMod*, const char*) -> std::int32_t { return 1; };
        out.mod_live = [](const LumaMod*) -> std::int32_t { return 1; };
        out.game_thread = []() -> std::int32_t { return 1; };
        out.report = [](const LumaMod* mod, const char* where, std::uint32_t code, const char* const* args, std::uint32_t count) {
            g_reports += std::string(reinterpret_cast<const TestMod*>(mod)->id) + " " + where + " " + std::to_string(code);
            for (std::uint32_t i = 0; i < count; ++i) g_reports += std::string(" ") + args[i];
            g_reports += ";";
        };
        out.post = [](LumaEventNode* node) -> std::int32_t {
            const std::lock_guard lock(g_posted_lock);
            g_posted.push_back(node);
            return LUMA_OK;
        };
        out.call = [](const LumaMod*, const char*, LumaEventFn fn, void* user, const LumaEvent* event) -> std::int32_t {
            fn(user, event);
            return LUMA_OK;
        };
        out.unknown_mod = [](const char*) {};
        out.copy_in = [](const LumaMod*, void* dest, const void* source, std::uint64_t size) -> std::int32_t {
            std::memcpy(dest, source, static_cast<std::size_t>(size));
            return LUMA_OK;
        };
        out.copy_out = out.copy_in;
        out.copy_text = [](const LumaMod*, const char* text, char* to, std::uint64_t cap, std::uint64_t* length) -> std::int32_t {
            const std::size_t size = std::strlen(text);
            if (size >= cap) return LUMA_E_TOO_LARGE;
            std::memcpy(to, text, size + 1u);
            if (length != nullptr) *length = size;
            return LUMA_OK;
        };
        out.mod_code = [](const LumaMod*, const void*) -> std::int32_t { return 1; };
        return out;
    }();
    return k;
}

const LumaFsService* g_fs = nullptr;
const LumaFsExchangeService* g_exchange = nullptr;
std::string g_log;

struct Answer {
    bool come = false;
    std::int32_t status = LUMA_E_ABSENT;
    std::uint64_t value = 0;
    std::string bytes;
    const LumaMod* mod = nullptr;
    std::int64_t (*take)(const LumaMod*, LumaHandle, void*, std::uint64_t) = nullptr;
};

void told(void* user, const LumaEvent* event) {
    Answer& answer = *static_cast<Answer*>(user);
    answer.come = true;
    answer.status = event->status;
    answer.value = event->value;
    if (answer.take != nullptr && event->status == LUMA_OK) {
        answer.bytes.resize(static_cast<std::size_t>(event->value));
        if (!answer.bytes.empty()) (void)answer.take(answer.mod, event->handle, answer.bytes.data(), answer.bytes.size());
    }
}

// One request, waited for: its answer.
template <class Ask>
Answer ask(const TestMod& mod, Ask make) {
    Answer answer;
    answer.mod = as_mod(mod);
    LumaHandle handle = 0;
    const std::int32_t started = make(as_mod(mod), &answer, &handle);
    if (started != LUMA_PENDING) {
        answer.status = started;
        return answer;
    }
    const auto began = std::chrono::steady_clock::now();
    while (!answer.come && std::chrono::steady_clock::now() - began < std::chrono::seconds(60)) {
        std::vector<LumaEventNode*> now;
        {
            const std::lock_guard lock(g_posted_lock);
            now.swap(g_posted);
        }
        for (LumaEventNode* node : now) node->deliver(node);
        if (now.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!answer.come) {
        std::printf("FAILED: a request was not answered in 60 s\n");
        std::exit(1);
    }
    return answer;
}

std::int32_t write(const TestMod& mod, const char* path, const std::string& bytes) {
    return ask(mod, [&](const LumaMod* m, Answer* a, LumaHandle* h) { return g_fs->write(m, path, bytes.data(), bytes.size(), told, a, h); }).status;
}
std::int32_t share(const TestMod& mod, const char* path, const std::string& bytes) {
    return ask(mod, [&](const LumaMod* m, Answer* a, LumaHandle* h) { return g_exchange->write(m, path, bytes.data(), bytes.size(), told, a, h); }).status;
}
Answer read(const TestMod& mod, const char* path) {
    return ask(mod, [&](const LumaMod* m, Answer* a, LumaHandle* h) {
        a->take = g_fs->take_read;
        return g_fs->read(m, path, told, a, h);
    });
}
std::string list(const TestMod& mod) {
    return ask(mod, [&](const LumaMod* m, Answer* a, LumaHandle* h) {
               a->take = [](const LumaMod* from, LumaHandle request, void* to, std::uint64_t size) {
                   return g_fs->take_list(from, request, static_cast<char*>(to), size);
               };
               return g_fs->list(m, "", 1u, told, a, h);
           }).bytes;
}

// ---- The cases ----

void requests(const fs::path& data) {
    check(write(g_one, "Runs/best.bin", "first") == LUMA_OK && get(data / "mod-data/one-mod/Runs/best.bin") == "first", "a write makes its folders");
    check(write(g_one, "runs/BEST.bin", "second") == LUMA_OK && list(g_one) == "Runs/\nRuns/best.bin\n", "another case is the same file, its name kept");
    check(read(g_one, "RUNS/best.BIN").bytes == "second", "and read");
    check(read(g_one, "Runs/none.bin").status == LUMA_E_NOT_FOUND && read(g_one, "none/a").status == LUMA_E_NOT_FOUND, "what is not there");
    check(read(g_one, "Runs").status == LUMA_E_NOT_FOUND && write(g_one, "Runs", "x") == LUMA_E_EXISTS && write(g_one, "Runs/best.bin/x", "x") == LUMA_E_NOT_FOUND,
          "a folder is no file, a file no folder");
    check(write(g_one, "empty.bin", "") == LUMA_OK && read(g_one, "empty.bin").status == LUMA_OK, "a file of no bytes");
    const auto move = [](const char* from, const char* to) {
        return ask(g_one, [&](const LumaMod* m, Answer* a, LumaHandle* h) { return g_fs->move(m, from, to, told, a, h); }).status;
    };
    check(move("Runs/best.bin", "runs/Best.bin") == LUMA_OK && list(g_one).find("Runs/Best.bin\n") != std::string::npos, "a move that changes only the case");
    check(move("Runs/Best.bin", "empty.bin") == LUMA_E_EXISTS && move("Runs/none", "x") == LUMA_E_NOT_FOUND, "a move never replaces a file");
    check(move("Runs", "deep/er/Old runs") == LUMA_OK && read(g_one, "deep/er/Old runs/Best.bin").bytes == "second", "a folder moved with what it holds");
    check(list(g_one) == "deep/\ndeep/er/\ndeep/er/Old runs/\ndeep/er/Old runs/Best.bin\nempty.bin\n", "the list: " + list(g_one));
    check(galaxy::luma_fs::data_bytes("one-mod") == 6u, "the folder's bytes, Nebula's own file not counted");
    const auto remove = [](const char* path) {
        return ask(g_one, [&](const LumaMod* m, Answer* a, LumaHandle* h) { return g_fs->remove(m, path, told, a, h); });
    };
    const Answer gone = remove("deep");
    check(gone.status == LUMA_OK && gone.value == 1u && remove("deep").status == LUMA_E_NOT_FOUND, "a folder removed with its one file");
    check(write(g_one, "again.bin", "x") == LUMA_OK && remove("").value == 2u && list(g_one).empty(), "everything removed, the folder stays");
    check(write(g_one, "big.bin", std::string(3u << 20u, 'b')) == LUMA_OK && read(g_one, "big.bin").bytes == std::string(3u << 20u, 'b'), "3 MiB there and back");
    fs::create_directories(data / "mod-data" / "two-mod");
    std::ofstream(data / "mod-data" / "two-mod" / "large.bin", std::ios::binary).close();
    std::error_code error;
    fs::resize_file(data / "mod-data" / "two-mod" / "large.bin", (64ull << 20u) + 1u, error);
    check(!error && read(g_two, "large.bin").status == LUMA_E_TOO_LARGE, "a file past 64 MiB is not read");
    fs::resize_file(data / "mod-data" / "two-mod" / "large.bin", 256ull << 20u, error);
    g_reports.clear();
    check(!error && write(g_two, "more.bin", "x") == LUMA_E_LIMIT && g_reports == "two-mod fs.write 104 256 MiB;", "a full data folder takes no more: " + g_reports);
    fs::remove(data / "mod-data" / "two-mod" / "large.bin", error);
    check(write(g_two, "more.bin", "x") == LUMA_OK, "and does once the player made room");
}

// FORGET, waited for.
void forget(const char* id) {
    galaxy::luma_fs::forget_data(id);
    (void)galaxy::luma_fs::finish(60000u);
}

void forget_links(const fs::path& root, const fs::path& data) {
    const fs::path folder = data / "mod-data" / "one-mod";
    // A folder of the mod's own.
    check(write(g_one, "a/b.bin", "x") == LUMA_OK, "a data folder with a file");
    forget("one-mod");
    check(!fs::exists(folder) && !galaxy::luma_fs::has_data_folder("one-mod"), "FORGET deletes it");

    // A link to a folder of the player's.
    const fs::path documents = root / "Documents";
    put(documents / "letter.txt", "dear");
    put(documents / "photos" / "cat.png", "cat");
    check(link_folder(folder, documents), "the data folder made a link to a folder of the player's");
    check(write(g_one, "save.bin", "x") == LUMA_OK && get(documents / "save.bin") == "x", "the mod writes through it, as the player asked");
    check(!fs::exists(documents / ".nebula-data"), "and Nebula does not call that folder its own");
    g_log.clear();
    forget("one-mod");
    check(get(documents / "letter.txt") == "dear" && get(documents / "photos" / "cat.png") == "cat" && get(documents / "save.bin") == "x",
          "FORGET leaves every file at the other end");
    check(!fs::exists(fs::symlink_status(folder)), "the link is gone");
    check(g_log.find("Documents") != std::string::npos, "and the log says which folder was left: " + g_log);

    // A data folder the player moved to another disk, a link in its place.
    check(write(g_one, "a/b.bin", "x") == LUMA_OK && fs::exists(folder / ".nebula-data"), "a data folder says Nebula made it");
    const fs::path other_disk = root / "Other disk";
    fs::rename(folder, other_disk);
    check(link_folder(folder, other_disk) && read(g_one, "a/b.bin").bytes == "x", "moved, with a link in its place");
    g_log.clear();
    forget("one-mod");
    check(fs::exists(other_disk) && fs::is_empty(other_disk) && !fs::exists(fs::symlink_status(folder)) && g_log.empty(),
          "FORGET deletes the data there, and the link");

    // A link inside a data folder goes as itself.
    check(write(g_one, "a.bin", "x") == LUMA_OK && link_folder(folder / "shortcut", documents), "a link inside a data folder");
    check(read(g_one, "shortcut/letter.txt").status == LUMA_E_DENIED && write(g_one, "shortcut/new.txt", "x") == LUMA_E_DENIED &&
              list(g_one) == "a.bin\n",
          "no request goes through it");
    forget("one-mod");
    check(!fs::exists(folder) && get(documents / "letter.txt") == "dear", "FORGET deletes it, not what it leads to");

    // A folder from before Nebula said so: its own by its place, and it says so from its next write.
    put(folder / "old.bin", "x");
    check(write(g_one, "new.bin", "x") == LUMA_OK && fs::exists(folder / ".nebula-data"), "an older data folder says so after a write");
    forget("one-mod");
    check(!fs::exists(folder), "and is deleted");
}

// A folder of the path is a folder when looked at and a link when written through: nothing may land at the link's other end.
void link_swapped(const fs::path& root, const fs::path& data) {
    const fs::path outside = root / "Outside";
    fs::create_directories(outside);
    const fs::path inside = data / "mod-data" / "two-mod" / "swap";
    const fs::path real = data / "mod-data" / "two-mod" / "real";
    const fs::path link = root / "link";
    check(write(g_two, "swap/first.bin", "x") == LUMA_OK && link_folder(link, outside), "a folder and a link to change places");
    std::atomic<bool> end{false};
    std::atomic<unsigned> swaps{0};
    // Each step until it is done: a folder the service holds open at that moment does not move on Windows, and where the
    // folder is away for a moment a write makes one, which is put aside.
    unsigned aside = 0;
    const auto move = [&](const fs::path& from, const fs::path& to) {
        std::error_code error;
        for (fs::rename(from, to, error); error && !end.load(); fs::rename(from, to, error)) {
            std::error_code there;
            if (to == inside) fs::rename(inside, root / ("aside " + std::to_string(++aside)), there);
        }
    };
    std::thread changing([&] {
        while (!end.load()) {
            move(inside, real);
            move(link, inside);
            swaps.fetch_add(1u);
            std::this_thread::yield();
            move(inside, link);
            move(real, inside);
        }
    });
    unsigned written = 0, other = 0;
    // At least 4 s, and on until both sides have had enough turns: a busy computer needs longer for them.
    const auto began = std::chrono::steady_clock::now();
    const auto past = [&](std::chrono::seconds time) { return std::chrono::steady_clock::now() - began >= time; };
    for (unsigned i = 0; !past(std::chrono::seconds(4)) || ((swaps.load() <= 20u || written <= 20u) && !past(std::chrono::seconds(90))); ++i) {
        const std::string name = "swap/" + std::to_string(i) + ".bin";
        (write(g_two, name.c_str(), "x") == LUMA_OK ? written : other) += 1u;
        // A folder moves only while the service holds nothing open in it: every second write leaves the swaps that moment.
        if (i % 2u == 1u) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    end = true;
    changing.join();
    check(swaps.load() > 20u && written > 20u, std::to_string(swaps.load()) + " swaps, " + std::to_string(written) + " writes done, " + std::to_string(other) + " refused");
    check(fs::is_empty(outside), "not one landed outside the mod's folder");
}

void exchange(const fs::path& data) {
    const fs::path folder = data / "Exchange";
    const std::string part(64u << 20u, 'e');
    put(folder / "Player.bin", std::string(1000u, 'p'));
    bool ok = true;
    for (const char* name : {"one/1.bin", "one/2.bin", "one/3.bin"}) ok = ok && share(g_one, name, part) == LUMA_OK;
    ok = ok && share(g_one, "One/4.bin", part.substr(1u)) == LUMA_OK;
    check(ok, "a mod's files up to its share");
    g_reports.clear();
    check(share(g_one, "one/5.bin", "xy") == LUMA_E_LIMIT && g_reports == "one-mod fs.exchange.write 104 256 MiB;", "two bytes more than its share are not taken: " + g_reports);
    check(share(g_one, "one/5.bin", "x") == LUMA_OK, "the share's last byte is");
    check(share(g_two, "two.bin", "xy") == LUMA_OK, "another mod still writes");
    check(share(g_one, "one/1.bin", part) == LUMA_OK, "a file written over counts once");
    std::vector<galaxy::luma_fs::ExchangeUse> use;
    galaxy::luma_fs::exchange_use(use);
    check(use.size() == 2u && use[0].id == "one-mod" && use[0].bytes == 256ull << 20u && use[1].id == "two-mod" && use[1].bytes == 2u, "each mod's part is told");

    // Moving it does not give it away; taking over another's file does.
    const auto move = [](const TestMod& mod, const char* from, const char* to) {
        return ask(mod, [&](const LumaMod* m, Answer* a, LumaHandle* h) { return g_exchange->move(m, from, to, told, a, h); }).status;
    };
    check(move(g_one, "one", "Uno") == LUMA_OK && share(g_one, "more.bin", "x") == LUMA_E_LIMIT, "a moved folder is still its writer's");
    check(share(g_two, "uno/5.bin", "x") == LUMA_OK && share(g_one, "more.bin", "x") == LUMA_OK, "a file another mod wrote over is that mod's");
    const Answer gone = ask(g_one, [&](const LumaMod* m, Answer* a, LumaHandle* h) { return g_exchange->remove(m, "Uno/2.bin", told, a, h); });
    check(gone.status == LUMA_OK && share(g_one, "again.bin", part) == LUMA_OK && share(g_one, "past.bin", "x") == LUMA_E_LIMIT, "a removed file gives its place back");
    std::error_code error;
    fs::remove(folder / "Uno" / "3.bin", error);
    check(share(g_one, "past.bin", "x") == LUMA_OK, "so does one the player deleted");
    const std::string notes = get(folder / ".nebula-writers");
    check(notes.find("uno/1.bin\tone-mod\n") != std::string::npos && notes.find("Player") == std::string::npos, "the writers are kept in the folder for the next start");
    std::string listed = ask(g_one, [&](const LumaMod* m, Answer* a, LumaHandle* h) {
                             a->take = [](const LumaMod* from, LumaHandle request, void* to, std::uint64_t size) {
                                 return g_exchange->take_list(from, request, static_cast<char*>(to), size);
                             };
                             return g_exchange->list(m, "", 0u, told, a, h);
                         }).bytes;
    check(listed == "Player.bin\nUno/\nagain.bin\nmore.bin\npast.bin\ntwo.bin\n", "no mod sees that file: " + listed);
}

// Kept by another start: read back from the folder, a half line and a path that is gone with it.
void exchange_next_start(const fs::path& data) {
    const fs::path folder = data / "Exchange";
    put(folder / "a.bin", "12345");
    put(folder / "b" / "c.bin", "123");
    put(folder / "d.bin", "1234567");
    put(folder / ".nebula-writers", "a.bin\tone-mod\nb/c.bin\ttwo-mod\nd.bin\ttwo-mod\nd.bin\t\ngone.bin\tone-mod\n../x\tnot an id\na.b");
    std::vector<galaxy::luma_fs::ExchangeUse> use;
    galaxy::luma_fs::exchange_use(use);
    check(use.size() == 2u && use[0].id == "one-mod" && use[0].bytes == 5u && use[1].id == "two-mod" && use[1].bytes == 3u, "the last start's writers are read");
    check(share(g_two, "e.bin", "12") == LUMA_OK && get(folder / ".nebula-writers").ends_with("a.b\ne.bin\ttwo-mod\n"), "a new line starts after a half one");
}

void layer(const fs::path& root) {
    const fs::path at = root / "layer";
    const fs::path outside = root / "layer outside";
    put(at / "real" / "kept.txt", "kept");
    put(outside / "secret.txt", "secret");
    tree::Kind kind = tree::Kind::Missing;
    const tree::Folder folder = tree::Folder::root(at, &kind);
    check(folder && kind == tree::Kind::Folder, "a folder opened");
    (void)tree::Folder::root(at / "none", &kind);
    check(kind == tree::Kind::Missing, "one that is not there");
    (void)tree::Folder::root(at / "real" / "kept.txt", &kind);
    check(kind == tree::Kind::File, "a file is none");

    const auto name = [](const char* text) { return tree::name_of(text); };
    // Looked at as a folder, a link by the time it is opened.
    check(folder.kind(name("real")) == tree::Kind::Folder, "a folder in it");
    const tree::Folder held = folder.open(name("real"), false);
    fs::rename(at / "real", at / "moved");
    check(link_folder(at / "real", outside), "a link in its place");
    check(folder.kind(name("real")) == tree::Kind::Other && !folder.open(name("real"), false) && !folder.open(name("real"), true), "the link is not opened");
    check(held.write(name("new.txt"), "new") && get(at / "moved" / "new.txt") == "new" && !fs::exists(outside / "new.txt"), "the folder held open is the folder, wherever it is now");
    std::string text;
    check(held.read(name("kept.txt"), 100u, &text) == LUMA_OK && text == "kept" && held.read(name("kept.txt"), 3u, &text) == LUMA_E_TOO_LARGE, "read through it");
    check(folder.read(name("real"), 100u, &text) == LUMA_E_DENIED, "a link is not read");
    for (const char* bad : {"..", ".", "", "a/b", "moved/new.txt",
#if defined(_WIN32)
                            "..\\x", "moved\\new.txt",
#endif
                            "/"}) {
        check(folder.kind(name(bad)) == tree::Kind::Missing && !folder.open(name(bad), true) && !folder.write(name(bad), "x") && !folder.append(name(bad), "x"),
              std::string("a name that is a path is none: \"") + bad + "\"");
    }
#if defined(_WIN32)
    check(!folder.write(name("moved:stream"), "x"), "nor a stream of a file");
    // A read-only file: not written over, and removed (as before).
    put(at / "fixed.txt", "fixed");
    SetFileAttributesW((at / "fixed.txt").c_str(), FILE_ATTRIBUTE_READONLY);
    check(!folder.write(name("fixed.txt"), "x") && get(at / "fixed.txt") == "fixed", "a file the player made read-only is not written over");
    check(folder.remove(name("fixed.txt")) && !fs::exists(at / "fixed.txt"), "and is removed when asked");
    // Deep folders, past the length a plain path may have.
    fs::path deep = at;
    for (int i = 0; i < 8; ++i) deep /= std::string(60u, static_cast<char>('a' + i));
    std::error_code error;
    fs::create_directories(L"\\\\?\\" + deep.wstring(), error);
    if (!error) {
        const tree::Folder deepest = tree::Folder::root(deep, &kind);
        check(deepest && deepest.write(name("far.txt"), "far") && deepest.read(name("far.txt"), 10u, &text) == LUMA_OK && text == "far", "a path past 260 characters");
        std::uint64_t files = 0;
        const tree::Folder first = folder.open(name(std::string(60u, 'a').c_str()), false);
        check(first && tree::empty(first, &files) && files == 1u, "and emptied");
    }
#endif
    check(folder.append(name("notes"), "a\n") && folder.append(name("notes"), "b\n") && get(at / "notes") == "a\nb\n", "lines added to a file");
    check(folder.rename(name("notes"), held, name("kept.txt")) == LUMA_E_EXISTS && folder.rename(name("notes"), held, name("notes.txt")) == LUMA_OK &&
              get(at / "moved" / "notes.txt") == "a\nb\n",
          "renamed into another folder, never over a file");
    std::vector<tree::Entry> entries;
    check(held.entries(&entries) && entries.size() == 3u && held.entries(&entries) && entries.size() == 3u, "its entries, as often as asked");
    std::uint64_t files = 0;
    check(tree::empty(folder, &files) && fs::is_empty(at) && get(outside / "secret.txt") == "secret", "everything removed, the link as itself");
}

}  // namespace

int main() {
    const fs::path root = galaxy::test_temp_path("nebula_luma_fs");
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root);
    for (const LumaServiceProvider* provider : galaxy::luma_fs::providers([](const char* text) { g_log += text; })) {
        provider->registered(provider->user, &kernel());
        provider->mod_begin(provider->user, as_mod(g_one));
        provider->mod_begin(provider->user, as_mod(g_two));
        if (std::string_view(provider->name) == LUMA_FS_NAME) g_fs = reinterpret_cast<const LumaFsService*>(provider->table);
        if (std::string_view(provider->name) == LUMA_FS_EXCHANGE_NAME) g_exchange = reinterpret_cast<const LumaFsExchangeService*>(provider->table);
    }
    const auto use = [&](const char* name) {
        galaxy::g_launch_args.data = root / name;
        return galaxy::g_launch_args.data;
    };
    layer(root);
    requests(use("requests"));
    forget_links(root, use("forget"));
    link_swapped(root, use("swap"));
    exchange(use("exchange"));
    exchange_next_start(use("next"));
    (void)galaxy::luma_fs::finish(60000u);
    fs::remove_all(root, error);
    std::printf("%s: %d checks, %d failed\n", g_failures == 0 ? "PASS" : "FAILED", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
