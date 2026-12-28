// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Windows Setup's engine on throwaway folders: what it installs, updates, restores and removes, and that a file of the player's is never
// among it (D-02); that a version is only put back with the packed game it opens (D-03); and that a switch ended half way is mended.
//
// Built once for each of three packages (CMakeLists.txt): 2.0.0 and 2.0.1 read store 40, 2.1.0 store 64. The first runs the cases and
// starts the others, as a player runs one Setup after another. %LOCALAPPDATA% names a folder of the test's, so the engine leaves the
// shortcuts and the registry alone; each program refuses to run otherwise.
#include "../../runtime/src/test_file_server.h"

#include "build_info.h"
#include "ownership.h"
#include "setup_engine.h"
#include "ui_fit.h"

#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

using namespace nebula;
using namespace nebula::setup;
namespace fs = std::filesystem;

namespace {

int failures = 0;
const char* at = "";
void expect(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("FAILED: %s: %s\n", at, what.c_str());
    ++failures;
}

class Quiet : public Progress {
public:
    void Report(double, const wstring&, double) override {}
    void Log(const wstring& line) override { log += Narrow(line) + "\n"; }
    bool AskToClose(const wstring&) override { return false; }
    std::string log;
};

bool g_denoiser = false;    // the next installs' box "Download the ray tracing denoiser"
std::string g_log;          // the last install's log

// install ROOT [GAME], install-older ROOT [GAME] (the player's yes), check ROOT [GAME], rollback ROOT, uninstall ROOT: 0 done, 1 refused (the reason is printed).
int Act(const wstring& command, const wstring& root, const wstring& game) {
    const InstallLayout layout(root);
    Quiet progress;
    try {
        if (command == L"install" || command == L"install-older") {
            CancelToken cancel;
            InstallRequest request;
            const auto current = InstalledInfo::Read(layout);
            request.InstallRoot = root;
            request.Older = command == L"install-older";
            request.Denoiser = g_denoiser;
            request.Mode = ForPackage(current ? std::optional<wstring>(current->Version) : std::nullopt, build::kVersion);
            if (!game.empty()) request.GameInput = game;
            InstallEngine engine(request, progress, cancel);
            engine.Run();
            g_log = progress.log;
        } else if (command == L"check") {
            const bool packs = InstallEngine::PacksTheGame(layout, game.empty() ? std::nullopt : std::optional<wstring>(game));
            const auto problems = InstallEngine::CheckRequirements(root, packs);
            if (!problems.empty()) Fail(ErrorKind::InvalidOperation, problems.front());
        } else if (command == L"rollback") {
            integration::Rollback(layout);
        } else if (command == L"uninstall") {
            integration::Uninstall(layout, false);
        } else {
            return 2;
        }
        return 0;
    } catch (const std::exception& error) {
        std::printf("  (%s %s: %s)\n", Narrow(build::kVersion).c_str(), Narrow(command).c_str(), Narrow(ErrorText(error)).c_str());
        if (GetEnv(L"NEBULA_TEST_SETUP_LOG")) std::printf("%s", progress.log.c_str());
        return 1;
    }
}

struct World {
    fs::path base, game;
    wstring other, same;    // the 2.1.0 Setup (another store) and the 2.0.1 one (the same store)

    int Run(const wstring& program, const wstring& command, const fs::path& root, bool withGame = false) const {
        if (program.empty()) return Act(command, root.wstring(), withGame ? game.wstring() : L"");
        wstring line = L"\"" + program + L"\" " + command + L" \"" + root.wstring() + L"\"" + (withGame ? L" \"" + game.wstring() + L"\"" : L"");
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION process{};
        std::fflush(stdout);
        if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return 3;
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 4;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return static_cast<int>(code);
    }
    fs::path Root(const char* name) const { return base / name; }
};

void Put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
std::string Get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}
unsigned StoreOf(const fs::path& content) {
    std::ifstream in(content / "game.pak", std::ios::binary);
    unsigned char header[12] = {};
    in.read(reinterpret_cast<char*>(header), sizeof(header));
    return in ? unsigned(header[8]) | unsigned(header[9]) << 8 : 0u;
}
std::string Version(const fs::path& root) {
    const auto info = InstalledInfo::Read(InstallLayout(root.wstring()));
    return info ? Narrow(info->Version) : "";
}
// Every file under `root`, by its relative path, with what is in the small ones.
std::map<std::string, std::string> Files(const fs::path& root) {
    std::map<std::string, std::string> files;
    if (!fs::exists(root)) return files;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        if (entry.is_regular_file()) files[entry.path().lexically_relative(root).generic_string()] = entry.file_size() < 65536 ? Get(entry.path()) : std::to_string(entry.file_size());
    return files;
}

