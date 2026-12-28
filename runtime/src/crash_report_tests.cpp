// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Crash reports: each kind of failure gets its code, the mod read last is named when it is recent, and the report
// text carries the session's mods.

#include "galaxy/crash_report.h"
#include "galaxy/input/crash_choice.h"
#include "galaxy/input_bindings.h"
#include "galaxy/render/mtl/command_buffer_failure.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <iostream>
#include <string>
#include <thread>

using namespace galaxy::crash;

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

std::string code_of(const Facts& facts) { return classify(facts).code; }

}  // namespace

// P-062: a GPU allocation that fails inside a frame reads as a device loss when the device is gone, or as memory
// run out; the old texts ("scene target colour unavailable") read as neither and ended the game as a renderer error.
// P-008: every error a Metal command buffer ends in is a device loss, the render core's recovery answers it.
void metal_command_buffer_failures() {
    // MTLCommandBufferError: internal 1, timeout 2, page fault 3, access revoked 4, not permitted 7, out of memory 8,
    // invalid resource 9, memoryless 10, device removed 11, stack overflow 12.
    for (const long code : {1L, 2L, 3L, 4L, 7L, 8L, 9L, 10L, 11L, 12L}) {
        const std::string text = galaxy::render::mtl::command_buffer_failure_text(true, code, "Internal error");
        expect(galaxy::crash::is_gpu_lost(text.c_str()), "a Metal command buffer error is a device loss");
    }
    const std::string other = galaxy::render::mtl::command_buffer_failure_text(false, 5L, "");
    expect(galaxy::crash::is_gpu_lost(other.c_str()) && other.find("no description") != std::string::npos,
           "an error of another domain too, with no description");
}

void allocation_failures() {
    const std::string removed = galaxy::crash::gpu_allocation_failure("the scene target colour", true);
    expect(galaxy::crash::is_gpu_lost(removed.c_str()), "a removed device's failed allocation is a device loss");
    const std::string memory = galaxy::crash::gpu_allocation_failure("the scene target colour", false);
    expect(!galaxy::crash::is_gpu_lost(memory.c_str()), "memory run out is not a device loss");
    Facts facts;
    facts.kind = Facts::Kind::Exception;
    facts.text = memory;
    expect(code_of(facts) == "NEB-R01", "memory run out is reported as such");
    facts.text = removed;
    expect(code_of(facts) == "NEB-G01", "a device loss that could not be borne is reported as one");
}

// ST13: a crash path's text in fixed buffers, whole or refused; dump names a millisecond and a count apart.
void fixed_buffers() {
    wchar_t path[16];
    std::size_t at = 0;
    expect(append_whole(path, 16u, &at, L"C:\\crashes") && append_whole(path, 16u, &at, L"\\") && at == 11u &&
               std::wcscmp(path, L"C:\\crashes\\") == 0,
           "appended whole");
    expect(!append_whole(path, 16u, &at, L"nebula.dmp") && at == 15u && path[15] == L'\0',
           "a text that does not fit is refused, the buffer ended");
    std::size_t full = 16u;
    expect(!append_whole(path, 16u, &full, L"x"), "a buffer already full refuses");
    char utf8[16];
    expect(utf8_of_wide(L"Ren\u00e9e \u65e5", utf8, sizeof(utf8)) && std::strcmp(utf8, "Ren\xC3\xA9" "e \xE6\x97\xA5") == 0,
           "wide text as UTF-8");
    const wchar_t astral[] = {static_cast<wchar_t>(sizeof(wchar_t) == 2u ? 0xD83Du : 0x1F600u),
                              static_cast<wchar_t>(sizeof(wchar_t) == 2u ? 0xDE00u : 0u), 0};
    expect(utf8_of_wide(astral, utf8, sizeof(utf8)) && std::strcmp(utf8, "\xF0\x9F\x98\x80") == 0, "a character past U+FFFF");
    char small[5];
    expect(!utf8_of_wide(L"ab\u65e5", small, sizeof(small)) && std::strcmp(small, "ab") == 0,
           "UTF-8 that does not fit ends after the last whole character");
    const DumpStamp when{2026, 12, 13, 9, 5, 7, 42};
    wchar_t name[64], other[64];
    expect(dump_file_name(name, 64u, L"nebula-hang", when, 4242u, 1u, L".dmp") &&
               std::wcscmp(name, L"nebula-hang-20261213-090507-042-4242-1.dmp") == 0,
           "a dump's name: date, time, milliseconds, process and count");
    expect(dump_file_name(other, 64u, L"nebula-hang", when, 4242u, 2u, L".dmp") && std::wcscmp(name, other) != 0,
           "two dumps in one millisecond are two files");
    expect(!dump_file_name(name, 20u, L"nebula-hang", when, 4242u, 1u, L".dmp") && name[0] == L'\0',
           "a name that does not fit is refused");
}

