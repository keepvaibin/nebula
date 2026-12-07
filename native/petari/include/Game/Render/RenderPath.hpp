#pragma once

// The switch of FRAME-MODEL 2.7.3: while a step of E3 lasts, its old and new path live side by side and each group of
// records is drawn by one of them. One table, made by R3.2a for step 3 (the material constants) and kept for R4, R5 and
// R6, which add their steps and groups: main's default per group, and what a run sets (a test run's plan line `paths`,
// tools/lumacore/luma_test.py; a player's run is main's defaults, the settings screen has no such choice). The writer of a
// record reads its group's path here and marks the record with its step's bit (NebulaFrameConstants.flags, or a block's
// flag), so the walk serves both paths without a table of its own. The last landing of a
// step deletes its old path, its bit and its groups here: step 3's went at R3.13, step 4's (the draw sites) at R4.9 and
// step 5's (the poses and matrices on the graphics card) at R5.8. F7, the frame list's recorders (G3.6 part 2c, FRAME-MODEL
// 2.17), switches the group `chunks`: each draw category run recorded by its own list writer and joined in order, new by
// main's default since G3.6's close; the one writer's path stays as the reference that native/tests/frame_chunks_tests.cpp
// and a test run's `paths` compare against (the step's card states no deletion).
// Header only: native/tests/render_path_tests.cpp.

#include <stdint.h>
#include <string.h>

namespace RenderPath {
    enum Step : uint8_t {
        Step_F7 = 0,  // the frame list's recorders (G3.6 part 2c)
        Step_Count
    };

    enum Group : uint8_t {
        Group_FrameChunks = 0,  // "chunks": the category runs recorded by their own writers, joined
        Group_Count
    };

    enum Path : uint8_t {
        Path_Old = 0,
        Path_New = 1,
    };

    struct GroupInfo {
        Step mStep;
        const char* mName;  // as a plan line names it
        Path mDefault;      // main's default: "new" once the group's landing has proved it
    };

    // Every group of every step, by Group. A landing changes one group's default. The one entry past the groups (a name
    // of no characters) is the table's end: an array of no entries is not C++, and the loops below stop at it.
    static const GroupInfo cGroups[Group_Count + 1] = {
        {Step_F7, "chunks", Path_New},
        {Step_Count, "", Path_Old},
    };

    // A group's number by its plan-line name, or Group_Count.
    inline Group groupNamed(const char* pName) {
        for (uint32_t i = 0; cGroups[i].mName[0] != '\0'; i++) {
            if (pName != nullptr && strcmp(pName, cGroups[i].mName) == 0) {
                return static_cast< Group >(i);
            }
        }
        return Group_Count;
    }

    // A set of groups, one bit each.
    typedef uint32_t Groups;
    static_assert(Group_Count <= 32, "a set of groups is one word");

    inline Groups groupBit(Group group) {
        return 1u << group;
    }

    // Every group.
    inline Groups everyGroup() {
        Groups out = 0;
        for (uint32_t i = 0; cGroups[i].mName[0] != '\0'; i++) {
            out |= 1u << i;
        }
        return out;
    }

    // Every group of `step`.
    inline Groups groupsOf(Step step) {
        Groups out = 0;
        for (uint32_t i = 0; cGroups[i].mName[0] != '\0'; i++) {
            if (cGroups[i].mStep == step) {
                out |= 1u << i;
            }
        }
        return out;
    }

    // The groups whose path is new by main's defaults.
    inline Groups defaultNew() {
        Groups out = 0;
        for (uint32_t i = 0; cGroups[i].mName[0] != '\0'; i++) {
            if (cGroups[i].mDefault == Path_New) {
                out |= 1u << i;
            }
        }
        return out;
    }

    // What a list is written with: the groups on the new path. A run's list is main's defaults, or what its plan line
    // sets for the whole run (`paths old`, `paths new [groups]`: the gate's second run of the stops, FRAME-MODEL 2.7.4).
    struct Setting {
        Groups mNew;

        Path of(Group group) const {
            return (mNew & groupBit(group)) != 0 ? Path_New : Path_Old;
        }
    };
}  // namespace RenderPath
