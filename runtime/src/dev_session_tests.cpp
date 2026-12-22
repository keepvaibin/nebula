// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Official Dev Mode's session file (dev_session.h): its form, its parent, its age, its place, and the start's take.
#include "galaxy/dev_session.h"
#include "galaxy/test_temp.h"
#if defined(_WIN32)
#include "galaxy/windows_api.h"
#endif

#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
namespace ds = galaxy::dev_session;

int failed = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failed;
    }
}

constexpr const char* kNonce = "0123456789abcdef0123456789abcdef";
constexpr std::int64_t kCreated = 1796763600;  // 2026-12-08T21:00:00Z

#if defined(_WIN32)
constexpr const char* kRoot = "C:/";
#else
constexpr const char* kRoot = "/";
#endif

// A session of the form, `more` (members, each with its leading comma) after the required ones.
std::string session(std::uint64_t pid, const std::string& more = "", const std::string& created = "2026-12-08T21:00:00Z") {
    return std::string(R"({"format":1,"nonce":")") + kNonce + R"(","parent_pid":)" + std::to_string(pid) + R"(,"created":")" + created +
           "\"" + more + "}";
}

bool refused(const std::string& text) {
    std::string why;
    return !ds::parse(text, why).has_value() && !why.empty();
}

void form() {
    std::string why;
    const std::string root = kRoot;
    const std::string full = session(4242, R"(,"dev_mods":["my-mod","other"],"watch":[")" + root + R"(mods/my-mod"],"save":"main","mandatory":[")" +
                                               root + R"(kit/lumakit-dev-toolkit.luma"])");
    const std::optional<ds::Session> s = ds::parse(full, why);
    check(s.has_value(), "the session's whole form reads");
    if (s) {
        check(s->nonce == kNonce && s->parent_pid == 4242u && s->created == kCreated, "nonce, parent and time as written");
        check(s->dev_mods.size() == 2u && s->dev_mods[0] == "my-mod" && s->dev_mods[1] == "other", "dev_mods in order");
        check(s->watch.size() == 1u && s->mandatory.size() == 1u && s->mandatory[0].filename() == "lumakit-dev-toolkit.luma", "paths as written");
        check(s->saves == ds::Saves::Main, "save main");
    }
    const std::optional<ds::Session> least = ds::parse(session(7), why);
    check(least.has_value() && least->saves == ds::Saves::Isolated && least->dev_mods.empty() && least->mandatory.empty(),
          "the least session: isolated saves, no mods");
    check(ds::parse(session(7, R"(,"save":"preset:120stars")"), why).value_or(ds::Session{}).saves == ds::Saves::Preset120, "the 120-star preset");

    check(refused("[]") && refused("{") && refused(""), "not an object");
    check(refused(R"({"format":2,"nonce":"0123456789abcdef0123456789abcdef","parent_pid":1,"created":"2026-12-08T21:00:00Z"})"), "format 2");
    check(refused(R"({"format":1,"parent_pid":1,"created":"2026-12-08T21:00:00Z"})"), "no nonce");
    check(refused(R"({"format":1,"nonce":"0123456789ABCDEF0123456789ABCDEF","parent_pid":1,"created":"2026-12-08T21:00:00Z"})"), "an upper-case nonce");
    check(refused(R"({"format":1,"nonce":"0123456789abcdef","parent_pid":1,"created":"2026-12-08T21:00:00Z"})"), "a short nonce");
    check(refused(session(0)) && refused(R"({"format":1,"nonce":"0123456789abcdef0123456789abcdef","parent_pid":7.5,"created":"2026-12-08T21:00:00Z"})"),
          "parent_pid 0 or not whole");
    check(refused(session(7, R"(,"extra":1)")), "a key the form lacks");
    check(refused(session(7, R"(,"save":"main","save":"main")")), "a key twice");
    check(refused(session(7, R"(,"save":"elsewhere")")), "a save of no kind");
    check(refused(session(7, R"(,"dev_mods":["Bad Id"])")) && refused(session(7, R"(,"dev_mods":"my-mod")")), "dev_mods not ids");
    check(refused(session(7, R"(,"watch":["relative/folder"])")), "a watch path not absolute");
    check(refused(session(7, R"(,"mandatory":[")" + root + R"(kit/toolkit.zip"])")), "a mandatory file not .luma");
    check(refused(session(7, "", "2026-12-08 21:00:00")) && refused(session(7, "", "2026-02-29T00:00:00Z")), "created not a UTC time");
    std::string many = R"(,"dev_mods":[)";
    for (int i = 0; i < 65; ++i) many += (i != 0 ? ",\"m" : "\"m") + std::to_string(i) + "\"";
    check(refused(session(7, many + "]")), "more than 64 dev mods");
}

