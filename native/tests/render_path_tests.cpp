// RenderPath (R3.2a, FRAME-MODEL 2.7.3): the switch's table. Step 3's last landing (R3.13), step 4's (R4.9) and step 5's
// (R5.8) deleted their groups; F7 (G3.6 part 2c, the frame list's recorders) has one, `chunks`, new by main's default since G3.6's close.
#include "Game/Render/RenderPath.hpp"

#include <cstdio>
#include <cstring>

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

    expect(Step_Count == 1 && Group_Count == 1, "one step switched, with one group");
    expect(cGroups[Group_FrameChunks].mStep == Step_F7 && strcmp(cGroups[Group_FrameChunks].mName, "chunks") == 0 &&
               cGroups[Group_FrameChunks].mDefault == Path_New,
           "F7's group: chunks, new by main's default");
    expect(cGroups[Group_Count].mName[0] == '\0' &&cGroups[Group_Count].mStep == Step_Count, "the table's end after it");
    expect(groupNamed("chunks") == Group_FrameChunks, "a plan line's name finds the group");
    expect(groupNamed("one-joint") == Group_Count && groupNamed("eye-space") == Group_Count &&
               groupNamed("plain-unlit") == Group_Count && groupNamed("site-quads") == Group_Count && groupNamed("") == Group_Count &&
               groupNamed(nullptr) == Group_Count,
           "step 3's, step 4's and step 5's names went with their groups");
    expect(everyGroup() == 1u && groupsOf(Step_F7) == 1u && defaultNew() == 1u, "the sets of the groups");
    Setting setting = {groupBit(Group_FrameChunks)};
    expect(setting.of(Group_FrameChunks) == Path_New && Setting{0u}.of(Group_FrameChunks) == Path_Old, "a setting's path");

    if (sFailures != 0) {
        printf("render_path_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("render_path_tests: pass\n");
    return 0;
}
