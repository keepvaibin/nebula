// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ray tracing turned on in the settings menu with and without its denoiser's plug-in (NVIDIA NRD, galaxy/nrd_library.h), as a
// player does it: the look stepped to Ray traced and Apply pressed. A server on 127.0.0.1 stands in the release's place and a
// folder of the test's in the player's. Without the plug-in Apply asks and waits whole: "Not now", no connection and a changed
// archive leave everything as it was; the download goes on with the Apply and asks for the restart.
#include "../test_file_server.h"

#include "galaxy/launch_args.h"
#include "galaxy/nrd_library.h"
#include "galaxy/render/host_window_win32.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/renderer_check.h"
#include "galaxy/render_api.h"
#include "galaxy/sha256.h"
#include "galaxy/ui/settings_threads.h"
#include "galaxy/vendor_download.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

namespace {

namespace render = galaxy::render;
namespace vd = galaxy::vendor_download;
using render::Look;
using render::NativeSettingsInput;
using Status = render::NativeSettingsStatus;

int failures = 0;
const char* at = "";
void check(bool holds, const char* what) {
    if (holds) return;
    std::printf("FAILED: %s: %s\n", at, what);
    ++failures;
}

void put(std::string& to, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) to += static_cast<char>(value >> (8 * i));
}

// The plug-in's archive with stand-ins for its three files, stored as they are.
struct Archive {
    std::string bytes, directory;
    vd::detail::TestRelease release;
    void add(const char* name, const std::string& data) {
        const std::uint32_t offset = static_cast<std::uint32_t>(bytes.size());
        const std::uint32_t size = static_cast<std::uint32_t>(data.size());
        const std::string entry = name;
        put(bytes, 0x04034B50u, 4), put(bytes, 20u, 2), put(bytes, 0u, 2), put(bytes, 0u, 2), put(bytes, 0u, 4), put(bytes, 0u, 4);
        put(bytes, size, 4), put(bytes, size, 4), put(bytes, static_cast<std::uint32_t>(entry.size()), 2), put(bytes, 0u, 2);
        bytes += entry + data;
        put(directory, 0x02014B50u, 4), put(directory, 20u, 2), put(directory, 20u, 2), put(directory, 0u, 2), put(directory, 0u, 2);
        put(directory, 0u, 4), put(directory, 0u, 4), put(directory, size, 4), put(directory, size, 4);
        put(directory, static_cast<std::uint32_t>(entry.size()), 2), put(directory, 0u, 2), put(directory, 0u, 2), put(directory, 0u, 2);
        put(directory, 0u, 2), put(directory, 0u, 4), put(directory, offset, 4);
        directory += entry;
        galaxy::Sha256 hash;
        hash.update(data.data(), data.size());
        release.parts.push_back({name, name, hash.hex(), data.size(), data.size(), vd::Feature::NrdDenoiser});
    }
    void close() {
        const std::uint32_t offset = static_cast<std::uint32_t>(bytes.size());
        const std::uint32_t count = static_cast<std::uint32_t>(release.parts.size());
        bytes += directory;
        put(bytes, 0x06054B50u, 4), put(bytes, 0u, 4), put(bytes, count, 2), put(bytes, count, 2);
        put(bytes, static_cast<std::uint32_t>(directory.size()), 4), put(bytes, offset, 4), put(bytes, 0u, 2);
        release.archive_size = bytes.size();
        release.license_entry = "NRD-LICENSE.txt";
    }
};

render::NativeSettingsView view() {
    render::host_window::native_settings_present();  // the drawn frame follows a download
    return render::native_settings_view();
}
void press(NativeSettingsInput input, int arg = 0) { render::native_settings_input(input, arg); }

