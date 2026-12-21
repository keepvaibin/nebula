// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod's reload while the game runs, through the host's own loader (mod_plugins.cpp): real libraries in a real mods folder,
// and a stand-in for the game module that only counts what it is given. Code the player did not allow never runs (M-1), a
// cook the game gave up puts nothing in place (M-8), no copy means no start (M-20), and every request gets an answer (M-23).
#include "galaxy/asset_store.h"
#include "galaxy/mod_consent.h"
#include "galaxy/mod_log.h"
#include "galaxy/mod_plugins.h"
#include "galaxy/mod_reload_rules.h"
#include "galaxy/mod_worker.h"
#include "galaxy/mods.h"
#include "galaxy/test_temp.h"
#include "galaxy/test_wait.h"

#include <luma_host.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#else
#include <unistd.h>
#endif

namespace galaxy::mods::detail {
void set_reload_check_for_tests(galaxy::modlog::ImportCheck (*check)(const std::filesystem::path&, const std::vector<galaxy::modlog::StartPackage>&),
                                std::chrono::milliseconds cook_limit, std::chrono::milliseconds check_limit);
}

namespace {

namespace fs = std::filesystem;
namespace mods = galaxy::mods;
using galaxy::modlog::ImportCheck;

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what.c_str());
    std::fflush(stdout);
}

void write(const fs::path& path, std::string_view text) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// ---- The stand-in for the game module ----

struct Running {
    std::string id;
    void* library;
    LumaCloseLibrary close;
};
std::vector<Running> g_running;
std::vector<Running> g_begun;
std::vector<std::string> g_take_out;
LumaTakenOut g_taken_out = nullptr;
int g_loads = 0;  // luma_load_mod calls: a reload's loads

std::int32_t begin_mod(const LumaModInfo*, const char* id, const char*, std::int32_t, void* library, LumaCloseLibrary close, const char* const*,
                       std::uint32_t, LumaRefusal*) {
    g_begun.push_back({id, library, close});
    return 1;
}
const char* mod_layers(const LumaModInfo*, std::uint64_t* bytes) {
    *bytes = 0;
    return nullptr;
}
std::int32_t start_begun(const LumaModInfo*, LumaRefusal*) {
    g_running.push_back(g_begun.front());  // the host starts them in the order it began them
    g_begun.erase(g_begun.begin());
    return 1;
}
void drop_begun(const LumaModInfo*) {}
std::int32_t load_mod(const LumaModInfo*, const char* id, const char*, std::int32_t, void* library, LumaCloseLibrary close, const char* const*,
                      std::uint32_t, LumaRefusal*) {
    ++g_loads;
    g_running.push_back({id, library, close});
    return 1;
}
std::int32_t take_out_request(const char* id) {
    g_take_out.emplace_back(id);
    return 1;
}
void set_taken_out(LumaTakenOut told) {
    g_taken_out = told;
}
std::int32_t mod_gone(const char* id) {
    return std::none_of(g_running.begin(), g_running.end(), [id](const Running& r) { return r.id == id; }) ? 1 : 0;
}

void* find_symbol(const char* name) {
    const std::string_view wanted(name);
    if (wanted == "luma_begin_mod") return reinterpret_cast<void*>(&begin_mod);
    if (wanted == "luma_mod_layers") return reinterpret_cast<void*>(&mod_layers);
    if (wanted == "luma_start_begun") return reinterpret_cast<void*>(&start_begun);
    if (wanted == "luma_drop_begun") return reinterpret_cast<void*>(&drop_begun);
    if (wanted == "luma_load_mod") return reinterpret_cast<void*>(&load_mod);
    if (wanted == "luma_take_out_request") return reinterpret_cast<void*>(&take_out_request);
    if (wanted == "luma_set_taken_out") return reinterpret_cast<void*>(&set_taken_out);
    if (wanted == "luma_mod_gone") return reinterpret_cast<void*>(&mod_gone);
    return nullptr;
}

bool runs(std::string_view id) {
    return std::any_of(g_running.begin(), g_running.end(), [id](const Running& r) { return r.id == id; });
}

// One frame: the mods asked out go, then the host's step.
void frame() {
    for (const std::string& id : std::exchange(g_take_out, {})) {
        for (auto it = g_running.begin(); it != g_running.end(); ++it) {
            if (it->id != id) continue;
            const Running gone = *it;
            g_running.erase(it);
            if (g_taken_out != nullptr) g_taken_out(id.c_str());
            gone.close(gone.library);
            break;
        }
    }
    mods::dev_frame();
}

