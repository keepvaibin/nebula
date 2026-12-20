// The settings menu's view, as the game thread asks for it each frame while the menu is open: every page shown, its rows'
// text the same on every ask, and the time an ask takes per page (P-088: the view made its page twice and the CONTROLS
// rows about twice per row), as the page opens and with a change of it waiting to be applied (its rows are then compared
// with what they were). Each page's rows are printed as one hash, so two builds' outputs show whether they made the
// same rows.
#include "galaxy/render/renderer_check.h"
#include "galaxy/render_api.h"
#include "galaxy/ui/settings_threads.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace {
std::uint64_t hash_rows(const galaxy::render::NativeSettingsView& view) {
    std::uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const std::string& text) {
        for (const unsigned char c : text) {
            h = (h ^ c) * 1099511628211ull;
        }
        h = (h ^ 0xFFu) * 1099511628211ull;
    };
    for (const galaxy::render::NativeSettingsViewRow& row : view.rows) {
        mix(row.label);
        mix(row.value);
        h = (h ^ (row.heading ? 1u : 0u) ^ (row.changes ? 2u : 0u) ^ (row.changed ? 4u : 0u)) * 1099511628211ull;
        h = (h ^ row.slider_steps ^ (static_cast<std::uint64_t>(row.slider_at) << 16u)) * 1099511628211ull;
    }
    return h;
}

// The best of five rounds' time an ask, in microseconds; `ok` false once an ask's rows differ from `rows`.
double time_asks(unsigned page, std::uint64_t rows, bool& ok) {
    constexpr int kAsks = 300;
    double best = 1e30;
    for (int round = 0; round < 5; round++) {
        const auto start = std::chrono::steady_clock::now();
        for (int ask = 0; ask < kAsks; ask++) {
            const galaxy::render::NativeSettingsView again = galaxy::render::native_settings_view();
            if (hash_rows(again) != rows) {
                std::fprintf(stderr, "native_settings_view: page %u's rows changed between asks\n", page);
                ok = false;
            }
        }
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / kAsks;
        best = us < best ? us : best;
    }
    return best;
}

// A setting of the open page turned one step, so that it waits to be applied. False where none of its rows does.
bool change_one(std::size_t rows) {
    using galaxy::render::NativeSettingsInput;
    for (std::size_t row = 0; row < rows; row++) {
        galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(row));
        for (const int step : {1, -1}) {
            galaxy::render::native_settings_input(NativeSettingsInput::Change, step);
            if (galaxy::render::native_settings_view().pending) return true;
        }
    }
    return false;
}
}  // namespace

int main(int argc, char** argv) {
    // The menu asks which renderers start by starting this program again: no answer here, and no second test.
    if (argc > 1 && std::strcmp(argv[1], galaxy::render::kRendererCheckSwitch) == 0) return 1;
    using galaxy::render::NativeSettingsInput;
    galaxy::render::native_settings_input(NativeSettingsInput::Open, 0);
    const galaxy::render::NativeSettingsView first = galaxy::render::native_settings_view();
    if (!first.open || first.pages.empty()) {
        std::fprintf(stderr, "native_settings_view: the menu did not open\n");
        return 1;
    }
    // The SYSTEM page shows the renderer check, which runs on a worker from the menu's opening and changes the page's rows
    // when it ends: its end (or its own limit) waited for, so every ask sees one state.
    for (int waited = 0; waited < 6000 && !galaxy::render::renderer_check().done; waited++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    bool ok = true;
    int waiting = 0;
    for (unsigned page = 0; page < first.pages.size(); page++) {
        galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, static_cast<int>(page));
        const galaxy::render::NativeSettingsView view = galaxy::render::native_settings_view();
        if (view.page != page || view.rows.empty()) {
            std::fprintf(stderr, "native_settings_view: page %u shows %zu rows as page %u\n", page, view.rows.size(), view.page);
            ok = false;
            continue;
        }
        const std::uint64_t rows = hash_rows(view);
        const double best = time_asks(page, rows, ok);
        std::printf("page %u %-12s %3zu rows, rows %016llx, %.1f us an ask\n", page, view.pages[page].c_str(), view.rows.size(),
                    static_cast<unsigned long long>(rows), best);
        // The pages of settings that wait for Apply: one of them changed, its row (and no heading) marked as changed.
        if (page != 0u && page != first.controls_page) continue;
        if (!change_one(view.rows.size())) {
            std::fprintf(stderr, "native_settings_view: no row of page %u waits to be applied\n", page);
            ok = false;
            continue;
        }
        const galaxy::render::NativeSettingsView changed = galaxy::render::native_settings_view();
        int marked = 0;
        for (const galaxy::render::NativeSettingsViewRow& row : changed.rows) {
            marked += row.changed ? 1 : 0;
            if (row.changed && row.heading) ok = false;
        }
        if (marked == 0) {
            std::fprintf(stderr, "native_settings_view: page %u marks no changed row\n", page);
            ok = false;
        }
        const std::uint64_t with = hash_rows(changed);
        std::printf("page %u with a change waiting: %d marked, rows %016llx, %.1f us an ask\n", page, marked, static_cast<unsigned long long>(with),
                    time_asks(page, with, ok));
        galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
        if (galaxy::render::native_settings_view().pending) {
            std::fprintf(stderr, "native_settings_view: page %u's change still waits after it was dropped\n", page);
            ok = false;
        }
        waiting++;
    }
    ok = ok && waiting == 2;
    galaxy::render::native_settings_input(NativeSettingsInput::CloseUnseen, 0);
    // As the game ends: the settings' save made and its threads joined before the program's statics go.
    galaxy::ui::finish_settings_threads(5000);
    std::printf("native_settings_view: %s\n", ok ? "every case holds" : "FAILED");
    return ok ? 0 : 1;
}