// ST12: the stage the game thread names is read whole by another thread (the crash handler's), never torn.
void shared_text() {
    SharedText stage;
    char out[SharedText::kSize];
    expect(stage.read(out, sizeof(out)) && out[0] == '\0', "nothing written: an empty text");
    stage.write("CosmosGardenGalaxy");
    expect(stage.read(out, sizeof(out)) && std::strcmp(out, "CosmosGardenGalaxy") == 0, "the text written");
    stage.write(std::string(100u, 'x'));
    expect(stage.read(out, sizeof(out)) && std::strlen(out) == SharedText::kSize - 1u, "a long text is cut to 63");
    char tiny[4];
    expect(stage.read(tiny, sizeof(tiny)) && std::strcmp(tiny, "xxx") == 0, "a short buffer is cut and ended");
    // One thread writes two texts by turns, the other reads: every read is one of them whole. Counted, not timed: the
    // reader reads until it has seen each text many times. The writer writes 15 at a run, then waits for one whole read,
    // so the text it rests on is the other each time (a writer that never rested left a Mac's reader 225 reads of one text
    // in 4 million, and none in another run, 12-18). A reader that meets a write lets the writer's thread run: one stopped
    // mid-write by the system is met millions of times in 20 ms. The minute only ends a run that would never end.
    const std::string a(SharedText::kSize - 1u, 'a'), b(SharedText::kSize - 1u, 'b');
    stage.write(a);
    std::atomic<bool> stop{false};
    std::atomic<unsigned> whole{0u};
    std::thread writer([&] {
        for (unsigned n = 1u; !stop.load(std::memory_order_relaxed); ++n) {
            stage.write((n & 1u) != 0u ? b : a);
            if (n % 15u == 0u) {
                const unsigned before = whole.load(std::memory_order_relaxed);
                while (whole.load(std::memory_order_relaxed) == before && !stop.load(std::memory_order_relaxed)) std::this_thread::yield();
            }
        }
    });
    unsigned seen_a = 0, seen_b = 0, torn = 0, busy = 0;
    const auto last = std::chrono::steady_clock::now() + std::chrono::minutes(1);
    while ((seen_a < 20000u || seen_b < 20000u) && std::chrono::steady_clock::now() < last) {
        if (!stage.read(out, sizeof(out), 4u)) {
            ++busy;
            std::this_thread::yield();
            continue;
        }
        whole.fetch_add(1u, std::memory_order_relaxed);
        if (a == out) {
            ++seen_a;
        } else if (b == out) {
            ++seen_b;
        } else {
            ++torn;
        }
    }
    stop.store(true);
    writer.join();
    std::cout << "shared text: " << seen_a << " + " << seen_b << " whole reads, " << torn << " torn, " << busy << " met a write\n";
    expect(torn == 0u, "no read is torn");
    expect(seen_a >= 20000u && seen_b >= 20000u, "both texts were read many times while the writer ran");
}

// ST5: a player's dump never holds the process's private memory unless they asked, and never the modules' folders.
void dump_policy() {
    constexpr unsigned kBase = 0x1u, kPrivate = 0x2u, kFilter = 0x4u;
    expect(dump_type(kBase, kPrivate, kFilter, true, {}) == (kBase | kFilter),
           "a player's dump of a driver fault: no private memory, the module paths filtered");
    expect(dump_type(kBase, kPrivate, kFilter, true, {false, true}) == (kBase | kPrivate | kFilter),
           "a player who opted in: the private memory too, the paths still filtered");
    expect(dump_type(kBase, kPrivate, kFilter, false, {false, true}) == (kBase | kFilter),
           "a fault in Nebula's own code never needs the private memory");
    expect(dump_type(kBase, kPrivate, kFilter, true, {true, false}) == (kBase | kPrivate),
           "a test run's driver fault: the private memory and the module paths (for the symbols)");
    expect(dump_type(kBase, kPrivate, kFilter, false, {true, false}) == kBase, "a test run's own fault: the base dump");
}

