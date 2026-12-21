// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// benchmark_menu.h's Run benchmark: asked, then Enter starts the run; a mod's live pause refuses it with its reason and
// never starts it; a start that fails says so. Send to developer is offered while the device is online, hidden while it is
// not, and a connection lost after its question ends in the send's own answer. The results window's comparison of two kept runs: Export writes it to
// files beside the results once, and the page says where.
#include "galaxy/ui/benchmark_menu.h"

#include "galaxy/benchmark_results.h"
#include "galaxy/launch_args.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/render/render_config.h"
#include "galaxy/ui/settings_benchmark_page.h"
#include "galaxy/virtual_keys.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>

namespace {
namespace menu = galaxy::ui::benchmark_menu;

int s_failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

int g_starts = 0;
bool g_start_answer = true;
bool g_held = false;
bool start() {
    ++g_starts;
    return g_start_answer;
}
bool in_play() { return true; }
bool held() { return g_held; }

// Run benchmark pressed, then Enter on its question; the message the menu gave, if any.
std::string run_once() {
    const galaxy::render::RenderConfig draft;
    const galaxy::ui::BenchmarkView view = menu::rows(draft, "", {});
    expect(view.can_run && view.run != nullptr, "Run benchmark is offered");
    if (view.run) view.run();
    expect(menu::up(), "its question is up");
    std::string said;
    (void)menu::key(VK_RETURN, false, [&said](const char* text) { said = text; });
    expect(!menu::up(), "the question goes with Enter");
    return said;
}

// The reader works on its own thread: waits for what it hands over.
bool soon(const std::function<bool()>& done) {
    for (int i = 0; i < 500; ++i) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

galaxy::render::NativeSettingsView shown() {
    galaxy::render::NativeSettingsView view;
    (void)menu::fill(view);
    return view;
}

// The newest run's recommendation, and no other's: a run as played finished and recommends nothing, whatever an older run
// beside it recommended.
void recommendation() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "nebula_benchmark_menu_tests_apply";
    std::error_code error;
    fs::remove_all(root, error);
    galaxy::g_launch_args.data = root;
    const fs::path folder = galaxy::bench::results_folder();
    fs::create_directories(folder, error);
    const auto copy = [&](const char* from, const char* name) {
        std::ifstream in(from, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        expect(!text.empty(), "a fixture reads");
        std::ofstream(folder / name, std::ios::binary) << text;
    };
    const auto apply = [] { return menu::rows(galaxy::render::RenderConfig{}, "", {}); };
    copy(NEBULA_BENCHMARK_FIXTURE, "benchmark-20261116T192938Z.json");
    menu::refresh();
    expect(soon([&] { return apply().has_result; }), "the older run read");
    const galaxy::ui::BenchmarkApply older = apply().apply;
    expect(older != galaxy::ui::BenchmarkApply::NotMeasured && older != galaxy::ui::BenchmarkApply::NoResult, "which recommends settings");
    copy(NEBULA_BENCHMARK_PLAYED_FIXTURE, "benchmark-20261117T192938Z.json");
    menu::refresh();
    expect(soon([&] { return apply().apply == galaxy::ui::BenchmarkApply::NotMeasured; }), "the newest, as played, recommends none");
    expect(apply().recommend == nullptr && apply().last_outcome == "MEETS 60 FPS TARGET", "and it is a whole run with its outcome");
    menu::close();
    fs::remove_all(root, error);
}

std::atomic<bool> g_online{false};
std::atomic<int> g_online_asked{0};
std::atomic<int> g_sends{0};
std::thread::id g_menu_thread;
std::atomic<bool> g_asked_on_menu{false};
bool online() {
    g_online_asked.fetch_add(1);
    if (std::this_thread::get_id() == g_menu_thread) g_asked_on_menu.store(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // a slow system holds up the reader, never the menu
    return g_online.load();
}
void send(const std::filesystem::path&) { g_sends.fetch_add(1); }

// Send to developer with and without a way to the internet, on the page and in the results window.
void sending() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "nebula_benchmark_menu_tests_send";
    std::error_code error;
    fs::remove_all(root, error);
    galaxy::g_launch_args.data = root;
    const fs::path folder = galaxy::bench::results_folder();
    fs::create_directories(folder, error);
    std::ifstream in(NEBULA_BENCHMARK_PLAYED_FIXTURE, std::ios::binary);
    const std::string result{std::istreambuf_iterator<char>(in), {}};
    std::ofstream(folder / "benchmark-20261117T192938Z.json", std::ios::binary) << result;

    using galaxy::ui::BenchmarkSend;
    g_menu_thread = std::this_thread::get_id();
    const auto row = [] { return menu::rows(galaxy::render::RenderConfig{}, "", {}).send; };
    const auto window = [] { return shown().status_number & (galaxy::ui::kBenchmarkResultsSendable | galaxy::ui::kBenchmarkResultsSent); };
    menu::set_reports({send, nullptr, online});
    menu::refresh();
    expect(soon([&] { return menu::rows(galaxy::render::RenderConfig{}, "", {}).has_result && g_online_asked.load() > 0; }), "the run read");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    expect(row() == BenchmarkSend::Hidden, "offline: the page does not offer it");
    expect(menu::open_results({}) && soon([] { return shown().status == galaxy::render::NativeSettingsStatus::BenchmarkResults; }), "the results open");
    expect(window() == 0, "offline: nor does the results window");
    (void)menu::key(VK_SPACE, false, {});
    expect(shown().status != galaxy::render::NativeSettingsStatus::BenchmarkSendAsk, "offline: its key asks nothing");

    // Back online: offered again by itself, and the menu's own thread never waited for the answer.
    g_online.store(true);
    const int asked = g_online_asked.load();
    const auto before = std::chrono::steady_clock::now();
    for (int i = 0; i < 200; ++i) (void)window();
    expect(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(90) && g_online_asked.load() <= asked + 1,
           "the menu never waits for the system, nor asks it at every picture");
    expect(soon([&] { return window() == galaxy::ui::kBenchmarkResultsSendable; }), "online: the window offers it");
    expect(row() == BenchmarkSend::Offer, "online: and the page");
    expect(!g_asked_on_menu.load(), "the system is asked off the menu's thread");

    // The connection lost with the question up: the send is tried, and says why it failed.
    while (shown().status != galaxy::render::NativeSettingsStatus::BenchmarkSendAsk && (shown().status_number >> 8 & 0xFF) != 0) (void)menu::key(VK_LEFT, false, {});
    (void)menu::key(VK_SPACE, false, {});
    expect(shown().status == galaxy::render::NativeSettingsStatus::BenchmarkSendAsk, "its question");
    g_online.store(false);
    expect(soon([&] { return row() == BenchmarkSend::Hidden; }), "offline again: no longer offered");
    expect(shown().status == galaxy::render::NativeSettingsStatus::BenchmarkSendAsk, "the question stays");
    (void)menu::key(VK_RETURN, false, {});
    expect(g_sends.load() == 1 && shown().status == galaxy::render::NativeSettingsStatus::BenchmarkSending, "yes: the send is tried");
    menu::report_sent(menu::SendOutcome::NoConnection, "offline");
    expect(shown().status == galaxy::render::NativeSettingsStatus::BenchmarkSendFailed && (shown().status_number & 0xFF) == 1, "and says there was no connection");
    (void)menu::key(VK_RETURN, false, {});
    menu::close();

    // A build that cannot ask offers it always; one without reports never.
    menu::set_reports({send, nullptr, nullptr});
    expect(row() == BenchmarkSend::Failed, "no answer to ask for: offered");
    menu::set_reports({});
    expect(row() == BenchmarkSend::Hidden, "no reports: never offered");
    fs::remove_all(root, error);
}

void comparison() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "nebula_benchmark_menu_tests";
    std::error_code error;
    fs::remove_all(root, error);
    galaxy::g_launch_args.data = root;
    const fs::path folder = galaxy::bench::results_folder();
    fs::create_directories(folder, error);
    std::ifstream in(NEBULA_BENCHMARK_FIXTURE, std::ios::binary);
    const std::string result{std::istreambuf_iterator<char>(in), {}};
    expect(!result.empty(), "the fixture reads");
    for (const char* name : {"benchmark-20261117T192938Z.json", "benchmark-20261116T192938Z.json"}) {
        std::ofstream(folder / name, std::ios::binary) << result;
    }

    expect(menu::open_results({}), "the results open");
    expect(soon([] { return shown().status == galaxy::render::NativeSettingsStatus::BenchmarkResults; }), "their pages read");
    int pages = shown().status_number & 0xFF;
    expect(pages == 6, "five pages and the comparison");
    expect((shown().status_number & galaxy::ui::kBenchmarkResultsExport) == 0, "the summary has nothing to export");
    for (int i = 1; i < pages; ++i) (void)menu::key(VK_RIGHT, false, {});
    galaxy::render::NativeSettingsView view = shown();
    expect(view.status_text == "TWO RUNS COMPARED" && (view.status_number & galaxy::ui::kBenchmarkResultsExport) != 0, "the comparison offers Export");

    const fs::path base = folder / "compare-20261117T192938Z-20261116T192938Z";
    expect(!fs::exists(fs::path(base).concat(".json"), error), "nothing written before it is asked for");
    (void)menu::key(VK_SPACE, true, {});
    expect((shown().status_number & galaxy::ui::kBenchmarkResultsExport) != 0, "a key still held from before asks nothing");
    (void)menu::key(galaxy::input::settings_pad::kKeyAccept, false, {});
    expect((shown().status_number & galaxy::ui::kBenchmarkResultsExported) != 0, "asked once: greyed at once");
    expect(soon([] { return shown().long_text.find("\nSAVED AS\t") != std::string::npos; }), "the page says where it is");
    expect(fs::file_size(fs::path(base).concat(".json"), error) > 1000u && fs::file_size(fs::path(base).concat(".csv"), error) > 1000u, "both files");
    const std::string once = shown().long_text;
    (void)menu::key(VK_SPACE, false, {});
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    expect(shown().long_text == once && (shown().status_number >> 8 & 0xFF) == pages - 1, "pressed again: nothing more");

    // A folder that takes no file: said on the page, and Nebula goes on.
    menu::close();
    fs::remove(fs::path(base).concat(".json"), error);
    fs::remove(fs::path(base).concat(".csv"), error);
    fs::create_directories(fs::path(base).concat(".json") / "kept", error);
    expect(menu::open_results({}) && soon([] { return (shown().status_number & 0xFF) == 6; }), "opened again");
    for (int i = 1; i < pages; ++i) (void)menu::key(VK_RIGHT, false, {});
    (void)menu::key(VK_SPACE, false, {});
    expect(soon([] { return shown().long_text.find("\nTHE FILE COULD NOT BE WRITTEN") != std::string::npos; }), "a file that cannot be written: said");
    menu::close();
    menu::finish();
    fs::remove_all(root, error);
}
}  // namespace

int main() {
    menu::set_runner({start, in_play, held});

    std::string said = run_once();
    expect(g_starts == 1 && said.empty(), "no live pause: the run starts, nothing said");

    g_held = true;
    said = run_once();
    expect(g_starts == 1, "a live pause: the run is not started");
    expect(said == "A MOD KEEPS THE GAME RUNNING", "a live pause: its reason said");

    g_held = false;
    g_start_answer = false;
    said = run_once();
    expect(g_starts == 2 && said == "COULD NOT START", "a start that fails: said");

    menu::set_runner({start, in_play, nullptr});
    g_start_answer = true;
    said = run_once();
    expect(g_starts == 3 && said.empty(), "no live pause question: the run starts");

    recommendation();
    sending();
    comparison();

    if (s_failures == 0) std::printf("benchmark menu: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
