// The looks' choices in place of the console's own draws (Game/Render/LookChoices.hpp, W4b): the original look draws
// everything as the console did; each choice the others make is checked here.
#include "Game/Render/LookChoices.hpp"

#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}
}  // namespace

int main() {
    expect(LookChoices::reflectScreenBox(LookChoices::cOriginal), "the original look reflects him in the ice through the screen box");
    expect(LookChoices::reflectScreenBox(LookChoices::cEnhanced), "the enhanced look reflects him in the ice through the screen box");
    expect(!LookChoices::reflectScreenBox(LookChoices::cTraced), "the traced look draws no second body through a copy of the frame");
    if (failures != 0) {
        printf("look_choices_tests: %d failed\n", failures);
        return 1;
    }
    printf("look_choices_tests: all passed\n");
    return 0;
}
