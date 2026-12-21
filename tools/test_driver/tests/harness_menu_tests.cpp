// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The harness's menu steps (extension/harness.cpp), with no game: a host whose menu is this test's own. Each case is a
// plan in a process of its own (the harness keeps one run's state), so the program starts itself once for each.
#include "harness.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
// The host's menu: what it was asked, and when it lets each step be done.
std::vector<std::string> s_asked;
bool s_open = false;
bool s_quit = false;
int s_refusals = 0;  // how many times a step is not done yet before it is
int s_refused = 0;

// Another thread of the host's, as its window's is: it writes a log line before it does what it was asked, and the call waits
// for it, 2 s at most. The harness's own log_line must take that line meanwhile (a lock held over the call never lets it).
bool s_logs = false;
int s_late = 0;  // how many calls waited their 2 s out
std::vector<std::thread> s_threads;
void other_thread_logs(const char* line) {
    if (!s_logs) return;
    const auto taken = std::make_shared<std::atomic<bool>>(false);
    s_threads.emplace_back([taken, text = std::string(line)] {
        harness::log_line("[power]", text.c_str());
        taken->store(true);
    });
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!taken->load() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    s_late += taken->load() ? 0 : 1;
}

uint32_t menu_step(void*, const char* step, char* shown, uint32_t size) {
    const std::string text = step;
    other_thread_logs("the menu answers");
    std::snprintf(shown, size, "the menu is at \"import_result\"; its rows: >[\"IMPORTED\"]");
    if (text == "shown") return 0u;
    if (text == "press\tS.NO_SUCH") return 0u;
    if (text == "fly") {
        std::snprintf(shown, size, "\"fly\": no such menu step");
        return 2u;
    }
    if (s_refused++ < s_refusals) return 0u;
    s_refused = 0;
    s_asked.push_back(text);
    if (text == "press\tS.DONE") s_open = false;
    return 1u;
}

std::string hex(const char* text) {
    std::string out;
    for (const char* c = text; *c != '\0'; ++c) {
        char two[3];
        std::snprintf(two, sizeof(two), "%02x", static_cast<unsigned>(static_cast<unsigned char>(*c)));
        out += two;
    }
    return out;
}

