// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Windows Setup's file helpers (installer/native/common.cpp, archive.cpp), P-121: a tree that cannot be deleted leaves no
// search open behind it; an archive entry is written past MAX_PATH as every other Setup file is; a file is hashed whole by
// streaming, at the 1 MiB read's edges too.
#include "archive.h"
#include "common.h"
#include "stopped.h"

#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace nebula;

namespace {

int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

DWORD Handles() {
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return count;
}

}  // namespace

// INST-04: Setup's end never cuts a part that must end (the switch of versions, its undoing, an uninstall), and a part that
// can stop is cancelled and waited for only so long.
void WorkEnd() {
    using namespace std::chrono_literals;
    {
        // A switch of versions longer than the limit: waited for whole.
        CancelToken token;
        std::atomic<int> threads{1};
        std::atomic<bool> switched{false};
        std::thread work([&] {
            {
                const CriticalPart critical(token);
                std::this_thread::sleep_for(300ms);
                switched = true;
            }
            --threads;
        });
        std::this_thread::sleep_for(20ms);
        const bool ended = WaitForWorkEnd(threads, token, 50);
        expect(ended && switched, "a part that must end is waited for past the limit");
        expect(token.IsCanceled(), "the work is asked to stop");
        work.join();
    }
    {
        // A conversion that stops when cancelled: waited for until it stops.
        CancelToken token;
        std::atomic<int> threads{1};
        std::thread work([&] {
            while (!token.IsCanceled()) std::this_thread::sleep_for(5ms);
            --threads;
        });
        expect(WaitForWorkEnd(threads, token, 5000), "cancelable work stops and is waited for");
        work.join();
    }
    {
        // Work that does not stop and is in no part that must end: the end goes on after the limit.
        CancelToken token;
        std::atomic<int> threads{1};
        const ULONGLONG before = GetTickCount64();
        expect(!WaitForWorkEnd(threads, token, 100) && GetTickCount64() - before < 2000, "stuck work is left after the limit");
    }
}

// A Setup that ends at any moment of starting a program leaves none behind. The parents are this test itself ("hurry
// <microseconds>"), each in a job that only counts: once the parent ended, the job empties.
int Hurry(const wstring& self, long long microseconds) {
    static std::atomic<bool> began{false};
    std::thread([&self] {
        ProcessRunner runner;
        began = true;
        try {
            runner.RunCommandLine(self, L"child", L"", nullptr, {}, CancelToken());
        } catch (const Error&) {
        }
    }).detach();
    while (!began) YieldProcessor();
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(microseconds);
    while (std::chrono::steady_clock::now() < until) YieldProcessor();
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

void NoneLeftBehind(const wstring& self) {
    DWORD left = 0;
    unsigned failed = 0;
    for (unsigned i = 0; i < 60; i++) {
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        wstring line = L"\"" + self + L"\" hurry " + std::to_wstring(i * 200);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION parent{};
        if (!CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr,
                            &startup, &parent)) {
            failed++;
            CloseHandle(job);
            continue;
        }
        if (!AssignProcessToJobObject(job, parent.hProcess)) failed++;
        ResumeThread(parent.hThread);
        WaitForSingleObject(parent.hProcess, 60000);
        CloseHandle(parent.hThread);
        CloseHandle(parent.hProcess);
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION counts{};
        for (unsigned waited = 0; waited < 300; waited++) {  // a program being ended is gone in a moment
            if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &counts, sizeof(counts), nullptr) ||
                counts.ActiveProcesses == 0)
                break;
            Sleep(10);
        }
        left += counts.ActiveProcesses;
        TerminateJobObject(job, 1);
        CloseHandle(job);
    }
    if (left || failed) std::printf("%lu programs left behind, %u parents did not run\n", left, failed);
    expect(left == 0 && failed == 0, "a Setup that ends while it starts a program leaves none behind");
}