void FreshAndGone(const World& w) {
    at = "a first install and its uninstall";
    const fs::path root = w.Root("fresh");
    expect(w.Run(L"", L"install", root, true) == 0, "installed into a new folder");
    expect(Version(root) == "2.0.0" && StoreOf(root / "content") == 40 && fs::exists(root / "Nebula.exe"), "the version, its packed game and the starter are there");
    expect(w.Run(L"", L"uninstall", root) == 0 && !fs::exists(root), "nothing is left of it");
    fs::create_directories(root);
    expect(w.Run(L"", L"install", root, true) == 0, "installed into an empty folder");
    expect(w.Run(L"", L"uninstall", root) == 0 && !fs::exists(root), "nothing is left of it either");
}

void ForeignFolder(const World& w) {
    at = "a folder that holds the player's files";
    const fs::path root = w.Root("Games");
    for (const char* file : {"OtherGame/saves/slot1.sav", "notes.txt", "content/mine.txt", "source/mine.txt", "staging/mine.txt", "versions/mine/a.txt"})
        Put(root / file, "mine");
    const auto before = Files(root);
    expect(w.Run(L"", L"install", root, true) == 1, "no install goes there");
    expect(Files(root) == before, "the refusal leaves it as it was");
    expect(w.Run(L"", L"uninstall", root) == 0 && Files(root) == before, "an uninstall of it removes nothing");
}

void PlayersFilesStay(const World& w) {
    at = "the player's files in an install";
    const fs::path root = w.Root("mixed");
    expect(w.Run(L"", L"install", root, true) == 0, "installed");
    const char* const mine[] = {"notes.txt", "source/mine.c", "toolchain/mine.txt", "backup/GameData.bin", "content/mine.txt",
                                "versions/2.0.0/mine.txt", "versions/2.0.0/dxc/mine.txt", "versions/old/keep.txt", "staging/mine.txt"};
    for (const char* file : mine) Put(root / file, std::string("mine ") + file);
    const auto all = [&](const char* when) {
        std::map<std::string, int> left;
        for (const auto& [name, text] : Files(root)) ++left[text];
        for (const char* file : mine) expect(left[std::string("mine ") + file] == 1, std::string(file) + " is still there " + when);
    };
    expect(w.Run(L"", L"install", root, true) == 0, "installed again over itself");
    all("after a repair");
    expect(w.Run(w.other, L"install", root, true) == 0 && Version(root) == "2.1.0", "updated");
    all("after an update");
    // And in the folders the update made: the new version's, and the packed game kept for a restore.
    std::vector<fs::path> more = {root / "versions/2.1.0/mine.txt", root / "versions/2.1.0/luma/mine.txt", root / "logs/mine.txt"};
    for (const auto& entry : fs::directory_iterator(root))
        if (entry.path().filename().string().starts_with("content-format")) more.push_back(entry.path() / "mine.txt");
    expect(more.size() == 4, "the other store's packed game is kept in a folder of its own");
    for (const fs::path& file : more) Put(file, "mine too");
    const auto those = [&](const char* when) {
        int left = 0;
        for (const auto& [name, text] : Files(root)) left += text == "mine too" ? 1 : 0;
        expect(left == static_cast<int>(more.size()), std::string("the files in the folders the update made are still there ") + when);
    };
    expect(w.Run(w.other, L"rollback", root) == 0 && Version(root) == "2.0.0", "restored");
    all("after a restore");
    those("after a restore");
    expect(w.Run(L"", L"uninstall", root) == 0, "uninstalled");
    all("after the uninstall");
    those("after the uninstall");
    bool program = false;
    for (const auto& [name, text] : Files(root)) program = program || name.ends_with(".exe") || name.ends_with(".dll") || name.ends_with(".pak");
    expect(!program, "every file of Nebula's is gone");
    expect(w.Run(L"", L"install", root, true) == 0, "the folder takes an install again");
}