void times() {
    check(ds::utc_seconds("1970-01-01T00:00:00Z") == 0, "the epoch");
    check(ds::utc_seconds("2026-12-08T21:00:00Z") == kCreated, "the contract's example");
    check(ds::utc_seconds("2000-02-29T23:59:59Z") == 951868799, "a leap day");
    check(ds::utc_seconds("2026-12-08T21:00:00.123Z") == kCreated, "a fraction of a second");
    check(!ds::utc_seconds("2026-12-08T21:00:00+01:00") && !ds::utc_seconds("2026-13-01T00:00:00Z") &&
              !ds::utc_seconds("2026-12-08T24:00:00Z") && !ds::utc_seconds("2026-12-08T21:00:00.Z"),
          "not UTC, a thirteenth month, hour 24, an empty fraction");
}

void place_and_age() {
    const fs::path base = galaxy::test_temp_path("nebula-dev-session");
    std::error_code error;
    fs::remove_all(base, error);
    fs::create_directories(base / "allowed" / "deeper");
    fs::create_directories(base / "other");
    ds::Facts facts;
    facts.parent_pid = 4242;
    facts.parent_started = kCreated - 3600;
    facts.now = kCreated + 30;
    facts.folders = {base / "allowed"};
    const std::string text = session(4242);

    check(ds::check(base / "allowed" / "s.json", text, facts).ok, "a session in the allowed folder");
    check(ds::check(base / "allowed" / "deeper" / "s.json", text, facts).ok, "a session under it");
    check(!ds::check(base / "other" / "s.json", text, facts).ok, "a session elsewhere");
    check(!ds::check(base / "allowed" / ".." / "other" / "s.json", text, facts).ok, "a way out through ..");
    check(!ds::check(base / "allowed2" / "s.json", text, facts).ok, "a folder whose name only starts the same");
    check(!ds::check(base / "allowed" / "s.json", session(4243), facts).ok, "another start's parent");
    ds::Facts unknown = facts;
    unknown.parent_pid = 0;
    check(!ds::check(base / "allowed" / "s.json", session(0), unknown).ok, "an unknown parent matches nothing");
    // The parent's number may have been another process's when the session was written.
    ds::Facts reused = facts;
    reused.parent_started = kCreated + ds::kParentSlackSeconds + 1;
    check(!ds::check(base / "allowed" / "s.json", text, reused).ok, "a session older than the parent");
    reused.parent_started = kCreated + 1;
    check(ds::check(base / "allowed" / "s.json", text, reused).ok, "one written in the parent's first second");
    reused.parent_started = 0;
    check(!ds::check(base / "allowed" / "s.json", text, reused).ok, "a parent whose start cannot be read");
    ds::Facts late = facts;
    late.now = kCreated + ds::kMostAgeSeconds + 1;
    check(!ds::check(base / "allowed" / "s.json", text, late).ok, "older than 120 s");
    late.now = kCreated + ds::kMostAgeSeconds;
    check(ds::check(base / "allowed" / "s.json", text, late).ok, "120 s exactly");
    ds::Facts early = facts;
    early.now = kCreated - ds::kMostAheadSeconds - 1;
    check(!ds::check(base / "allowed" / "s.json", text, early).ok, "made ahead of the clock");
    fs::remove_all(base, error);
}