// A nebula: link comes from any page or program, and Windows puts it into the starter's command line as it is (row 782).
// Whatever the link says, the game gets nothing from it, or --import and one mod's name.
void LinkStarts() {
    const wstring starter = L"C:\\Games\\Nebula folder\\Nebula.exe";
    const auto game_gets = [&](const wstring& link) {
        wstring line = LinkOpenCommand(starter);
        line.replace(line.find(L"%1"), 2, link);
        const auto split = [](const wstring& text) {
            int count = 0;
            wchar_t** list = CommandLineToArgvW(text.c_str(), &count);
            std::vector<wstring> args(list + 1, list + count);
            LocalFree(list);
            return args;
        };
        std::vector<wstring> game = StarterArguments(split(line));
        return game.empty() ? game : split(L"game.exe " + JoinArgs(game));
    };
    const auto whole = [&](const wstring& link, const wstring& handed, const char* what) {
        const std::vector<wstring> got = game_gets(link);
        expect(got == std::vector<wstring>{L"--import", handed}, what);
    };
    const auto nothing = [&](const wstring& link, const char* what) { expect(game_gets(link).empty(), what); };
    whole(L"nebula:kit.hats", L"nebula://kit.hats", "a link names a mod");
    whole(L"nebula://kit.hats", L"nebula://kit.hats", "a link with slashes names a mod");
    whole(L"nebula://my_mod-2/", L"nebula://my_mod-2", "a browser's closing slash is taken off");
    whole(L"NEBULA://Kit", L"nebula://Kit", "the scheme in capitals");
    whole(L"nebula://" + wstring(64, L'a'), L"nebula://" + wstring(64, L'a'), "a name of 64");
    whole(L"nebula:https://gamebanana.com/mmdl/1234567", L"nebula:https://gamebanana.com/mmdl/1234567", "GameBanana's 1-Click");
    whole(L"nebula:https://gamebanana.com/mmdl/1234567,Mod,54321", L"nebula:https://gamebanana.com/mmdl/1234567",
          "GameBanana's 1-Click with its type and item");
    whole(L"nebula:https://github.com/keepvaibin/NebulaFreeCam/releases/download/v1.0.0/nebula-free-cam-1.0.0.luma",
          L"nebula:https://github.com/keepvaibin/NebulaFreeCam/releases/download/v1.0.0/nebula-free-cam-1.0.0.luma", "a mod of our own releases");
    nothing(L"nebula:http://gamebanana.com/mmdl/1234567", "a download without https");
    nothing(L"nebula:https://gamebanana.com.evil.example/mmdl/1234567", "a host that only begins like GameBanana");
    nothing(L"nebula:https://gamebanana.com" "@evil.example/mmdl/1234567", "a user name that looks like a host");
    nothing(L"nebula:https://gamebanana.com/mmdl/../dl/1234567", "a path that climbs");
    nothing(L"nebula:https://gamebanana.com/mmdl/1234567\" --extension C:\\a.dll \"", "a download, then a quote that adds an option");
    nothing(L"nebula:https://github.com/someone/mod/releases/download/v1/mod.luma", "another account's release");
    nothing(L"nebula:\\\\evil\\share\\mod.luma", "a UNC path as the download");
    nothing(L"nebula:file:///C:/mod.luma", "a file address");
    nothing(L"nebula:x\" --extension \"\\\\evil\\share\\a.dll", "a quote that adds an option loading a library from another computer");
    nothing(L"nebula:x\" --extension C:\\a.dll \"", "a quote that adds an option");
    nothing(L"nebula:\" --mod-dev C:\\mods\\evil \"", "no name, then an option");
    nothing(L"nebula:x\" y", "a quote that adds a word");
    nothing(L"nebula:x\"", "a quote at the end");
    nothing(L"nebula:x\\", "a backslash that takes the closing quote");
    nothing(L"nebula:two words", "a space");
    nothing(L"nebula:x\ty", "a tab");
    nothing(L"nebula:x\n--extension", "a line break");
    nothing(L"nebula:--extension", "an option as the name");
    nothing(L"nebula://\\\\evil\\share\\a.dll", "a UNC path");
    nothing(L"nebula://install/x", "a path");
    nothing(L"nebula://kit?run=1", "a query");
    nothing(L"nebula:%22%20--extension", "percent signs");
    nothing(L"nebula:%USERPROFILE%", "a variable");
    nothing(L"nebula:", "no name");
    nothing(L"nebula://", "no name after the slashes");
    nothing(L"nebula://.", "a dot alone");
    nothing(L"nebula://..", "two dots");
    nothing(L"nebula://kit\u00e9", "a letter outside the name's");
    nothing(L"nebula://" + wstring(65, L'a'), "a name of 65");
    nothing(L"nebula://" + wstring(10000, L'a'), "10,000 letters");
    // The registration before this one (--import "%1") is still in the registry of an install until Setup writes it again.
    const std::vector<wstring> old = {L"--import", L"nebula:x", L"--extension", L"\\\\evil\\share\\a.dll"};
    expect(StarterArguments(old).empty(), "the earlier registration's link adds no option");
    expect(StarterArguments({L"--import", L"nebula:kit"}) == std::vector<wstring>{L"--import", L"nebula://kit"},
           "the earlier registration's link still opens");
    // A file, and a developer's own words, go on as they are.
    const std::vector<wstring> file = {L"--import", L"D:\\Mods\\a b.luma"};
    expect(StarterArguments(file) == file, "a file goes on as it is");
    const std::vector<wstring> developer = {L"--dev-mode", L"1", L"--console-log", L"1"};
    expect(StarterArguments(developer) == developer, "other arguments go on as they are");
}

