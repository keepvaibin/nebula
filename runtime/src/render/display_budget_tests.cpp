// What the main screen leaves to the displays (galaxy/render/display_budget.h).
#include "galaxy/render/display_budget.h"

#include <iostream>

using galaxy::render::DisplayBudget;

namespace {
int failures = 0;
void check(bool good, const char* what) {
    if (!good) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

// Pictures a second one display gets beside a main screen of `main_ms` at 60 steps a second, and the most time the card
// was asked for in ten steps running.
double rate(double main_ms, double cost_ms, double& most_ms) {
    DisplayBudget budget;
    constexpr double kStep = 1000.0 / 60.0;
    double since = 0.0, window[10]{};
    unsigned drawn = 0u;
    most_ms = 0.0;
    for (unsigned step = 0u; step < 600u; ++step) {
        budget.main_step(kStep, main_ms);
        since += kStep;
        window[step % 10u] = main_ms;
        if (budget.may_draw(cost_ms, 1.0, -1.0, 1u, since, kStep)) {
            budget.drawn(cost_ms);
            window[step % 10u] += cost_ms;
            since = 0.0;
            ++drawn;
        }
        double sum = 0.0;
        for (const double ms : window) sum += ms;
        most_ms = step >= 10u ? std::max(most_ms, sum) : most_ms;
    }
    return drawn / 10.0;
}
}  // namespace

int main() {
    double most = 0.0;
    check(rate(4.0, 4.0, most) > 59.0, "a card with room draws every step");
    const double half = rate(10.0, 8.0, most);
    check(half > 35.0 && half < 45.0 && most < 170.0, "a card with some room draws as many as fit in it");
    const double full = rate(16.0, 8.0, most);
    check(full >= 3.5 && full <= 5.0, "a full card shows four pictures a second");

    DisplayBudget budget;
    for (unsigned i = 0u; i < 100u; ++i) budget.main_step(16.7, 0.0);
    check(budget.may_draw(0.0, 1.0, -1.0, 1u, 10.0, 16.7), "the first picture is drawn unmeasured");
    check(!budget.may_draw(1.0, 1.0, -1.0, 2u, 10.0, 16.7), "not while the card is behind");
    check(!budget.may_draw(1.0, 1.0, 2.0, 1u, 10.0, 16.7) && budget.may_draw(1.0, 1.0, 4.0, 1u, 10.0, 16.7), "not into the main screen's next slot");
    check(budget.may_draw(50.0, 9.0, 0.0, 5u, 250.0, 16.7), "a starved display is drawn all the same");
    check(budget.may_draw(1.0, 1.0, 1.7, 1u, 10.0, 1000.0 / 240.0) && !budget.may_draw(1.0, 1.0, 1.5, 1u, 10.0, 1000.0 / 240.0),
          "the margin is a part of a short slot");
    check(budget.may_draw(1.0, 1.0, 0.0, 3u, 10.0, DisplayBudget::kUnlimited), "an unlimited rate has no slot to miss");
    for (unsigned i = 0u; i < 2u; ++i) budget.drawn(16.0);
    check(!budget.may_draw(4.0, 1.0, 0.0, 3u, 10.0, DisplayBudget::kUnlimited), "an unlimited rate leaves the card its time too");
    check(!budget.may_draw(4.0, 1.0, -1.0, 1u, 10.0, 16.7), "no more is saved up than two steps");
    if (failures == 0) std::cout << "display budget: all pass\n";
    return failures == 0 ? 0 : 1;
}