void take() {
    // The start's own facts: its temporary folder is allowed; the session names this process's parent and now.
    const ds::Facts facts = ds::this_start();
    check(facts.parent_pid != 0, "this process's parent is known");
    check(facts.parent_started > facts.now - 400 * 86400 && facts.parent_started <= facts.now, "and when it started");
    check(!facts.folders.empty(), "the temporary folder is allowed");
    const fs::path base = galaxy::test_temp_path("nebula-dev-take");
    std::error_code error;
    fs::remove_all(base, error);
    fs::create_directories(base);
    const auto write = [](const fs::path& path, const std::string& text) {
        std::ofstream out(path, std::ios::binary);
        out << text;
    };
    const auto read = [](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    std::time_t now = std::time(nullptr);
    char stamp[32] = {};
    std::tm parts{};
#if defined(_WIN32)
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &parts);

    const fs::path wrong = base / "wrong.json";
    write(wrong, session(facts.parent_pid + 1, "", stamp));
    const ds::Verdict refused_one = ds::take(wrong);
    check(!refused_one.ok && !refused_one.why.empty(), "another start's session is refused");
    check(fs::exists(wrong) && !fs::exists(base / "wrong.json.ack"), "a refused session is left, with no .ack");

    const fs::path large = base / "large.json";
    write(large, std::string(ds::kMostBytes + 1, ' '));
    check(!ds::take(large).ok, "a file over 64 KiB is refused");
    check(!ds::take(base / "absent.json").ok, "an absent file is refused");

    const fs::path exact = base / "exact.json";
    const std::string mine = session(facts.parent_pid, "", stamp);
    write(exact, mine + std::string(ds::kMostBytes - mine.size(), ' '));
    std::string why;
    check(ds::read_own(exact, why).value_or("").size() == ds::kMostBytes && why.empty(), "64 KiB exactly is read whole");
    write(large, mine + std::string(ds::kMostBytes + 1 - mine.size(), ' '));
    check(!ds::read_own(large, why) && why == "it is larger than 64 KiB", "one byte more is not");
    check(!ds::read_own(base, why) && why.find("a folder") != std::string::npos, "a folder is no session");
#if !defined(_WIN32)
    const fs::path shared = base / "shared.json";
    write(shared, mine);
    fs::permissions(shared, fs::perms::others_write, fs::perm_options::add);
    check(!ds::take(shared).ok && !ds::read_own(shared, why) && why == "other users can write to it", "a file others can write to is refused");
    check(fs::exists(shared) && !fs::exists(base / "shared.json.ack"), "and left, with no .ack");
    fs::permissions(shared, fs::perms::owner_read | fs::perms::owner_write);
    const fs::path linked = base / "linked.json";
    fs::create_symlink(shared, linked);
    check(!ds::take(linked).ok && !ds::read_own(linked, why) && why.find("a link") != std::string::npos, "a link to this user's own session is refused");
    if (geteuid() != 0) {
        check(!ds::read_own("/etc/passwd", why) && why == "it is another user's file", "another user's file is refused");
    }
#endif

    const fs::path good = base / "good.json";
    write(good, session(facts.parent_pid, R"(,"dev_mods":["my-mod"])", stamp));
    const ds::Verdict taken = ds::take(good);
    check(taken.ok, "this start's session is taken");
    check(read(base / "good.json.ack") == kNonce, "its .ack holds the nonce");
    check(!fs::exists(good), "the session file is removed");
    check(taken.session.dev_mods.size() == 1u && taken.session.dev_mods[0] == "my-mod", "the session's mods");

    // Handed on to a start-again (MODQA-041): the same session, made now for the new start's parent, which that start
    // takes as this one took LumaLink's. Here this process takes it, so its parent is the new start's.
    ds::Session given = taken.session;
    given.watch = {fs::path(std::string(kRoot) + "work/a \"quoted\" folder")};
    given.mandatory = {fs::path(std::string(kRoot) + "kits/dev-toolkit.luma")};
    given.saves = ds::Saves::Main;
    given.created = kCreated;  // long past: the hand-on is made now
    const fs::path handed = ds::hand_on(given, facts.parent_pid);
    check(!handed.empty() && fs::exists(handed), "the session is handed on in a file");
    const ds::Verdict again = ds::take(handed);
    check(again.ok, "the start that takes over takes the session handed on");
    if (!again.ok) std::fprintf(stderr, "  why: %s\n", again.why.c_str());
    check(again.session.nonce == kNonce && again.session.dev_mods == given.dev_mods && again.session.watch == given.watch &&
              again.session.mandatory == given.mandatory && again.session.saves == ds::Saves::Main,
          "the session handed on is the one taken");
    check(!fs::exists(handed), "the file handed on is removed when taken");
    fs::path handed_ack = handed;
    handed_ack += ".ack";
    fs::remove(handed_ack, error);
    // Handed on for another parent: the new start refuses it, as it would LumaLink's.
    const fs::path stray = ds::hand_on(given, facts.parent_pid + 1);
    check(!stray.empty() && !ds::take(stray).ok, "a session handed on for another parent is refused");
    fs::remove(stray, error);
    fs::remove_all(base, error);
}