// The codes for a hang, a window that did not open and game content that could not be read.
void stall_and_start_codes() {
    Facts hang;
    hang.kind = Facts::Kind::Hang;
    hang.text = "the game made no frame for 10 s at frame 4242";
    const Report report = classify(hang);
    expect(std::string(report.code) == "NEB-N05" && std::string(report.detail).find("frame 4242") != std::string::npos,
           "a hang is NEB-N05 with what the watch saw");
    Facts window;
    window.kind = Facts::Kind::Startup;
    window.text = "the renderer did not start: the window did not open in 10000 ms: the system's window creation did not return";
    expect(code_of(window) == "NEB-S07", "a window that did not open is NEB-S07, though the renderer's line names it");
    window.text = "the renderer did not start: no adapter";
    expect(code_of(window) == "NEB-S04", "another renderer start failure stays NEB-S04");
    Facts data;
    data.kind = Facts::Kind::Fault;
    data.in_game = true;
    data.game_data_unreadable = true;
    data.mods_change_game = true;
    expect(code_of(data) == "NEB-S08", "an in-page error in the game content is NEB-S08, before the game's own codes");

    // Their words in every language the crash dialog reads (C. rows of NebulaText.tsv), and the stall dialog's
    // (host_main.cpp hang_offer: its question and its caption).
    window.text = "the renderer did not start: the window did not open in 10000 ms: the system's window creation did not return";
    const Report reports[] = {report, classify(window), classify(data)};
    const std::string_view dialog[] = {
        "NEB-N05: No new frame has been rendered for 10 seconds.\n\nRestart Nebula? Your progress up to the last save is safe. "
        "A crash report has been saved.",
        "Nebula stopped responding"};
    for (const char* language : {"UsFrench", "EuFrench", "UsSpanish", "EuSpanish", "EuGerman", "EuItalian", "EuDutch",
                                 "UsPortuguese", "JpJapanese", "KrKorean", "CnSimpChinese", "TwTradChinese"}) {
        for (const Report& r : reports) {
            expect(galaxy::crash::translated(r.title, language) != r.title &&
                       galaxy::crash::translated(r.advice, language) != r.advice,
                   "NEB-N05, NEB-S07 and NEB-S08: the title and advice are translated");
        }
        expect(galaxy::crash::translated(reports[2].detail, language) != reports[2].detail,
               "NEB-S08: the detail is translated");
        for (const std::string_view text : dialog) {
            expect(galaxy::crash::translated(text, language) != text, "the stall dialog's words are translated");
        }
    }
}