void OwnedNames(const World& w) {
    at = "an install.json that names files of others";
    const fs::path root = w.Root("names"), outside = w.Root("outside");
    Put(outside / "dxc.exe", "mine");
    Put(w.base / "above.txt", "mine");
    expect(w.Run(L"", L"install", root, true) == 0, "installed");
    const fs::path list = root / "versions/2.0.0/install.json";
    std::string text = Get(list);
    const std::string open = "\"files\": {";
    const size_t where = text.find(open);
    expect(where != std::string::npos, "the version lists its files");
    if (where == std::string::npos) return;
    const std::string absolute = Narrow(Replace((outside / "dxc.exe").wstring(), L"\\", L"\\\\"));
    text.insert(where + open.size(), "\"..\\\\..\\\\..\\\\above.txt\": \"0\", \"..\\\\..\\\\..\\\\outside/dxc.exe\": \"0\", \"" + absolute + "\": \"0\", ");
    Put(list, text);
    // The folder of one of the version's files, put behind a link to the player's.
    fs::remove_all(root / "versions/2.0.0/dxc");
    const wstring link = L"/d /c mklink /J \"" + (root / "versions/2.0.0/dxc").make_preferred().wstring() + L"\" \"" + fs::path(outside).make_preferred().wstring() + L"\" >nul";
    expect(_wsystem((L"cmd.exe " + link).c_str()) == 0 && fs::exists(root / "versions/2.0.0/dxc/dxc.exe"), "the link is in place");
    expect(w.Run(L"", L"uninstall", root) == 0, "uninstalled");
    expect(Get(outside / "dxc.exe") == "mine" && Get(w.base / "above.txt") == "mine", "what is outside the install is untouched");
    for (const wchar_t* bad : {L"", L"..", L"a\\..\\b", L"C:\\a", L"\\a", L"a\\\\b", L"a:stream", L"a.", L"a \\b", L"a/b", L"."})
        expect(!owned::SafeRelative(bad), "refused as a name: " + Narrow(bad));
    expect(owned::SafeRelative(L"x86-64-v2\\smg_game.dll") && owned::SafeRelative(L".game.pak.importing"), "Setup's own names are taken");
}

void Restores(const World& w) {
    at = "a restore after another store's update";
    const fs::path root = w.Root("stores");
    expect(w.Run(L"", L"install", root, true) == 0 && w.Run(w.other, L"install", root, true) == 0, "2.0.0, then 2.1.0");
    expect(StoreOf(root / "content") == 64, "2.1.0 has its own packed game");
    expect(w.Run(w.other, L"rollback", root) == 0 && Version(root) == "2.0.0" && StoreOf(root / "content") == 40, "2.0.0 is back with the one it opens");
    expect(w.Run(w.other, L"rollback", root) == 0 && Version(root) == "2.1.0" && StoreOf(root / "content") == 64, "and 2.1.0 with its own again");

    at = "a restore to a version an earlier Setup installed";
    const fs::path list = root / "versions/2.0.0/install.json";
    std::string text = Get(list);
    const size_t where = text.find("\"storeVersion\"");
    expect(where != std::string::npos, "a version says which store it reads");
    if (where != std::string::npos) text.erase(where, text.find('\n', where) - where);
    Put(list, text);
    expect(w.Run(w.other, L"rollback", root) == 0 && StoreOf(root / "content") == 40, "its own library says which packed game it opens");
    expect(w.Run(w.other, L"rollback", root) == 0 && StoreOf(root / "content") == 64, "and back");
    Put(root / "versions/2.0.0/nebula_import.dll", "damaged");
    const auto before = Files(root);
    expect(w.Run(w.other, L"rollback", root) == 1 && Files(root) == before, "one that cannot say is refused, and nothing is changed");

    at = "a restore whose packed game is gone";
    const fs::path gone = w.Root("gone");
    expect(w.Run(L"", L"install", gone, true) == 0 && w.Run(w.other, L"install", gone, true) == 0, "2.0.0, then 2.1.0");
    for (const auto& entry : fs::directory_iterator(gone))
        if (entry.path().filename().string().starts_with("content-format")) fs::remove_all(entry.path());
    const auto whole = Files(gone);
    expect(w.Run(w.other, L"rollback", gone) == 1 && Files(gone) == whole, "refused, and 2.1.0 stays as it was");

    at = "a restore within one store";
    const fs::path one = w.Root("one");
    expect(w.Run(L"", L"install", one, true) == 0 && w.Run(w.same, L"install", one) == 0 && Version(one) == "2.0.1", "2.0.0, then 2.0.1 without the disc");
    expect(w.Run(w.same, L"rollback", one) == 0 && Version(one) == "2.0.0" && StoreOf(one / "content") == 40, "2.0.0 is back with the packed game both open");
}