// Frames until `done`, at most the tests' deadline.
template <class Done>
bool frames_until(const Done& done) {
    const auto until = std::chrono::steady_clock::now() + galaxy::kTestWaitDeadline;
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// ---- The validator's stand-in: what it answers, and how often it was asked ----

enum class Says { Ok, CodeError, OtherError, CouldNot, CodeChangesMeanwhile };
std::atomic<Says> g_says{Says::Ok};
std::atomic<int> g_asked{0};
std::atomic<bool> g_mark_seen{false};
fs::path g_mods;
fs::path library_of(const std::string& id) {
    return g_mods / id / fs::path(galaxy::luma::code_entry(galaxy::luma::plugin_target()));
}

void change_code(const std::string& id) {
    std::ofstream(library_of(id), std::ios::binary | std::ios::app) << 'x';  // after the library's own end: it still loads
}

ImportCheck checker(const fs::path& folder, const std::vector<galaxy::modlog::StartPackage>& others) {
    g_asked.fetch_add(1);
    ImportCheck out;
    out.ran = true;
    std::error_code error;
    for (auto it = fs::directory_iterator(mods::reload_folder(), error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with("maker.") && name.ends_with(".taken")) g_mark_seen = true;
    }
    if (folder != g_mods / "maker" || others.size() != 1u || others[0].id != "player") {
        out.ran = false;
        out.findings.push_back({0u, true, {}, "the test: asked about another folder", 0u, 0u});
        return out;
    }
    switch (g_says.load()) {
        case Says::Ok: break;
        case Says::CodeError:
            out.refused = true;
            out.findings.push_back({502u, true, "code/mod", "no such function", 0u, 0u});
            break;
        case Says::OtherError:
            out.refused = true;
            out.findings.push_back({305u, true, "layers/a", "a clash", 0u, 0u});
            break;
        case Says::CouldNot: out.ran = false; break;
        case Says::CodeChangesMeanwhile: change_code("maker"); break;
    }
    return out;
}

fs::path result_file(const std::string& id) {
    return mods::reload_folder() / (id + ".result");
}

// A reload asked and ended: its result's text.
std::string reload(const std::string& id, const std::string& request = {}) {
    std::error_code error;
    fs::remove(result_file(id), error);
    if (request.empty()) {
        mods::reload_later(id);
    } else {
        write(mods::reload_folder() / (id + ".part"), request);
        fs::rename(mods::reload_folder() / (id + ".part"), mods::reload_folder() / (id + ".request"), error);
    }
    if (!frames_until([&] { return fs::exists(result_file(id)); })) return "no result";
    return read(result_file(id));
}

bool says(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

int marks() {
    int count = 0;
    std::error_code error;
    for (auto it = fs::directory_iterator(mods::reload_folder(), error); !error && it != fs::directory_iterator(); it.increment(error)) {
        if (it->path().extension() == ".taken") ++count;
    }
    return count;
}

// ---- The mods' cook ----

std::mutex g_cook_mutex;
std::vector<std::string> g_cooks;          // what each cook did, in order
std::atomic<bool> g_hold{false};           // the next cook waits while this is set
std::atomic<int> g_cooks_begun{0};

mods::OverlayRecook cook(bool) {
    const int n = g_cooks_begun.fetch_add(1) + 1;
    while (g_hold.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    mods::OverlayRecook out;
    out.ok = mods::overlay_recook_turn();
    out.changed = 1;
    const std::lock_guard<std::mutex> lock(g_cook_mutex);
    g_cooks.push_back(std::to_string(n) + (out.ok ? " in place" : " left out"));
    return out;
}

std::uint64_t own_process() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

// ---- The decisions alone ----

void rules() {
    namespace r = galaxy::mods::reload_rules;
    check(r::code("a", "a", false, "") == r::Code::run, "the code the player allowed runs");
    check(r::code("a", "b", false, "b") == r::Code::changed, "other code of a player's mod does not, whatever was checked");
    check(r::code("a", "", true, "") == r::Code::unreadable, "code that cannot be read does not");
    check(r::code("a", "b", true, "") == r::Code::unchecked && r::code("a", "c", true, "b") == r::Code::unchecked,
          "a Dev Mode mod's new code not before its check, nor code other than the checked");
    check(r::code("a", "b", true, "b") == r::Code::run, "a Dev Mode mod's checked code runs");
    check(!r::code_rule(499u) && r::code_rule(500u) && r::code_rule(513u) && !r::code_rule(514u), "L500 to L513 are the rules on code");
    r::CookTurn taken;
    check(taken.take() && !taken.give_up() && !taken.given_up(), "a cook whose files go in place is not given up");
    r::CookTurn given;
    check(given.give_up() && !given.take() && given.given_up(), "a cook given up puts nothing in place");
    int both = 0;
    for (int i = 0; i < 2000; ++i) {
        r::CookTurn turn;
        bool cook_has = false;
        std::atomic<bool> go{false};
        std::thread other([&] {
            while (!go.load()) {
            }
            cook_has = turn.take();
        });
        go = true;
        const bool game_has = turn.give_up();
        other.join();
        if (cook_has == game_has) ++both;
    }
    check(both == 0, "asked at once, 2,000 times: one of the two has the turn, never both or none");

    std::vector<int> order;
    {
        galaxy::mods::Worker worker;
        std::atomic<int> left{100};
        bool posted = true;
        for (int i = 0; i < 100; ++i) {
            posted = worker.post([&, i] {
                order.push_back(i);  // one thread: no lock
                left.fetch_sub(1);
                if (i == 50) throw std::runtime_error("the test's");
            }) && posted;
        }
        check(posted, "a hundred jobs are taken");
        check(galaxy::test_wait([&] { return left.load() == 0; }), "every job ran, one that throws too");
    }
    check(order.size() == 100u && std::is_sorted(order.begin(), order.end()), "the worker runs its jobs one by one, in order");
}

}  // namespace

int main() {
    rules();
    const fs::path root = galaxy::test_temp_path("nebula_mod_reload");
    std::error_code error;
    fs::remove_all(root, error);
    g_mods = root / "mods";
    const auto place = [&](const std::string& id) {
        write(g_mods / id / "luma.json", R"({"format":"1.0","id":")" + id + R"(","name":"M","version":"1.0.0","game":{"id":"RMG"},)" +
                                             R"("code":{"platforms":[")" + std::string(galaxy::luma::plugin_target()) + R"("]}})");
        fs::create_directories(library_of(id).parent_path(), error);
        fs::copy_file(TEST_MOD_LIBRARY, library_of(id), error);
        check(!error, id + "'s library is in place");
    };
    place("player");
    place("maker");
    mods::set_dev_mods({"maker"});
    mods::set_mods_folder(g_mods, root / "mods.ini", "RMGE01");
    std::vector<mods::ModInfo> list = mods::scan_mods();
    for (mods::ModInfo& mod : list) mods::record_code_answer(mod, true);
    check(list.size() == 2u && mods::save_mod_settings(list), "both mods are allowed");
    const galaxy::assets::AssetStore store;
    const mods::ModPlan plan = mods::plan_mod_changes(store, "RMGE01", "UsEnglish", mods::scan_mods());
    check(plan.plugins.size() == 2u, "both have code to start");

    // What an earlier game left: a request it took and ended before it answered, one of a game that still runs (this one), and
    // a copy of a library.
    write(mods::reload_folder() / "maker.4294967290-2.taken", R"({"n": 8, "kind": "code"})");
    write(mods::reload_folder() / "maker.4294967290-10.taken", R"({"n": 9, "kind": "tables"})");
    write(mods::reload_folder() / ("maker." + std::to_string(own_process()) + "-999.taken"), R"({"n": 10})");
    const fs::path old_copy = g_mods / ".cooked" / "code" / "4294967290-0" / "old.bin";
    write(old_copy, "old");
    mods::detail::set_reload_check_for_tests(&checker, std::chrono::milliseconds(1000), std::chrono::milliseconds(5000));
    mods::set_overlay_recook(&cook);

    NebulaModApi api{};
    api.size = sizeof(api);
    const std::size_t started = mods::start_plugins(plan.plugins, {}, &api, &find_symbol, [](const char* line) { std::printf("  (%s)\n", line); });
    check(started == 2u && runs("player") && runs("maker"), "both start");
    const std::string left = read(result_file("maker"));
    check(says(left, "\"n\": 9,") && says(left, "\"ok\": false") && says(left, "the game ended before it answered") && says(left, "\"kind\": \"tables\""),
          "a request a game left unanswered is answered at the next start, the last of a mod's");
    check(marks() == 1, "its marks are gone, a running game's is left");
    fs::remove(mods::reload_folder() / ("maker." + std::to_string(own_process()) + "-999.taken"), error);
    check(!fs::exists(old_copy), "the copies of a game that ended are gone");

    // M-1.
    std::string said = reload("player");
    check(says(said, "\"ok\": true") && g_loads == 1 && runs("player") && g_asked == 0, "the same code is loaded again");
    change_code("player");
    said = reload("player");
    check(says(said, "\"ok\": false") && says(said, "its code changed after it was allowed"), "one byte changed: the reload is refused");
    check(g_loads == 1 && runs("player"), "what ran plays on, the changed code never ran");
    said = reload("maker", R"({"n": 1})");
    check(says(said, "\"n\": 1,") && says(said, "\"ok\": true") && g_asked == 0, "a Dev Mode mod's same code needs no check");
    change_code("maker");
    g_says = Says::CodeError;
    said = reload("maker", R"({"n": 2})");
    check(says(said, "\"ok\": false") && says(said, "L502 code/mod: no such function") && g_asked == 1 && g_loads == 2 && runs("maker"),
          "its new code with an error of L500 to L513 is refused, and what ran plays on");
    g_says = Says::CouldNot;
    said = reload("maker", R"({"n": 3})");
    check(says(said, "\"ok\": false") && says(said, "the validator could not check it") && g_loads == 2, "a check that could not finish refuses it");
    g_says = Says::CodeChangesMeanwhile;
    said = reload("maker", R"({"n": 4})");
    check(says(said, "\"ok\": false") && says(said, "its code changed while it was checked") && g_loads == 2 && runs("maker"),
          "code put in place during the check is refused");
    g_says = Says::OtherError;
    g_mark_seen = false;
    said = reload("maker", R"({"n": 5})");
    check(says(said, "\"n\": 5,") && says(said, "\"ok\": true") && g_loads == 3 && runs("maker"), "its checked code is loaded; an error elsewhere is not the code's");
    check(g_mark_seen && marks() == 0, "a request is marked as taken while it is worked on, and the mark goes with the answer");
    said = reload("maker", "not json");
    check(says(said, "\"ok\": false") && says(said, "not of its form") && marks() == 0, "a request not of its form is answered");

    // M-8, M-21.
    g_hold = true;
    said = reload("maker", R"({"n": 6, "kind": "tables"})");
    check(says(said, "\"n\": 6,") && says(said, "the mods' cook did not finish within 1 seconds"), "a cook that takes too long is given up");
    said = reload("maker", R"({"n": 7, "kind": "tables"})");
    check(says(said, "\"n\": 7,") && says(said, "an earlier cook of the mods has not ended"), "the next one does not run beside it");
    write(mods::reload_folder() / "maker.request", R"({"n": 8, "kind": "tables"})");
    fs::remove(result_file("maker"), error);
    check(frames_until([&] { return marks() == 1; }), "a third is taken");
    g_hold = false;
    check(frames_until([&] { return fs::exists(result_file("maker")); }) && says(read(result_file("maker")), "\"n\": 8,") &&
              says(read(result_file("maker")), "\"ok\": true"),
          "and is cooked once the first has ended");
    {
        const std::lock_guard<std::mutex> lock(g_cook_mutex);
        check(g_cooks == std::vector<std::string>{"1 left out", "2 in place"}, "the cook given up put nothing in place, the one never begun did not run");
    }

    // M-20: with no place for the copy, the mod does not start.
    write(root / "full" / ".cooked", "a file where the copies' folder would be");
    mods::set_mods_folder(root / "full", root / "mods.ini", "RMGE01");
    const int loads = g_loads;
    mods::reload_later("maker");
    check(frames_until([&] { return !runs("maker"); }) && frames_until([&] { return !mods::plugins_not_started().empty(); }) && g_loads == loads,
          "no copy of its library, no start");
    const std::vector<mods::NotStarted> off = mods::plugins_not_started();
    check(!off.empty() && off[0].mod_id == "maker" && off[0].sentence == "ITS CODE DID NOT START. ITS CODE CAN'T BE READ", "and its page says why");
    mods::set_mods_folder(g_mods, root / "mods.ini", "RMGE01");

    // M-23: no more than 32 wait.
    for (std::size_t i = 0; i < galaxy::mods::reload_rules::kMostWaiting; ++i) mods::reload_later("player");
    fs::remove(result_file("other"), error);
    mods::reload_later("other");
    check(says(read(result_file("other")), "32 reloads wait already"), "the 33rd reload to wait is answered at once");

    std::printf("%s: %d reload checks, %d failed\n", g_failures == 0 ? "PASS" : "FAILED", g_checks, g_failures);
    std::fflush(stdout);
    std::_Exit(g_failures == 0 ? 0 : 1);  // the reloads' worker lives as long as the game does
}
