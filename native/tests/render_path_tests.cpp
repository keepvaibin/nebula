// RenderPath (R3.2a, FRAME-MODEL 2.7.3): the switch's table. Step 3's last landing (R3.13) and step 4's (R4.9) deleted their
// groups; step 5's (R5) are in it until R5.8: a plan line names them, and main's defaults keep each on the old path until
// its landing proves the new one.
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

    expect(Step_Count == 1 && Group_Count == 6, "step 5 alone is switched, with its groups");
    expect(groupNamed("one-joint") == Group_OneJoint && groupNamed("rigid-joints") == Group_RigidJoints &&
               groupNamed("weighted") == Group_Weighted && groupNamed("billboard") == Group_Billboard &&
               groupNamed("calc-mode-2") == Group_CalcMode2 && groupNamed("eye-space") == Group_EyeSpace,
           "a plan line names step 5's groups");
    for (uint32_t g = 0; g < Group_Count; g++) {
        expect(cGroups[g].mStep == Step_Poses, "every group is step 5's");
    }
    expect(groupNamed("plain-unlit") == Group_Count && groupNamed("site-quads") == Group_Count && groupNamed("") == Group_Count &&
               groupNamed(nullptr) == Group_Count,
           "step 3's and step 4's names went with their groups");
    expect(groupsOf(Step_Poses) == everyGroup() && everyGroup() == 63u, "every group is step 5's");
    expect(poseGroup(1, false, false, 0, false) == Group_OneJoint && poseGroup(7, false, false, 0, false) == Group_RigidJoints,
           "a block of plain joints is one-joint or rigid-joints by its count");
    expect(poseGroup(7, true, false, 0, false) == Group_Weighted, "a model with envelopes is weighted");
    expect(poseGroup(1, false, true, 0, false) == Group_Billboard && poseGroup(7, true, false, 1, false) == Group_Billboard,
           "a billboard model and a calc-mode-1 block are billboard");
    expect(poseGroup(1, false, false, 2, false) == Group_CalcMode2 && poseGroup(7, true, true, 2, false) == Group_CalcMode2,
           "a calc-mode-2 block is calc-mode-2 whatever its model");
    expect(poseGroup(1, false, false, 0, true) == Group_EyeSpace && poseGroup(7, true, true, 2, true) == Group_EyeSpace,
           "a block in the eye's space is eye-space whatever its model and calc mode");
    expect(defaultNew() == 0u, "main's defaults keep every group on the old path");

    Setting setting = {defaultNew()};
    expect(setting.of(Group_OneJoint) == Path_Old && setting.of(Group_Billboard) == Path_Old,
           "a list is written with every group on the old path by default");
    setting.mNew = groupBit(Group_Weighted);
    expect(setting.of(Group_Weighted) == Path_New && setting.of(Group_OneJoint) == Path_Old,
           "`paths new weighted` puts that group alone on the new path");

    if (sFailures != 0) {
        printf("render_path_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("render_path_tests: pass\n");
    return 0;
}