void HalfSwitched(const World& w) {
    const char* const work = "staging/20260101-000000-0badcafe";
    at = "an install ended after the old version moved aside";
    const fs::path a = w.Root("half-a");
    expect(w.Run(L"", L"install", a, true) == 0, "installed");
    fs::rename(a / "versions/2.0.0", a / "versions/2.0.0.replaced-0badcafe");
    expect(w.Run(L"", L"install", a) == 0 && Version(a) == "2.0.0" && !fs::exists(a / "versions/2.0.0.replaced-0badcafe"), "the next one needs no disc");

    at = "an install ended after the packed game moved aside";
    const fs::path b = w.Root("half-b");
    expect(w.Run(L"", L"install", b, true) == 0, "installed");
    Put(b / "content/mark.txt", "the first one");
    fs::remove(b / "game-source.json");
    fs::create_directories(b / work);
    fs::rename(b / "content", b / work / "content-old");
    expect(w.Run(L"", L"install", b) == 0 && StoreOf(b / "content") == 40 && Get(b / "content/mark.txt") == "the first one", "the packed game is back");

    at = "an update ended before its record";
    const fs::path c = w.Root("half-c"), spare = w.Root("half-spare");
    expect(w.Run(L"", L"install", c, true) == 0 && w.Run(w.other, L"install", spare, true) == 0, "installed");
    fs::create_directories(c / work);
    fs::rename(c / "content", c / work / "content-old");
    fs::rename(spare / "content", c / "content");
    fs::rename(spare / "versions/2.1.0", c / "versions/2.1.0");
    fs::remove(c / "game-source.json");
    expect(w.Run(L"", L"install", c) == 0 && Version(c) == "2.0.0" && StoreOf(c / "content") == 40, "the version the record names has its own packed game again");

    at = "an update ended after its record";
    const fs::path d = w.Root("half-d");
    expect(w.Run(L"", L"install", d, true) == 0 && w.Run(w.other, L"install", d, true) == 0, "2.0.0, then 2.1.0");
    for (const auto& entry : fs::directory_iterator(d))
        if (entry.path().filename().string().starts_with("content-format")) {
            fs::create_directories(d / work);
            fs::rename(entry.path(), d / work / "content-old");
            break;
        }
    expect(w.Run(w.other, L"install", d) == 0 && w.Run(w.other, L"rollback", d) == 0 && StoreOf(d / "content") == 40, "the old packed game is kept for a restore");

    at = "a first install ended at once";
    const fs::path e = w.Root("half-e");
    Put(e / work / "app/Nebula.exe", "half");
    expect(w.Run(L"", L"install", e, true) == 0 && !fs::exists(e / work), "taken up, and its unfinished work removed");
}

