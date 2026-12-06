// SPDX-License-Identifier: GPL-3.0-only
// benchmark_menu.h's Run benchmark: asked, then Enter starts the run; a mod's live pause refuses it with its reason and
// never starts it; a start that fails says so.
#include "galaxy/ui/benchmark_menu.h"

#include "galaxy/render/render_config.h"
#include "galaxy/virtual_keys.h"

#include <cstdio>
#include <string>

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

    if (s_failures == 0) std::printf("benchmark menu: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
