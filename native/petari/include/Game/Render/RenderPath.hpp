#pragma once

// The switch of FRAME-MODEL 2.7.3: while a step of E3 lasts, its old and new path live side by side and each group of
// records is drawn by one of them. One table, made by R3.2a for step 3 (the material constants) and kept for R4, R5 and
// R6, which add their steps and groups: main's default per group, and what a run sets (a test run's plan line `paths`,
// tools/lumacore/luma_test.py; a player's run is main's defaults, the settings screen has no such choice). The writer of a
// record reads its group's path here and marks the record with its step's bit (NebulaFrameConstants.flags; step 5's is
// NEBULA_BLOCK_GPU_ROWS on the block), so the walk serves both paths without a table of its own. The last landing of a
// step deletes its old path, its bit and its groups here: step 3's went at R3.13 and step 4's (the draw sites) at R4.9.
// Step 5 (R5, the poses and matrices on the graphics card) holds its groups until R5.8.
// Header only: native/tests/render_path_tests.cpp.

#include <stdint.h>
#include <string.h>

namespace RenderPath {
    enum Step : uint8_t {
        Step_Poses,  // step 5: a block's rows made by the compose pass (R5)
        Step_Count
    };

    enum Group : uint8_t {
        Group_OneJoint,     // R5.1: a block of one joint
        Group_RigidJoints,  // R5.2: a block of many joints, each draw taking one
        Group_Weighted,     // R5.3: a block whose draws mix joints (envelopes)
        Group_Billboard,    // R5.4: a model with billboard joints, or a block in calc mode 1 (the view in its joints)
        Group_CalcMode2,    // R5.5: a block in calc mode 2 (a camera's base under its joints)
        Group_EyeSpace,     // R5.6: a block whose joints are in the eye's space (no camera)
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
        {Step_Poses, "one-joint", Path_Old},
        {Step_Poses, "rigid-joints", Path_Old},
        {Step_Poses, "weighted", Path_Old},
        {Step_Poses, "billboard", Path_Old},
        {Step_Poses, "calc-mode-2", Path_Old},
        {Step_Poses, "eye-space", Path_Old},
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

    // A pose block's group of step 5, by where its joints are (the eye's space, a calc mode), then its model's kind.
    inline Group poseGroup(uint32_t jointCount, bool weighted, bool billboard, uint32_t calcMode, bool eyeSpace) {
        if (eyeSpace) {
            return Group_EyeSpace;
        }
        if (calcMode == 2) {
            return Group_CalcMode2;
        }
        if (billboard || calcMode == 1) {
            return Group_Billboard;
        }
        if (weighted) {
            return Group_Weighted;
        }
        return jointCount == 1 ? Group_OneJoint : Group_RigidJoints;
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