void OldInstalls(const World& w) {
    at = "a 1.x install";
    const fs::path root = w.Root("old");
    Put(root / "versions/1.0.2/install.json", "{\"version\":\"1.0.2\"}");
    Put(root / "versions/1.0.2/NebulaRuntime.exe", "old");
    Put(root / "versions/1.0.2/RMGE01_01.dll", "compiled");
    Put(root / "current.json", "{\"version\":\"1.0.2\",\"previous\":null}");
    for (const char* file : {"toolchain/cl.exe", "source/a.cpp", "game-inputs/disc.iso"}) Put(root / file, "old");
    expect(w.Run(L"", L"install", root, true) == 0 && Version(root) == "2.0.0", "updated");
    for (const char* gone : {"versions/1.0.2", "toolchain", "source", "game-inputs"}) expect(!fs::exists(root / gone), std::string(gone) + " is gone with it");
    Put(root / "source/mine.c", "mine");
    expect(w.Run(L"", L"install", root) == 0 && fs::exists(root / "source/mine.c"), "a folder of that name the player makes later is the player's");

    at = "a 2.x install without the record";
    const fs::path earlier = w.Root("earlier");
    expect(w.Run(L"", L"install", earlier, true) == 0, "installed");
    fs::remove(earlier / "nebula-setup.json");
    Put(earlier / "mine.txt", "mine");
    expect(w.Run(w.other, L"install", earlier, true) == 0 && fs::exists(earlier / "nebula-setup.json"), "updated, and the record written");
    fs::remove(earlier / "nebula-setup.json");
    Put(earlier / "current.json", "not a record");
    expect(w.Run(w.other, L"install", earlier) == 0 && Version(earlier) == "2.1.0", "one with a damaged current.json is mended");
    expect(w.Run(w.other, L"uninstall", earlier) == 0 && Get(earlier / "mine.txt") == "mine" && !fs::exists(earlier / "versions"), "and uninstalled around the player's file");
}

// The ray tracing denoiser's part, a server on 127.0.0.1 in the place of the release: what is installed is whole with it and without.
void Denoiser(const World& w) {
    at = "the ray tracing denoiser";
    const std::string library(300000u, 'n');
    const std::pair<const char*, std::string> parts[] = {{"nebula_nrd.dll", library}, {"NRD-LICENSE.txt", "NVIDIA's terms"}, {"NOTICE-NVIDIA.txt", "the notice"}};
    const fs::path zip = w.base / "nrd.zip";
    std::vector<std::string> hashes;
    {
        ZipWriter writer(zip.wstring());
        for (const auto& [name, data] : parts) {
            writer.Add(name, data.data(), data.size());
            hashes.push_back(Narrow(Sha256Bytes(data.data(), data.size())));
        }
        writer.Finish();
    }
    const std::string archive = Get(zip), sha = Narrow(Sha256Bytes(archive.data(), archive.size()));
    galaxy::test::FileServer server(archive);
    const std::string url = server.url();
    galaxy::NrdPackage package{url.c_str(), sha.c_str(), archive.size(), {}};
    for (int i = 0; i < 3; ++i) package.files[i] = {parts[i].first, hashes[i].c_str(), parts[i].second.size(), 0u};
    denoiser::UseForTest(&package);
    const auto folder = [](const fs::path& root) { return root / "versions/2.0.0/plugins/nrd"; };
    const auto whole = [&](const fs::path& root) {
        for (const auto& [name, data] : parts)
            if (Get(folder(root) / name) != data) return false;
        return true;
    };
    const auto without = [&](const fs::path& root, const char* what) {
        expect(w.Run(L"", L"install", root, true) == 0 && Version(root) == "2.0.0" && StoreOf(root / "content") == 40, std::string("installed whole ") + what);
        expect(!fs::exists(root / "versions/2.0.0/plugins"), std::string("and nothing of the denoiser is there ") + what);
        expect(g_log.find("Skipped the ray tracing denoiser download (") != std::string::npos, std::string("the log says so ") + what);
        expect(w.Run(L"", L"uninstall", root) == 0 && !fs::exists(root), std::string("and it uninstalls ") + what);
    };

    const fs::path root = w.Root("denoiser");
    expect(w.Run(L"", L"install", root, true) == 0 && !fs::exists(folder(root)) && server.requests() == 0, "the box not ticked: nothing is asked of the network");
    g_denoiser = true;
    expect(w.Run(L"", L"install", root) == 0 && whole(root) && server.requests() == 1, "ticked: its three files are there, from one download");
    expect(Get(root / "versions/2.0.0/install.json").find("nebula_nrd.dll") != std::string::npos, "and are the install's own");
    g_denoiser = false;
    expect(w.Run(L"", L"install", root) == 0 && whole(root) && server.requests() == 1, "a repair keeps them without a download");
    Put(folder(root) / "nebula_nrd.dll", "another version's");
    expect(w.Run(L"", L"install", root) == 0 && whole(root) && server.requests() == 2, "a repair replaces a library that is not this version's");
    expect(w.Run(L"", L"uninstall", root) == 0 && !fs::exists(root), "the uninstall takes them away");

    at = "the denoiser the game downloaded";
    const fs::path data = w.base / "local" / "Nebula" / "plugins" / "nrd";
    for (const auto& [name, text] : parts) Put(data / name, text);
    g_denoiser = true;
    expect(w.Run(L"", L"install", root, true) == 0 && whole(root) && server.requests() == 2, "it is used in place of a download");
    expect(w.Run(L"", L"uninstall", root) == 0 && !fs::exists(root) && fs::exists(data / "nebula_nrd.dll"), "and the player's folder is left alone");
    fs::remove_all(data.parent_path());

    at = "the denoiser's download that fails";
    std::string changed = archive;
    changed[changed.size() / 2] ^= 1;
    server.hold(changed);
    without(root, "with one bit of the archive changed");
    server.hold(archive + "x");
    without(root, "with a longer archive");
    server.hold(archive.substr(0, archive.size() - 1));
    without(root, "with a shorter archive");
    server.hold(archive);
    package.files[0].sha256 = hashes[1].c_str();
    without(root, "with a file that is not the one named");
    package.files[0].sha256 = hashes[0].c_str();
    server.answer(404);
    without(root, "with no archive on the server");
    server.answer(0);
    server.stop();
    const ULONGLONG started = GetTickCount64();
    without(root, "without a connection");
    expect(GetTickCount64() - started < 20000, "and without a long wait");
    g_denoiser = false;
    denoiser::UseForTest(nullptr);
}