std::string read(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

struct Case {
    const char* name;
    std::string plan;
    bool open;       // the menu holds the start from the first frame
    bool steps;      // the host takes menu steps
    int refusals;
    const char* facts;    // in the facts ('|' between several)
    const char* never;    // not in the facts
    const char* asked;    // the steps done, ',' between them
    int most_ms;
    bool logs = false;    // another of the host's threads writes a log line during each call
};

int run(const Case& c, const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "plan.txt", std::ios::binary) << "harness 1\nout " << folder.generic_string() << "\nbare 1\nclock title\n" << c.plan;
    NebulaHostForExtension host{};
    host.size = sizeof(host);
    host.menu_open = [](void*) -> uint32_t { return s_open ? NEBULA_EXT_MENU_SETTINGS : NEBULA_EXT_MENU_NONE; };
    host.menu_key = [](void*, uint32_t) {
        other_thread_logs("the window's thread took the key");
        s_asked.push_back("key");
    };
    host.resize_window = [](void*, uint32_t, uint32_t) {
        other_thread_logs("the window has its size");
        s_asked.push_back("size");
    };
    if (c.steps) host.menu_step = menu_step;
    s_open = c.open;
    s_refusals = c.refusals;
    s_logs = c.logs;
    const auto began = std::chrono::steady_clock::now();
    (void)harness::start(&host, (folder / "plan.txt").string(), [](const std::string&) {}, [] { s_quit = true; });
    bool title = false;
    for (std::uint64_t frame = 1u; !s_quit && std::chrono::steady_clock::now() - began < std::chrono::seconds(15); ++frame) {
        // The start waits under an open menu; the title comes five frames after it closes.
        if (!title && !s_open && frame > 5u) {
            title = true;
            harness::log_line("boot:", "title screen at 1 ms");
        }
        harness::frame(frame);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    for (std::thread& thread : s_threads) thread.join();
    const std::string facts = read(folder / "facts.jsonl");
    std::string asked;
    for (const std::string& step : s_asked) asked += (asked.empty() ? "" : ",") + step;
    int failed = 0;
    const auto expect = [&](bool ok, const std::string& what) {
        if (ok) return;
        std::fprintf(stderr, "FAIL: %s: %s\n  asked: %s\n  facts: %s\n", c.name, what.c_str(), asked.c_str(), facts.c_str());
        ++failed;
    };
    expect(s_quit, "the run ends");
    std::istringstream wanted(c.facts);
    for (std::string part; std::getline(wanted, part, '|');) expect(facts.find(part) != std::string::npos, "its facts have " + part);
    expect(c.never[0] == '\0' || facts.find(c.never) == std::string::npos, std::string("its facts do not have ") + c.never);
    expect(s_late == 0, "no call waits for a thread that waits for the harness");
    expect(asked == c.asked, std::string("the menu did ") + c.asked);
    expect(ms <= c.most_ms, "it ended in " + std::to_string(c.most_ms) + " ms, not " + std::to_string(ms));
    return failed;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string done = "step menu 4000 do " + hex("press\tS.DONE") + "\n";
    const std::string wait = "step menu 4000 do " + hex("wait\tscreen\timport_result") + "\n";
    const std::string missing = "step menu 300 do " + hex("press\tS.NO_SUCH") + "\n";
    const Case cases[] = {
        {"an import's result holds the start until its Done", wait + done + "step 20 end\n", true, true, 3,
         "{\"frame\":-1,\"key\":\"menu.step\"|\"did\":\"press S.DONE\"|\"key\":\"harness.end\"", "harness.stop", "wait\tscreen\timport_result,press\tS.DONE", 5000},
        {"a step that is never done ends the run in its own time, with what shows", missing + "step 20 end\n", true, true, 0,
         "\"verdict\":\"fail\"|press S.NO_SUCH|was not done in 300 ms|IMPORTED", "harness.end", "", 3000},
        {"a held start with no step to answer it ends after 10 s", "step 20 end\n", true, true, 0,
         "\"verdict\":\"fail\"|held the game's start for 10 s|IMPORTED", "harness.end", "", 12000},
        {"a step the menu does not know is the test's fault", "step menu 4000 do " + hex("fly") + "\nstep 20 end\n", false, true, 0,
         "\"verdict\":\"harness-error\"|no such menu step", "harness.end", "", 3000},
        {"a host without menu steps", done + "step 20 end\n", false, false, 0, "\"verdict\":\"harness-error\"|takes no steps", "harness.end", "", 3000},
        {"a timed step after a menu step waits for it", "step 1 key up\n" + done + "step 2 key up\nstep 3 end\n", false, true, 40,
         "\"key\":\"harness.end\"", "harness.stop", "key,press\tS.DONE,key", 5000},
        {"opening the menu waits for frame 0", "step menu 4000 do " + hex("menu\t5") + "\nstep 20 end\n", false, true, 0,
         "\"key\":\"menu.step\"|\"key\":\"harness.end\"", "{\"frame\":-1,\"key\":\"menu.step\"", "menu\t5", 5000},
        {"a fact waited for", done + "step menu 4000 fact\ncond fact menu.step has - {\"step\":1}\nstep 20 end\n", false, true, 0,
         "\"step\":2|\"key\":\"harness.end\"", "harness.stop", "press\tS.DONE", 5000},
        {"a fact never written", "step menu 300 fact\ncond fact menu.step exists - null\nstep 20 end\n", true, true, 0,
         "\"verdict\":\"fail\"|was not done in 300 ms|IMPORTED", "harness.end", "", 3000},
        {"a limit past 10 s is refused", "step menu 10001 do " + hex("press\tS.DONE") + "\nstep 20 end\n", false, true, 0,
         "\"verdict\":\"harness-error\"|waits 1 to 10000 ms", "harness.end", "", 3000},
        {"no limit is refused", "step menu x do 00\nstep 20 end\n", false, true, 0, "\"verdict\":\"harness-error\"", "harness.end", "", 3000},
        {"another thread's log line is taken while the host is asked", "step 1 key up\nstep 2 window 640 360\n" + done + "step after key up\ncond log the menu answers\ntimeout 60\nstep 60 end\n",
         false, true, 2, "\"did\":\"press S.DONE\"|\"key\":\"harness.end\"", "\"verdict\":\"fail\"", "key,size,press\tS.DONE,key", 1900, true},
        {"a fact step with no fact is refused", "step menu 400 fact\nstep 20 end\n", false, true, 0, "waits for no fact", "harness.end", "", 3000},
    };
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "nebula_harness_menu_tests";
    if (argc == 2) return run(cases[std::atoi(argv[1])], root / argv[1]);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    int failed = 0;
    for (std::size_t i = 0; i < std::size(cases); ++i) {
        failed += std::system(("\"\"" + std::string(argv[0]) + "\" " + std::to_string(i) + "\"").c_str()) != 0;
    }
    std::filesystem::remove_all(root, ec);
    std::printf("harness menu tests: %d of %d failed\n", failed, static_cast<int>(std::size(cases)));
    return failed != 0 ? 1 : 0;
}
