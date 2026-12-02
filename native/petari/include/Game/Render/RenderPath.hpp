#pragma once

// The switch of FRAME-MODEL 2.7.3: while a step of E3 lasts, its old and new path live side by side and each group of
// records is drawn by one of them. One table, made by R3.2a for step 3 (the material constants) and kept for R4, R5 and
// R6, which add their steps and groups: main's default per group, and what a run sets (a test run's plan line `paths`,
// tools/lumacore/luma_test.py; a player's run is main's defaults, the settings screen has no such choice). The writer of a
// record reads its group's path here and marks the record with its step's bit (NebulaFrameConstants.flags), so the walk
// serves both paths without a table of its own. The last landing of a step deletes its old path, its bit and its groups
// here: step 3's went at R3.13. Step 4 (R4, FRAME-MODEL 2.12): the families of draw sites, made by R4.0; each group's
// landing sets its own default. Header only: native/tests/render_path_tests.cpp.

#include <stdint.h>
#include <string.h>

namespace RenderPath {
    enum Step : uint8_t {
        Step_Sites,  // step 4: the site draws as records made once
        Step_Count
    };

    // Step 4's groups (FRAME-MODEL 2.7.3). A site's fixed index pattern follows its primitive's group (quads and fans:
    // SiteQuads; strips and lists: SiteStrips; lines and points: SiteWide); a family's own records follow its family's.
    enum Group : uint8_t {
        Group_SiteQuads,      // quads, then fans (R4.1)
        Group_SiteStrips,     // strips (R4.2)
        Group_SiteShadows,    // shadow volumes and surfaces (R4.3)
        Group_SiteParticles,  // particles (R4.4)
        Group_SiteWide,       // widened lines and points (R4.5)
        Group_SiteChosen,     // the three sites that choose their primitive as they run
        Group_Site2D,         // 2-D gauges and glows (R4.6)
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
        {Step_Sites, "site-quads", Path_New},   // the index patterns, the snow tile (R4.0, R4.1)
        {Step_Sites, "site-strips", Path_New},  // the index patterns (R4.0, R4.2)
        {Step_Sites, "site-shadows", Path_New},  // the volume's one draw, the surface meshes (R4.3)
        {Step_Sites, "site-particles", Path_New},  // the shapes built by the vertex stage (R4.4)
        {Step_Sites, "site-wide", Path_New},       // the lines as shapes, the snow's flakes facing the view (R4.5)
        {Step_Sites, "site-chosen", Path_Old},
        {Step_Sites, "site-2d", Path_New},          // the kept squares, the kept strips (R4.6)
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