// A fault in a module that is neither Nebula's nor the game's names that module and not Nebula: whose each module is, which of
// a stack's modules the fault is laid to, and what the player reads.
void other_programs_modules() {
    const ModuleFolders folders{L"D:\\Games\\Nebula", L"C:\\Users\\someone\\AppData\\Local\\Nebula", L"C:\\Windows"};
    const auto owner = [&](const wchar_t* path) { return module_owner(path, folders); };
    for (const wchar_t* path : {L"D:\\Games\\Nebula\\NebulaVk.exe", L"d:/games/nebula/smg_game_plain.dll", L"D:\\Games\\Nebula\\streamline\\sl.interposer.dll",
                                L"\\\\?\\D:\\Games\\Nebula\\nebula_import.dll", L"C:\\Users\\someone\\AppData\\Local\\Nebula\\vendor\\nvngx_dlss.dll"}) {
        expect(owner(path) == ModuleOwner::Nebula, "a file of Nebula's folder or its data folder is Nebula's");
    }
    for (const wchar_t* path : {L"C:\\Windows\\System32\\ntdll.dll", L"C:\\WINDOWS\\SYSTEM32\\ucrtbase.dll", L"C:\\Windows\\System32\\vulkan-1.dll"}) {
        expect(owner(path) == ModuleOwner::Windows, "a file of Windows' folder is Windows'");
    }
    for (const wchar_t* path : {L"C:\\Program Files (x86)\\Mirillis\\Action!\\MirillisActionVulkanLayer.dll",
                                L"C:\\Windows\\System32\\DriverStore\\FileRepository\\u0400000.inf_amd64_1\\B400000\\amdvlk64.dll",
                                L"C:\\Program Files (x86)\\Steam\\GameOverlayRenderer64.dll", L"D:\\Games\\NebulaTools\\hook.dll", L"C:\\WindowsApps\\hook.dll"}) {
        expect(owner(path) == ModuleOwner::Other, "an overlay's, a recorder's or the graphics driver's file is somebody else's");
    }
    expect(module_owner(L"D:\\Games\\Nebula\\NebulaVk.exe", {}) == ModuleOwner::Other, "folders that are not known hold nothing");

    // The stack's modules, the failing one first.
    const wchar_t* const nebula = L"D:\\Games\\Nebula\\NebulaVk.exe";
    const wchar_t* const windows = L"C:\\Windows\\System32\\ntdll.dll";
    const wchar_t* const layer = L"C:\\Program Files (x86)\\Mirillis\\Action!\\MirillisActionVulkanLayer.dll";
    std::size_t asked = 0u;
    const auto laid_to = [&](std::initializer_list<const wchar_t*> stack) {
        asked = 0u;
        return fault_owner([&](ModuleOwner& of) {
            if (asked == stack.size()) return false;
            of = owner(*(stack.begin() + asked++));
            return true;
        });
    };
    expect(laid_to({layer, nebula, windows}) == ModuleOwner::Other && asked == 1u, "a fault in a layer is the layer's");
    expect(laid_to({nebula, layer}) == ModuleOwner::Nebula && asked == 1u, "a fault in Nebula is Nebula's, whoever called it");
    expect(laid_to({windows, windows, layer, nebula}) == ModuleOwner::Other && asked == 3u, "a fault in Windows' own file is its caller's: the layer's");
    expect(laid_to({windows, nebula, layer}) == ModuleOwner::Nebula && asked == 2u, "or Nebula's");
    expect(laid_to({windows, windows}) == ModuleOwner::Windows && laid_to({}) == ModuleOwner::Windows, "a stack of Windows' files alone is nobody else's");

    Facts facts;
    facts.kind = Facts::Kind::Fault;
    facts.text = "unhandled exception 0xC0000005 at 0x00007FFB1234F3AA (MirillisActionVulkanLayer.dll+0x1F3AA) (thread 7)";
    facts.mods_change_game = true;
    expect(code_of(facts) == "NEB-N01", "without the module's name: as before");
    facts.foreign_module = "MirillisActionVulkanLayer.dll+0x1f3aa";
    const Report report = classify(facts);
    expect(std::string(report.code) == "NEB-G03", "a crash in another program's module has a code of its own");
    expect(std::strstr(report.detail, "MirillisActionVulkanLayer.dll+0x1f3aa") != nullptr, "it names the module and the place in it");
    expect(std::strstr(report.detail, "Nebula's own code") == nullptr && std::strstr(report.title, "Nebula") == nullptr, "and does not blame Nebula");
    facts.plugin_mod = "coin-bank";
    expect(code_of(facts) == "NEB-M03", "a mod's code comes first");

    char text[4096];
    (void)format_report(report, "exception", text, sizeof(text));
    const std::string file(text);
    const std::string shown = file.substr(0u, file.find("\n\nTechnical details"));
    for (const char* language : {"UsFrench", "EuFrench", "UsSpanish", "EuSpanish", "EuGerman", "EuItalian", "EuDutch", "UsPortuguese", "JpJapanese",
                                 "KrKorean", "CnSimpChinese", "TwTradChinese"}) {
        const std::string there = translated_report(shown, language);
        expect(there.starts_with("NEB-G03: ") && there.find("MirillisActionVulkanLayer.dll+0x1f3aa") != std::string::npos,
               "the code and the module stand in every language");
        expect(there.find(report.title) == std::string::npos && there.find(report.advice) == std::string::npos &&
                   there.find("belongs to neither") == std::string::npos,
               "the title, the sentence and the advice are translated");
    }
}