// The room asked for: one more packed game only where one is packed, and the programs always.
void Room(const World& w) {
    at = "the room an install asks for";
    const long long programs = InstallEngine::RequiredFreeBytes(false) - (256LL << 20);
    expect(programs > 0 && programs < (64LL << 20), "this package's programs and 256 MiB");
    expect(InstallEngine::RequiredFreeBytes(true) == programs + build::kRoomNeeded, "and one packed game");
    const fs::path root = w.Root("room");
    const InstallLayout layout(root.wstring());
    expect(InstallEngine::PacksTheGame(layout, w.game.wstring()), "a first install packs the game");
    expect(w.Run(L"", L"install", root, true) == 0, "installed");
    expect(!InstallEngine::PacksTheGame(layout, std::nullopt), "the same version again does not");
    expect(InstallEngine::PacksTheGame(layout, w.game.wstring()), "another disc does");
    expect(w.Run(w.other, L"check", root) == 1, "a version with another store packs it again: too little room");
    expect(w.Run(w.other, L"install", root, true) == 0, "installed");
    expect(w.Run(w.other, L"check", root) == 0, "its repair packs nothing: room enough");
    expect(w.Run(w.other, L"check", root, true) == 1, "its repair from a disc does: too little room");
}

// The copies of the saves and settings, by folder name: what the save in each holds.
std::vector<std::string> Copies(const fs::path& data) {
    std::vector<std::string> held;
    if (!fs::exists(data / "update-backup")) return held;
    for (const auto& entry : fs::directory_iterator(data / "update-backup")) held.push_back(Get(entry.path() / "saves/GameData.bin"));
    std::sort(held.begin(), held.end());
    return held;
}
std::string Listed(const std::vector<std::string>& values) {
    std::string text;
    for (const std::string& value : values) text += "[" + value + "]";
    return text;
}