void saves() {
    check(ds::saves_folder(ds::Saves::Isolated) == "dev" && ds::saves_folder(ds::Saves::Main).empty() &&
              ds::saves_folder(ds::Saves::Preset120) == "dev-preset-120stars",
          "the saves' folders");
    check(ds::saves_named("isolated") == ds::Saves::Isolated && !ds::saves_named("Isolated") && !ds::saves_named(""), "save names");
}

void reload_requests() {
    std::string why;
    const auto request = [&why](const char* text) { return ds::parse_reload_request(text, why); };
    const std::optional<ds::ReloadRequest> old = request(R"({"n": 7})");
    check(old && old->n == "7" && old->kind == ds::ReloadKind::Code && old->paths.empty(), "1.0's {\"n\": 7}: a code reload");
    const std::optional<ds::ReloadRequest> textures =
        request(R"({"n": 2, "kind": "textures", "paths": ["layers/base/textures/a.png", "layers/base/textures/b.png"]})");
    check(textures && textures->n == "2" && textures->kind == ds::ReloadKind::Textures && textures->paths.size() == 2u &&
              textures->paths[1] == "layers/base/textures/b.png",
          "a textures request with its paths");
    const std::optional<ds::ReloadRequest> bare = request(R"({"kind": "manifest", "later": true})");
    check(bare && bare->n == "null" && bare->kind == ds::ReloadKind::Manifest, "no n: null; a key it does not know left alone");
    check(!request("[]") && !request("") && !request("{\"n\": 7"), "not an object: refused");
    check(!request(R"({"n": 1.5})") && !request(R"({"n": "7"})"), "n not an integer: refused");
    check(!request(R"({"kind": "sounds"})") && !request(R"({"kind": "Code"})") && !request(R"({"kind": 1})"), "an unknown kind: refused");
    check(!request(R"({"paths": "layers/a.png"})"), "paths not a list: refused");
    check(!request(R"({"paths": ["../luma.json"]})") && !request(R"({"paths": ["layers//a.png"]})") &&
              !request(R"({"paths": ["/etc/passwd"]})") && !request(R"({"paths": ["C:/x.png"]})") &&
              !request(R"({"paths": ["layers\\a.png"]})") && !request(R"({"paths": ["layers/./a.png"]})") &&
              !request(R"({"paths": [""]})"),
          "a path that is absolute, climbs out or is not of the form: refused");
    check(ds::reload_kind_name(ds::ReloadKind::Shaders) == "shaders" && ds::reload_kind_named("tables") == ds::ReloadKind::Tables &&
              !ds::reload_kind_named("table"),
          "kind names");
    check(ds::reload_kind_served(ds::ReloadKind::Code) && ds::reload_kind_served(ds::ReloadKind::Textures) &&
              ds::reload_kind_served(ds::ReloadKind::Tables) && ds::reload_kind_served(ds::ReloadKind::Messages) &&
              ds::reload_kind_served(ds::ReloadKind::Manifest) && ds::reload_kind_served(ds::ReloadKind::Shaders),
          "every kind of reload is served");
}

}  // namespace