// The menu's frames until `done`, ten seconds at most.
template <typename Done>
bool wait_for(Done done) {
    for (int i = 0; i < 2000; ++i) {
        if (done(view())) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

void open_graphics() {
    press(NativeSettingsInput::Open);
    const render::NativeSettingsView now = view();
    for (std::size_t page = 0; page < now.pages.size(); ++page) {
        if (now.pages[page] == "GRAPHICS") press(NativeSettingsInput::SelectPage, static_cast<int>(page));
    }
}
std::string value_of(const char* label) {
    for (const render::NativeSettingsViewRow& row : view().rows) {
        if (!row.heading && row.label == label) return row.value;
    }
    return {};
}
void step(const char* label, int delta) {
    const render::NativeSettingsView now = view();
    for (std::size_t row = 0; row < now.rows.size(); ++row) {
        if (now.rows[row].heading || now.rows[row].label != label) continue;
        press(NativeSettingsInput::SelectRow, static_cast<int>(row));
        press(NativeSettingsInput::Change, delta);
        return;
    }
    check(false, "the row is on the page");
}
void choose_ray_tracing() {
    for (int i = 0; i < 3; ++i) step("LOOK", 1);
    check(value_of("LOOK") == "RAY TRACED", "the look is stepped to Ray traced");
}

Look live_look() { return render::get_render_config_chosen().chosen.look; }
std::string settings_file() {
    std::ifstream in(render::render_config_file(), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
bool file_asks_for_ray_tracing() { return settings_file().find("ray_traced") != std::string::npos; }
// An Apply's end: its files are written on the settings' own thread.
bool applied(Look look) {
    return wait_for([look](const render::NativeSettingsView&) { return live_look() == look; });
}

}  // namespace

int main(int argc, char** argv) {
    // The menu asks which renderers start by starting this program again: no answer here, and no second test.
    if (argc > 1 && std::strcmp(argv[1], render::kRendererCheckSwitch) == 0) return 1;
    if (galaxy::nrd_package() == nullptr) return 0;

    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("nebula-denoiser-tests-" + std::to_string(galaxy::current_process_id()));
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root);
    galaxy::g_launch_args.data = root;
    const std::string library_name = galaxy::nrd_package()->files[0].name;
    const std::filesystem::path library = galaxy::nrd_download_directory() / library_name;

    Archive archive;
    archive.add("NRD-LICENSE.txt", "NVIDIA's terms.\n");
    archive.add("NOTICE-NVIDIA.txt", "The notice.\n");
    archive.add(library_name.c_str(), std::string(200000u, 'n'));
    archive.close();
    galaxy::test::FileServer server(archive.bytes);
    archive.release.url = server.url();
    vd::detail::use_for_test(vd::Package::Nrd, archive.release, {});
    vd::detail::set_waits_for_test({1u, 1u});
    vd::detail::set_online_for_test([] { return true; });
    render::set_ray_tracing_offered(true);

    at = "without the plug-in";
    open_graphics();
    check(view().status != Status::DenoiserAsk, "the menu opens with no question while nothing asks for ray tracing");
    const Look before = live_look();
    check(before != Look::RayTraced, "the test starts without ray tracing");
    step("SHARPENING", 1);
    choose_ray_tracing();
    const std::string sharpening = value_of("SHARPENING");
    const auto live_sharpness = render::get_render_config_chosen().sharpness;
    press(NativeSettingsInput::Apply);
    check(view().status == Status::DenoiserAsk && view().status_number == 1, "Apply asks for the download, 1 MB");
    check(live_look() == before && !file_asks_for_ray_tracing(), "and nothing is applied before the answer");

    at = "its licence";
    press(NativeSettingsInput::Revert);
    check(view().status == Status::License, "the licence opens");
    check(wait_for([](const render::NativeSettingsView& now) { return now.status_number == 1; }) && view().long_text == "NVIDIA's terms.",
          "and is NVIDIA's, from the archive");
    press(NativeSettingsInput::Close);
    check(view().status == Status::DenoiserAsk, "back to the question");

    at = "Not now";
    press(NativeSettingsInput::Close);
    check(view().status == Status::Pending && view().open, "the question goes and the menu stays");
    check(live_look() == before && value_of("LOOK") != "RAY TRACED", "the look is what it was");
    check(value_of("SHARPENING") == sharpening && render::get_render_config_chosen().sharpness == live_sharpness,
          "the player's other change stays on the page, not applied");

    const auto refuse = [&](int number) {
        choose_ray_tracing();
        press(NativeSettingsInput::Apply);
        check(view().status == Status::DenoiserAsk, "Apply asks again");
        press(NativeSettingsInput::Apply);
        check(wait_for([](const render::NativeSettingsView& now) { return now.status == Status::DenoiserNotInstalled; }), "the player is told");
        check(view().status_number == number, "with the reason");
        check(live_look() == before && !file_asks_for_ray_tracing() && value_of("LOOK") != "RAY TRACED" && !std::filesystem::exists(library),
              "nothing is applied and nothing of the plug-in stays");
        press(NativeSettingsInput::Apply);
        check(view().status == Status::Pending, "OK closes it");
    };
    at = "no internet connection";
    vd::detail::set_online_for_test([] { return false; });
    const unsigned requests = server.requests();
    refuse(1);
    check(server.requests() == requests, "no server was asked");
    vd::detail::set_online_for_test([] { return true; });

    at = "a changed archive";
    std::string changed = archive.bytes;
    changed[changed.find(std::string(1000u, 'n')) + 500u] = 'x';
    server.hold(changed);
    refuse(0);
    server.hold(archive.bytes);

    at = "the download";
    choose_ray_tracing();
    press(NativeSettingsInput::Apply);
    press(NativeSettingsInput::Apply);
    check(wait_for([](const render::NativeSettingsView& now) { return now.status == Status::DenoiserRestart; }), "it ends with the question to restart");
    check(std::filesystem::exists(library) && vd::nrd_installed(), "the plug-in is in the player's folder");
    check(live_look() == Look::RayTraced && file_asks_for_ray_tracing(), "the Apply went on: the next start is ray traced");
    check(render::get_render_config_chosen().sharpness != live_sharpness, "with the other change");
    press(NativeSettingsInput::Close);
    check(view().status != Status::DenoiserRestart, "Later closes the question");
    press(NativeSettingsInput::Close);

    at = "with the plug-in";
    open_graphics();
    check(view().status != Status::DenoiserAsk, "the menu opens with no question");
    step("LOOK", -1);
    press(NativeSettingsInput::Apply);
    check(applied(Look::Enhanced), "ray tracing off is applied");
    press(NativeSettingsInput::Close);

    at = "settings that ask for ray tracing, the plug-in gone";
    open_graphics();
    choose_ray_tracing();
    press(NativeSettingsInput::Apply);
    check(applied(Look::RayTraced), "ray tracing on again asks for no download");
    check(wait_for([](const render::NativeSettingsView& now) { return now.status == Status::DenoiserRestart; }), "and for the restart it still needs");
    const HWND window = CreateWindowExW(0u, L"STATIC", L"", 0u, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    render::host_window::settings_window.store(reinterpret_cast<std::uintptr_t>(window));
    press(NativeSettingsInput::Apply);
    MSG message{};
    check(render::host_window::restart_wanted() == static_cast<int>(render::host_window::Restart::Start) &&
              PeekMessageW(&message, window, WM_CLOSE, WM_CLOSE, PM_REMOVE) != FALSE,
          "Restart closes the window and starts the game again");
    render::host_window::settings_window.store(0u);
    DestroyWindow(window);
    while (view().open) press(NativeSettingsInput::Close);
    std::filesystem::remove(library);
    open_graphics();
    check(view().status == Status::DenoiserAsk, "the menu asks as it opens");
    press(NativeSettingsInput::Close);
    check(live_look() == Look::RayTraced, "and Not now leaves the settings");
    press(NativeSettingsInput::Close);
    open_graphics();
    check(view().status != Status::DenoiserAsk, "it asks once a session");

    while (view().open) press(NativeSettingsInput::Close);
    // As the game ends: the settings' save made and its threads joined before the program's statics go.
    galaxy::ui::finish_settings_threads(5000);
    server.stop();
    std::filesystem::remove_all(root, error);
    std::printf("native_settings_denoiser: %s\n", failures == 0 ? "every case holds" : "FAILED");
    return failures == 0 ? 0 : 1;
}