// A copy before every update or repair, not once for a version; the last three stay.
void CopiesKept(const World& w) {
    at = "the copies of the saves before updates";
    const fs::path data = w.base / "local" / "Nebula", root = w.Root("copies");
    fs::remove_all(data / "update-backup");
    fs::remove(data / "saves/GameData.bin");
    expect(w.Run(L"", L"install", root, true) == 0, "installed");
    const std::pair<const char*, std::vector<std::string>> steps[] = {
        {"one", {"one"}}, {"two", {"one", "two"}}, {"two", {"one", "two"}}, {"three", {"one", "three", "two"}}, {"four", {"four", "three", "two"}}};
    for (const auto& [save, kept] : steps) {
        Put(data / "saves/GameData.bin", save);
        Sleep(1100);    // a copy's name has its second
        expect(w.Run(L"", L"install", root) == 0, "repaired");
        expect(Copies(data) == kept, std::string("after the repair with the save ") + save + " the copies hold " + Listed(Copies(data)));
    }
}

// An older Setup over a newer Nebula changes nothing unless the player said yes; going back copies the saves first.
void OlderOverNewer(const World& w) {
    at = "an older Setup over a newer Nebula";
    const fs::path data = w.base / "local" / "Nebula", root = w.Root("older");
    fs::remove_all(data / "update-backup");
    expect(w.Run(w.other, L"install", root, true) == 0 && Version(root) == "2.1.0", "2.1.0 installed");
    Put(data / "saves/GameData.bin", "saved by 2.1.0");
    auto before = Files(root);
    expect(w.Run(L"", L"install", root, true) == 1 && Files(root) == before, "2.0.0 does not go over it unasked, and nothing is changed");
    const std::string record = Get(root / "current.json");
    Put(root / "current.json", "not a record");
    before = Files(root);
    expect(w.Run(L"", L"install", root, true) == 1 && Files(root) == before, "nor with a damaged current.json: the version folders say what is there");
    Put(root / "current.json", record);
    expect(Copies(data).empty(), "a refusal makes no copy");
    expect(w.Run(L"", L"install-older", root, true) == 0 && Version(root) == "2.0.0", "with the player's yes it goes in");
    expect(Copies(data) == std::vector<std::string>{"saved by 2.1.0"}, "and the saves were copied first: " + Listed(Copies(data)));

    at = "going back a version";
    fs::remove_all(data / "update-backup");
    Put(data / "saves/GameData.bin", "saved before going back");
    expect(w.Run(w.other, L"rollback", root) == 0 && Version(root) == "2.1.0", "gone to the other version");
    expect(Copies(data) == std::vector<std::string>{"saved before going back"}, "the saves were copied first: " + Listed(Copies(data)));
    fs::remove_all(data / "update-backup");
    fs::remove(data / "saves/GameData.bin");
}

// Only a shortcut that leads into this install is taken away; one of the same name that leads elsewhere is the player's.
void Shortcuts(const World& w) {
    at = "the shortcuts of this install and of others";
    expect(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM starts");
    const fs::path base = w.Root("links"), root = base / "install", menu = base / "menu", desktop = base / "desktop" / "Nebula.lnk";
    for (const fs::path& program : {root / "Nebula.exe", base / "other/Nebula.exe", base / "install-2/Nebula.exe"}) Put(program, "program");
    const auto shortcut = [&](const fs::path& at_, const fs::path& target) {
        fs::create_directories(at_.parent_path());
        IShellLinkW* link = nullptr;
        IPersistFile* file = nullptr;
        bool saved = SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
                     SUCCEEDED(link->SetPath(fs::path(target).make_preferred().c_str())) && SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))) &&
                     SUCCEEDED(file->Save(fs::path(at_).make_preferred().c_str(), TRUE));
        if (file != nullptr) file->Release();
        if (link != nullptr) link->Release();
        expect(saved, "the shortcut " + at_.filename().string() + " is made");
    };
    const auto remove = [&] { integration::RemoveShortcuts(menu.wstring(), desktop.wstring(), root.wstring()); };
    shortcut(menu / "Nebula.lnk", root / "Nebula.exe");
    shortcut(menu / "LumaLink.lnk", base / "install-2/Nebula.exe");
    shortcut(menu / "mine.lnk", root / "Nebula.exe");
    Put(menu / "Nebula Setup.lnk", "not a shortcut");
    shortcut(desktop, base / "other/Nebula.exe");
    remove();
    expect(!fs::exists(menu / "Nebula.lnk"), "the Start menu's own shortcut goes");
    expect(fs::exists(menu / "LumaLink.lnk"), "one of that name that leads to another folder stays");
    expect(fs::exists(menu / "mine.lnk") && fs::exists(menu / "Nebula Setup.lnk"), "another name, and a file that is no shortcut, stay");
    expect(fs::exists(desktop), "a desktop shortcut of that name that leads elsewhere stays");
    shortcut(desktop, root / "Nebula.exe");
    remove();
    expect(!fs::exists(desktop), "the desktop shortcut of this install goes");
    CoUninitialize();
}