int main() {
    fixed_buffers();
    other_programs_modules();
    shared_text();
    stall_and_start_codes();
    dump_policy();
    allocation_failures();
    metal_command_buffer_failures();
    expect(galaxy::crash::translated("The game crashed", "EuGerman") == "Das Spiel ist abgest\xC3\xBCrzt", "a row in a language");
    expect(galaxy::crash::translated("The game crashed", "UsEnglish") == "The game crashed", "English is the words given");
    expect(galaxy::crash::translated("no such row", "EuGerman") == "no such row", "no row: the words given");
    expect(galaxy::crash::translated("The game crashed", "Klingon") == "The game crashed", "no such folder: the words given");
    expect(galaxy::crash::translated_report("NEB-C01: The game crashed\n\nsome detail\n\nNebula crashed", "EuItalian") ==
               "NEB-C01: Il gioco si \xC3\xA8 bloccato\n\nsome detail\n\nNebula si \xC3\xA8 bloccato",
           "a report keeps its code and its details");

    Facts fault;
    fault.kind = Facts::Kind::Fault;
    fault.in_game = true;
    fault.text = "exception 0x40000005 at smg_game.dll+0x1234";
    expect(code_of(fault) == "NEB-C01", "a crash in the game's code");

    Facts overflow = fault;
    overflow.stack_overflow = true;
    expect(code_of(overflow) == "NEB-C03", "the game's stack overflowed");

    Facts with_mods = fault;
    with_mods.mods_change_game = true;
    expect(code_of(with_mods) == "NEB-M01", "a game crash with mods that change the game");

    Facts recent = with_mods;
    recent.last_mod_read = "Kaizo: /StageData/RedBlueExGalaxy/RedBlueExGalaxyMap.arc";
    recent.last_mod_seconds = 2.5;
    const Report named = classify(recent);
    expect(std::string(named.code) == "NEB-M02", "a mod's file read just before the crash");
    expect(std::strstr(named.detail, "RedBlueExGalaxyMap.arc") != nullptr, "the mod's file is named");
    Facts old_read = recent;
    old_read.last_mod_seconds = 600.0;
    expect(code_of(old_read) == "NEB-M01", "a mod read long before is not named");

    // A plugin's code ahead of a mod's file: the fault is where the code was.
    Facts plugin = recent;
    plugin.plugin_mod = "coin-bank";
    plugin.in_plugin = true;
    const Report in_plugin = classify(plugin);
    expect(std::string(in_plugin.code) == "NEB-M03", "a crash in a plugin's code");
    expect(std::strstr(in_plugin.detail, "in the code of the mod coin-bank") != nullptr, "the plugin's mod is named");
    plugin.in_plugin = false;
    expect(std::strstr(classify(plugin).detail, "a call the code of the mod coin-bank made") != nullptr,
           "the game's code a plugin called");
    Facts nebula_fault;
    nebula_fault.plugin_mod = "coin-bank";
    nebula_fault.in_plugin = true;
    expect(code_of(nebula_fault) == "NEB-M03", "a fault outside the game's code, in a plugin");

    Facts game_fatal;
    game_fatal.kind = Facts::Kind::GameFatal;
    game_fatal.text = "fatal: a stage table has no entry";
    expect(code_of(game_fatal) == "NEB-C02", "the game's own fatal stop");

    Facts host_fault;
    host_fault.kind = Facts::Kind::Fault;
    host_fault.in_game = false;
    host_fault.mods_change_game = true;
    expect(code_of(host_fault) == "NEB-N01", "a crash in Nebula itself is not blamed on mods");

    Facts texture = host_fault;
    texture.activity = Activity::TexturePack;
    texture.activity_file = "C:/mods/Pack/textures/tex1_64x64_abc_14.png";
    const Report pack = classify(texture);
    expect(std::string(pack.code) == "NEB-T01" && std::strstr(pack.detail, "tex1_64x64_abc_14.png") != nullptr,
           "a texture pack image");
    Facts movie = host_fault;
    movie.activity = Activity::Movie;
    movie.activity_file = "C:/mods/Movies/movies/PrologueA.mp4";
    expect(code_of(movie) == "NEB-V01", "a replacement movie");

    Facts gpu;
    gpu.kind = Facts::Kind::Startup;
    gpu.text = "renderer: [RendererD3D12] Present HRESULT=887A0005";
    expect(code_of(gpu) == "NEB-G01", "the graphics card was lost mid-game");
    Facts renderer;
    renderer.kind = Facts::Kind::Exception;
    renderer.text = "[RendererD3D12] CreateCommittedResource HRESULT=0x40070057";
    expect(code_of(renderer) == "NEB-G02", "another renderer error");
    Facts memory;
    memory.kind = Facts::Kind::Exception;
    memory.text = "class std::bad_alloc";
    expect(code_of(memory) == "NEB-R01", "out of memory");
    // Video memory, in each renderer's words; a Vulkan code that only starts like one is not memory.
    for (const char* text : {"[vulkan] vmaCreateImage failed: VkResult -2", "[vulkan] vkAllocateMemory failed: VkResult -1",
                             "VK_ERROR_OUT_OF_DEVICE_MEMORY", "UploadRing 'frame' out of upload memory for a chunk of 4096",
                             "no memory for meshes", "out of memory: the device refused a 2048x2048 texture (E_OUTOFMEMORY)"}) {
        Facts video;
        video.kind = Facts::Kind::Exception;
        video.text = text;
        expect(code_of(video) == "NEB-R01", text);
    }
    Facts stale;
    stale.kind = Facts::Kind::Exception;
    stale.text = "[vulkan] vkQueuePresentKHR failed: VkResult -1000001004";
    expect(code_of(stale) != "NEB-R01", "VK_ERROR_OUT_OF_DATE_KHR is not out of memory");
    Facts exception;
    exception.kind = Facts::Kind::Exception;
    exception.text = "map/set too long";
    expect(code_of(exception) == "NEB-N02", "an uncaught exception");
    Facts aborted;
    aborted.kind = Facts::Kind::Abort;
    expect(code_of(aborted) == "NEB-N03", "abort");

    const auto startup = [](const char* text) {
        Facts f;
        f.kind = Facts::Kind::Startup;
        f.text = text;
        return code_of(f);
    };
    expect(startup("cannot open D:/Nebula/content/game.pak") == "NEB-S01", "missing content");
    expect(startup("D:/x/game.pak: boot.bin points past the partition") == "NEB-S02", "damaged content");
    expect(startup("cannot load the game module smg_game.dll") == "NEB-S03", "missing module");
    {
        // The two lines the host's load_failure writes (game_module.h, tested in mods_tests.cpp): each says its case.
        Facts missing;
        missing.kind = Facts::Kind::Startup;
        missing.text = "cannot load the game module libsmg_game_plain.dylib: the file is not there (Contents/MacOS)";
        const Report gone = classify(missing);
        expect(std::string(gone.code) == "NEB-S03" && std::string(gone.title) == "A part of Nebula is missing",
               "a module file that is not there");
        Facts refused;
        refused.kind = Facts::Kind::Startup;
        refused.text = "cannot load the game module libsmg_game_plain.dylib: the system refused it: dlopen(x): code signature invalid";
        const Report no = classify(refused);
        expect(std::string(no.code) == "NEB-S03" && std::string(no.title) == "The system refused a part of Nebula" &&
                   std::strstr(no.detail, "code signature invalid") != nullptr,
               "a module file the system refused: the reason is in the detail");
        // Windows' Smart App Control (error 4551, the host's windows_error_text form): said by name, and no
        // "install again" loop.
        Facts blocked;
        blocked.kind = Facts::Kind::Startup;
        blocked.text = "cannot load the game module smg_game_plain.dll: the system refused it: An Application Control "
                       "policy has blocked this file. (error 4551)";
        const Report sac = classify(blocked);
        expect(std::string(sac.code) == "NEB-S03" &&
                   std::string(sac.title) == "Windows Smart App Control blocked a part of Nebula" &&
                   std::strstr(sac.advice, "does not change that") != nullptr &&
                   std::strstr(sac.detail, "error 4551") != nullptr,
               "error 4551: Smart App Control named, installing again not offered as the answer");
        // Its words in every language the crash dialog reads (C. rows of NebulaText.tsv).
        for (const char* language : {"UsFrench", "EuGerman", "JpJapanese", "KrKorean", "CnSimpChinese", "TwTradChinese"}) {
            expect(galaxy::crash::translated(sac.title, language) != sac.title &&
                       galaxy::crash::translated(sac.advice, language) != sac.advice,
                   "error 4551: the title and advice are translated");
        }
        Facts other;
        other.kind = Facts::Kind::Startup;
        other.text = "cannot load the game module smg_game.dll: the system refused it: Access is denied. (error 5)";
        expect(std::string(classify(other).title) == "The system refused a part of Nebula", "another refusal keeps its words");
    }
    expect(startup("the game module's API version differs from the host's (15)") == "NEB-S03", "module version");
    expect(startup("the renderer did not start: no adapter") == "NEB-S04", "no renderer");
    expect(startup("the settings did not load: bad value") == "NEB-S05", "settings");
    expect(startup("unknown option --x") == "NEB-S06", "options");
    expect(startup("a span does not continue the last") == "NEB-N04", "another startup stop");

    // The disc thread's note and the activity of this thread.
    char line[256];
    double seconds = -1.0;
    expect(!last_mod_read(line, sizeof(line), &seconds), "no mod read yet");
    std::thread([] { note_mod_read("Kaizo", "/StageData/A.arc"); }).join();
    expect(last_mod_read(line, sizeof(line), &seconds) && std::string(line) == "Kaizo: /StageData/A.arc" &&
               seconds >= 0.0 && seconds < 5.0,
           "the last mod read");
    char file[256];
    expect(current_activity(file, sizeof(file)) == Activity::None && file[0] == '\0', "no activity");
    {
        ScopedActivity activity(Activity::Movie, "C:/m/PrologueA.mp4");
        expect(current_activity(file, sizeof(file)) == Activity::Movie && std::string(file) == "PrologueA.mp4",
               "the thread's activity");
        Activity other = Activity::TexturePack;
        std::thread([&] { other = current_activity(nullptr, 0); }).join();
        expect(other == Activity::None, "another thread's activity is its own");
    }
    expect(current_activity(file, sizeof(file)) == Activity::None, "the activity ends with its scope");

    set_session_mods("  Kaizo (Riivolution, game files)\n", true);
    char text[2048];
    const std::size_t length = format_report(named, "exception 0x40000005", text, sizeof(text));
    const std::string report(text, length);
    expect(report.starts_with("NEB-M02: A mod's file crashed the game\n"), "the report's first line");
    expect(report.find("Mods this session:\n  Kaizo (Riivolution, game files)") != std::string::npos, "the mods");
    expect(report.find("Technical details:\nexception 0x40000005") != std::string::npos, "the technical line");
    char tiny[8];
    expect(format_report(named, "", tiny, sizeof(tiny)) == 7u && tiny[7] == '\0', "a short buffer is cut");

    {
        // The crash and stall dialogs from a controller (galaxy/input/crash_choice.h).
        namespace sp = galaxy::input::settings_pad;
        using galaxy::input::CrashAnswer;
        using galaxy::input::CrashChoice;
        using galaxy::input::crash_choice_step;
        CrashChoice choice;
        expect(crash_choice_step(choice, sp::kA) == CrashAnswer::None, "A held as the dialog opens answers nothing");
        expect(crash_choice_step(choice, sp::kA) == CrashAnswer::None, "nor while it stays held");
        expect(crash_choice_step(choice, 0u) == CrashAnswer::None, "letting go answers nothing");
        expect(crash_choice_step(choice, sp::kA) == CrashAnswer::Yes, "A answers the default, Yes");
        CrashChoice moved;
        (void)crash_choice_step(moved, 0u);
        expect(crash_choice_step(moved, sp::kRight) == CrashAnswer::None && !moved.yes_focused, "right moves to No");
        expect(crash_choice_step(moved, 0u) == CrashAnswer::None, "the d-pad let go");
        expect(crash_choice_step(moved, sp::kA) == CrashAnswer::No, "A answers No once No is chosen");
        (void)crash_choice_step(moved, 0u);
        expect(crash_choice_step(moved, sp::kUp) == CrashAnswer::None && moved.yes_focused, "up moves back to Yes");
        (void)crash_choice_step(moved, 0u);
        expect(crash_choice_step(moved, sp::kStart) == CrashAnswer::Yes, "Start answers as A does");
        CrashChoice back;
        (void)crash_choice_step(back, 0u);
        expect(crash_choice_step(back, sp::kB) == CrashAnswer::No, "B answers No whatever is chosen");
        CrashChoice both;
        (void)crash_choice_step(both, 0u);
        expect(crash_choice_step(both, sp::kA | sp::kB) == CrashAnswer::No, "A and B together: No, the safe answer");
        CrashChoice nintendo;
        (void)crash_choice_step(nintendo, 0u);
        const std::uint16_t confirm = galaxy::input::settings_pad_buttons(
            galaxy::input::ControlScheme::SwitchPro, galaxy::input::pad::bit(galaxy::input::pad::kEastBit));
        expect(crash_choice_step(nintendo, confirm) == CrashAnswer::Yes, "a Nintendo controller's A (east) confirms");
    }

    if (failures != 0) {
        std::cerr << failures << " crash report test(s) failed\n";
        return 1;
    }
    std::cout << "crash report tests passed\n";
    return 0;
}
