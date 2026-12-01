// RenderPath (R3.2a, FRAME-MODEL 2.7.3): the switch's table. Step 3's last landing (R3.13) deleted its groups, so the table
// holds none until R4's first: a plan line names no group, and a list is written with no group on a new path.
#include "Game/Render/RenderPath.hpp"

#include <cstdio>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }
}  // namespace

int main() {
    using namespace RenderPath;

    expect(Group_Count == 0 && Step_Count == 0, "no step and no group is switched");
    expect(groupNamed("plain-unlit") == Group_Count && groupNamed("") == Group_Count && groupNamed(nullptr) == Group_Count,
           "every name is no group: step 3's names went with its groups");
    expect(defaultNew() == 0u, "main's defaults put no group on a new path");

    Setting setting = {defaultNew()};
    expect(setting.mNew == 0u, "a list is written with no group on a new path");

    if (sFailures != 0) {
        printf("render_path_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("render_path_tests: pass\n");
    return 0;
}