// Setup's window, 760 by 520 units, is on the screen with all its buttons: at the monitor's DPI where that fits, else smaller.
void WindowFits(const World&) {
    at = "Setup's window on small screens";
    const auto laid = [](unsigned monitorDpi, long width, long height) {
        const long taskbar = 48 * monitorDpi / 96, caption = 39 * monitorDpi / 96, border = 16;
        const auto frame = [&](unsigned dpi) { return std::pair<long, long>(760L * dpi / 96 + border, 520L * dpi / 96 + caption); };
        return ui::FitDpi(monitorDpi, width, height - taskbar, frame);
    };
    expect(laid(96, 1366, 768) == 96, "100 % is as it was");
    expect(laid(120, 1366, 768) == 120, "125 % on 768 lines needs no smaller layout");
    expect(laid(168, 1920, 1080) == 168, "175 % on 1080 lines needs none");
    const unsigned smaller = laid(168, 1366, 768);
    expect(smaller < 168 && smaller >= 96 && 520L * smaller / 96 + 68 <= 768 - 84, "175 % on 768 lines is laid out smaller and fits");
    expect(laid(144, 640, 480) == 96, "never smaller than 100 %");
}

}  // namespace

int wmain(int count, wchar_t** arguments) {
    if (count >= 3 && std::wstring(arguments[1]) != L"--with") {
        if (!paths::LocalAppDataRedirected()) return 9;
        return Act(arguments[1], arguments[2], count > 3 ? arguments[3] : L"");
    }
    if (count != 4) {
        std::puts("setup engine tests FAILED: give --with, the 2.1.0 program and the 2.0.1 program");
        return 1;
    }
    // What the question before an update shows of a release's page.
    expect(updater::PlainNotes(L"Top\n<!-- nebula-summary -->\r\n* One\r\n\r\nLast\n<!-- /nebula-summary -->\nRest", 1200) == L"- One\r\n\r\nLast",
           "a release's summary block is all that is shown of its page");
    expect(updater::PlainNotes(L"Top\n<!-- nebula-summary -->\nRest", 1200) == L"Top\r\n\r\nRest", "a page without a whole block is shown, but for its comments");
    World w;
    w.base = fs::temp_directory_path() / ("nebula-setup-engine-" + std::to_string(GetCurrentProcessId()));
    w.other = arguments[2];
    w.same = arguments[3];
    std::error_code error;
    fs::remove_all(w.base, error);
    fs::create_directories(w.base);
    // By its long name, as a player's folder is: %TEMP% can hold a short one (C:/Users/RUNNER~1), and Windows gives a shortcut's
    // target by the long name, so the two would not compare as one folder.
    w.base = fs::canonical(w.base);
    w.game = w.base / "disc";
    fs::create_directories(w.game);
    fs::create_directories(w.base / "local");
    SetEnvironmentVariableW(L"LOCALAPPDATA", (w.base / "local").c_str());
    if (!paths::LocalAppDataRedirected()) {
        std::puts("setup engine tests FAILED: %LOCALAPPDATA% is the player's own");
        return 1;
    }
    for (const auto test : {FreshAndGone, ForeignFolder, PlayersFilesStay, OwnedNames, Restores, HalfSwitched, OldInstalls, Denoiser, Room,
                            CopiesKept, OlderOverNewer, Shortcuts, WindowFits}) {
        try {
            test(w);
        } catch (const std::exception& thrown) {
            expect(false, std::string("stopped: ") + thrown.what());
        }
    }
    if (failures == 0) fs::remove_all(w.base, error);
    std::printf("setup engine tests %s\n", failures == 0 ? "passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