// The dev toolkit's own project played (MODQA-062): a mandatory mod of an id in development gives way to it; another
// mandatory mod, or no session's mods, keeps it.
void played_in_place() {
    ds::Session session;
    session.dev_mods = {"my-mod", "lumakit-dev-toolkit"};
    check(ds::mandatory_played_in_place(session, "lumakit-dev-toolkit"), "the toolkit's own project plays in its place");
    check(!ds::mandatory_played_in_place(session, "lumakit"), "another mandatory mod is loaded");
    check(!ds::mandatory_played_in_place(session, "lumakit-dev"), "an id is matched whole");
    check(!ds::mandatory_played_in_place(ds::Session{}, "lumakit-dev-toolkit"), "no mods in development: it is loaded");
}

// With one argument it is the taker LumaLink's handshake test starts (dev.rs the_games_own_reader_takes_the_session,
// LUMALINK_SESSION_TAKER, the gate's lumalink check): the game start's own step on that file, exit 0 when taken.
#if defined(_WIN32)
// Starts `program` with `arguments` and waits for it. False: it did not start or did not end with 0.
bool ran(const fs::path& program, const std::wstring& arguments) {
    std::wstring command = L"\"" + program.wstring() + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return false;
    DWORD code = 1;
    const bool waited = WaitForSingleObject(process.hProcess, 30000) == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &code) != FALSE;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return waited && code == 0;
}

// The AVX2 program runs its x86-64-v2 build in its place on an older CPU: that build's start is the one above both.
void started_in_place() {
    const fs::path base = galaxy::test_temp_path("nebula-dev-baseline");
    std::error_code error;
    fs::remove_all(base, error);
    fs::create_directories(base);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path program = base / "t.exe", baseline = base / "t-x86-64-v2.exe", other = base / "u-x86-64-v2.exe", said = base / "parent.txt";
    for (const fs::path& copy : {program, baseline, other}) fs::copy_file(self, copy, error);
    const auto parent_said = [&said] {
        std::ifstream in(said);
        std::uint64_t parent = 0;
        in >> parent;
        return parent;
    };
    const std::wstring out = L"\"" + said.wstring() + L"\"";
    check(ran(program, L"--run \"" + baseline.wstring() + L"\" " + out) && parent_said() == GetCurrentProcessId(),
          "the x86-64-v2 build started by its program: the start is that program's");
    fs::remove(said, error);
    check(ran(program, L"--run \"" + other.wstring() + L"\" " + out) && parent_said() != GetCurrentProcessId() && parent_said() != 0,
          "another program's x86-64-v2 build: its parent stays its parent");
    fs::remove_all(base, error);
}
#endif

int main(int argc, char** argv) {
#if defined(_WIN32)
    // The copies started_in_place runs: one says its start's parent, one starts another and waits.
    if (argc == 3 && std::string(argv[1]) == "--say-parent") {
        std::ofstream(argv[2]) << ds::this_start().parent_pid;
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--run") {
        return ran(argv[2], L"--say-parent \"" + fs::path(argv[3]).wstring() + L"\"") ? 0 : 1;
    }
#endif
    if (argc == 2) {
        const ds::Verdict verdict = ds::take(argv[1]);
        if (!verdict.ok) {
            std::fprintf(stderr, "dev session not taken: %s\n", verdict.why.c_str());
        }
        return verdict.ok ? 0 : 1;
    }
    form();
    times();
    place_and_age();
    take();
    saves();
    reload_requests();
    played_in_place();
#if defined(_WIN32)
    started_in_place();
#endif
    if (failed != 0) {
        std::fprintf(stderr, "%d dev session check(s) failed\n", failed);
        return 1;
    }
    std::puts("dev session tests passed");
    return 0;
}
