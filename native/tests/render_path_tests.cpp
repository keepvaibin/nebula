// RenderPath (R3.2a, FRAME-MODEL 2.7.3): the switch's table. Step 3's last landing (R3.13), step 4's (R4.9) and step 5's
// (R5.8) deleted their groups: the table is empty until a later step adds its own, and a plan line's names find none.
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

    expect(Step_Count == 0 && Group_Count == 0, "no step is switched");
    expect(cGroups[0].mName[0] == '\0' && cGroups[0].mStep == Step_Count, "the table holds its end alone");
    expect(groupNamed("one-joint") == Group_Count && groupNamed("eye-space") == Group_Count &&
               groupNamed("plain-unlit") == Group_Count && groupNamed("site-quads") == Group_Count && groupNamed("") == Group_Count &&
               groupNamed(nullptr) == Group_Count,
           "step 3's, step 4's and step 5's names went with their groups");
    expect(everyGroup() == 0u && defaultNew() == 0u, "a set of the groups is empty");

    if (sFailures != 0) {
        printf("render_path_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("render_path_tests: pass\n");
    return 0;
}