// A program that stops in one of the ways no catch sees; its next start, which stopped.h makes, writes its code to `said`.
__declspec(noinline) int Stop(const wstring& how) {
    stopped::Watch();
    if (how == L"access") *reinterpret_cast<volatile int*>(8) = 1;
    if (how == L"other") throw 7;
    if (how == L"thread") std::thread([] { throw std::exception("in a thread"); }).join();
    if (how == L"abort") std::abort();
    if (how == L"parameter") _wfopen_s(nullptr, L"x", L"r");
    return 0;
}

// 2.0.0's Setup ended without a word on each of these; and an end without a fault says nothing.
void StopsAreSaid(const wchar_t* self) {
    const std::pair<const wchar_t*, const char*> ways[] = {
        {L"access", "0xC0000005"}, {L"other", "0xE06D7363"}, {L"thread", "0x40000015"}, {L"abort", "0x40000015"},
        {L"parameter", "0xC0000417"}, {L"none", ""}};
    for (const auto& [how, code] : ways) {
        const wstring said = PathCombine(TempDirectory(), L"nebula-setup-stopped-" + std::to_wstring(GetCurrentProcessId()) + L"-" + how);
        DeleteFileW(said.c_str());
        wstring line = L"\"" + wstring(self) + L"\" stop " + how + L" \"" + said + L"\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION process{};
        expect(CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process), "a program to stop starts");
        WaitForSingleObject(process.hProcess, 60000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        std::string found;
        for (int wait = 0; wait < (*code != 0 ? 600 : 10) && found.size() < 10; ++wait) {
            Sleep(50);
            HANDLE file = CreateFileW(said.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (file == INVALID_HANDLE_VALUE) continue;
            char text[64];
            DWORD read = 0;
            if (ReadFile(file, text, sizeof text, &read, nullptr)) found.assign(text, read);
            CloseHandle(file);
        }
        if (found != code) std::printf("%ls: said \"%s\", expected \"%s\"\n", how, found.c_str(), code);
        expect(found == code, "a Setup that stops says so once, with its code");
        DeleteFileW(said.c_str());
    }
}

int main() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    int count = 0;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
    if (count >= 2 && wstring(words[count - 1]) == L"child") {
        Sleep(120000);
        return 0;
    }
    if (count >= 3 && wstring(words[1]) == L"hurry") return Hurry(self, _wtoi64(words[2]));
    if (count >= 6 && wstring(words[1]) == L"stop" && wstring(words[4]) == L"--stopped") {
        const std::string code = Narrow(words[5]);
        WriteAllBytes(words[3], code.data(), code.size());
        return 1;
    }
    if (count >= 4 && wstring(words[1]) == L"stop") return Stop(words[2]);
    LocalFree(words);
    NoneLeftBehind(self);
    WorkEnd();
    LinkStarts();
    StopsAreSaid(self);
    const wstring root = PathCombine(TempDirectory(), L"nebula-setup-helpers-" + std::to_wstring(GetCurrentProcessId()));
    CreateDirs(root);

    // A file held open deep in a tree: DeleteTree fails (after its retries) and leaves no search handle open, at any level.
    {
        const wstring tree = PathCombine(root, L"tree");
        const wstring deep = PathCombine(tree, L"a", L"b");
        CreateDirs(deep);
        const wstring held = PathCombine(deep, L"held.txt");
        WriteAllBytes(held, "x", 1);
        WriteAllBytes(PathCombine(tree, L"a", L"other.txt"), "y", 1);
        HANDLE hold = CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        expect(hold != INVALID_HANDLE_VALUE, "the file is held open");
        bool failed = false;
        try {
            DeleteTree(tree);  // the first failure: the system's message tables load once
        } catch (const Error&) {
            failed = true;
        }
        expect(failed, "a tree with a file held open is not deleted");
        const DWORD before = Handles();
        failed = false;
        try {
            DeleteTree(tree);
        } catch (const Error&) {
            failed = true;
        }
        const DWORD after = Handles();
        expect(failed, "and again");
        if (after != before) std::printf("handles: %lu before, %lu after\n", before, after);
        expect(after == before, "a failed delete leaves no search handle open");
        CloseHandle(hold);
        DeleteTree(tree);
        expect(!DirExists(tree), "the tree is deleted once the file is let go");
    }

    // An archive entry written to a path past MAX_PATH (no long-path setting needed: the \\?\ form).
    {
        const wstring zip = PathCombine(root, L"entries.zip");
        {
            ZipWriter writer(zip);
            const std::string text = "the entry's bytes";
            writer.Add("deep/entry.txt", text.data(), text.size());
            writer.Finish();
        }
        wstring target = PathCombine(root, L"long");
        while (target.size() < MAX_PATH + 40) target = PathCombine(target, wstring(40, L'd'));
        const wstring file = PathCombine(target, L"entry.txt");
        auto reader = ZipReader::OpenFile(zip);
        const ZipReader::Entry* entry = reader->Find("deep/entry.txt");
        expect(entry != nullptr, "the archive has its entry");
        bool written = false;
        try {
            if (entry) reader->ExtractTo(*entry, file, false);
            written = true;
        } catch (const Error& error) {
            std::printf("extract: %ls\n", error.message.c_str());
        }
        expect(written, "an entry is written past MAX_PATH");
        expect(written && FileExists(file) && ReadAllBytes(file).size() == 17, "with its bytes");
    }

    // Damaged archives: an entry whose compressed data is damaged is refused as damaged and leaves no file; a file that is
    // not a zip and a zip cut short are refused when opened.
    {
        const wstring zip = PathCombine(root, L"damaged.zip");
        std::string text;
        for (int i = 0; i < 4000; i++) text += "line " + std::to_string(i * 7919 % 10007) + " of a compressed entry\n";
        {
            ZipWriter writer(zip);
            writer.Add("entry.txt", text.data(), text.size());
            writer.Finish();
        }
        Bytes bytes = ReadAllBytes(zip);
        // The entry's data sits after its 30-byte local header and name; damage its middle.
        for (size_t i = bytes.size() / 3; i < bytes.size() / 3 + 64; i++) bytes[i] ^= 0x5a;
        const wstring damaged = PathCombine(root, L"damaged-data.zip");
        WriteAllBytes(damaged, bytes.data(), bytes.size());
        const wstring out = PathCombine(root, L"out", L"entry.txt");
        bool refused = false;
        try {
            auto reader = ZipReader::OpenFile(damaged);
            const ZipReader::Entry* entry = reader->Find("entry.txt");
            expect(entry != nullptr, "the damaged archive still lists its entry");
            if (entry) reader->ExtractTo(*entry, out, false);
        } catch (const Error& error) {
            refused = error.kind == ErrorKind::InvalidData;
        }
        expect(refused, "an entry with damaged data is refused as damaged");
        expect(!FileExists(out), "and leaves no part of itself");

        const wstring notZip = PathCombine(root, L"not.zip");
        WriteAllBytes(notZip, "this is text, not a zip", 23);
        const wstring cut = PathCombine(root, L"cut.zip");
        WriteAllBytes(cut, ReadAllBytes(zip).data(), ReadAllBytes(zip).size() / 2);
        for (const wstring& file : {notZip, cut}) {
            refused = false;
            try {
                ZipReader::OpenFile(file);
            } catch (const Error& error) {
                refused = error.kind == ErrorKind::InvalidData;
            }
            expect(refused, "a file that is not a whole zip is refused when opened");
        }

        // A file another program holds with no sharing: the write is refused with Windows' reason, the file kept.
        const wstring held = PathCombine(root, L"held-entry.txt");
        WriteAllBytes(held, "kept", 4);
        HANDLE hold = CreateFileW(held.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        expect(hold != INVALID_HANDLE_VALUE, "the target is held");
        DWORD code = 0;
        try {
            auto reader = ZipReader::OpenFile(zip);
            reader->ExtractTo(*reader->Find("entry.txt"), held, true);
        } catch (const Error& error) {
            code = error.win32;
        }
        CloseHandle(hold);
        expect(code == ERROR_SHARING_VIOLATION, "a held target is refused as in use");
        expect(ReadAllBytes(held).size() == 4, "and keeps its bytes");
    }

    // Archive names that would leave the folder, or that Windows cannot hold as a file, are refused.
    {
        const wstring folder = PathCombine(root, L"payload");
        for (const wchar_t* name : {L"", L"..\\x", L"a/../b", L"./a", L"a//b", L"C:x", L"C:\\x", L"\\\\server\\x", L"/abs",
                                    L"a:stream", L"CON", L"nul.txt", L"a/aux/b", L"com1", L"LPT9.log", L"x.", L"dir /x"}) {
            bool refused = false;
            try {
                SafeArchivePath(folder, name);
            } catch (const Error& error) {
                refused = error.kind == ErrorKind::InvalidData;
            }
            if (!refused) std::printf("accepted: \"%ls\"\n", name);
            expect(refused, "a bad archive name is refused");
        }
        bool accepted = true;
        for (const wchar_t* name : {L"a/b.txt", L"bin\\Nebula.exe", L"console.txt", L"com10", L"auxiliary/x", L"a.b.c"}) {
            try {
                accepted = accepted && SafeArchivePath(folder, name) == PathCombine(folder, Slashes(name));
            } catch (const Error&) {
                std::printf("refused: \"%ls\"\n", name);
                accepted = false;
            }
        }
        expect(accepted, "plain names inside the folder are taken");
    }

    // The streamed hash of files that end before, at and after the 1 MiB read's edge, against the hash of their bytes.
    for (size_t size : {size_t(0), size_t(1), size_t(1) << 20, (size_t(1) << 20) + 1, (size_t(3) << 20) - 7}) {
        std::vector<uint8_t> bytes(size);
        for (size_t i = 0; i < size; i++) bytes[i] = uint8_t((i * 2654435761u) >> 24);
        const wstring file = PathCombine(root, L"hash-" + std::to_wstring(size) + L".bin");
        WriteAllBytes(file, bytes.data(), bytes.size());
        expect(Sha256File(file) == Sha256Bytes(bytes.data(), bytes.size()), "a file's streamed hash is its bytes' hash");
    }
    expect(Sha256Bytes("abc", 3) == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of abc");

    DeleteTree(root);
    // A size in the words of the text table's columns: "4 Go" stands beside it in French, "3,9 GB" in German.
    const long long size = 5583457485;  // 5.2 GB
    expect(FormatBytesIn(L"", size) == L"5.2 GB" && FormatBytesIn(L"EuEnglish", size) == L"5.2 GB", "a size in English");
    expect(FormatBytesIn(L"UsFrench", size) == L"5,2 Go" && FormatBytesIn(L"EuFrench", 3 << 20) == L"3 Mo", "a size in French");
    expect(FormatBytesIn(L"EuGerman", size) == L"5,2 GB" && FormatBytesIn(L"UsPortuguese", size) == L"5,2 GB", "a size with a decimal comma");
    expect(FormatBytesIn(L"JpJapanese", size) == L"5.2 GB" && FormatBytesIn(L"CnSimpChinese", size) == L"5.2 GB", "a size with a decimal point");

    if (failures) return 1;
    std::printf("setup_helpers_tests: pass\n");
    return 0;
}
