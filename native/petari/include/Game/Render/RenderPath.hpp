#pragma once

// The switch of FRAME-MODEL 2.7.3: while a step of E3 lasts, its old and new path live side by side and each group of
// records is drawn by one of them. One table, made by R3.2a for step 3 (the material constants) and reused by R4, R5 and
// R6, which add their steps and groups: main's default per group, and what a run sets (a test run's plan line `paths`,
// tools/lumacore/luma_test.py; a player's run is main's defaults, the settings screen has no such choice). The writer of a
// record reads its group's path here and marks the record with its step's bit (NEBULA_CONSTANTS_PATH_MATERIAL for step 3),
// so the walk serves both paths without a table of its own. The last landing of a step deletes its old path, its bit and
// its groups here. Header only: native/tests/render_path_tests.cpp.

#include <stdint.h>
#include <string.h>

#include <nebula_model.h>

namespace RenderPath {
    enum Step : uint8_t {
        Step_Material = 0,  // E3 step 3: a form's constant rows from CBLK and CROW (R3.2c to R3.13)
        Step_Count
    };

    enum Group : uint8_t {
        Group_PlainUnlit = 0,
        Group_PlainLit,
        Group_AlphaTested,
        Group_Blended,
        Group_WaterIndirect,
        Group_Billboard,
        Group_PlayerLight,
        Group_ReflectionAlpha,
        Group_PlayerOpacity,
        Group_FlexibleCoordinates,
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

    // Every group of every step, by Group. A landing changes one group's default.
    static const GroupInfo cGroups[Group_Count] = {
        {Step_Material, "plain-unlit", Path_Old},
        {Step_Material, "plain-lit", Path_Old},
        {Step_Material, "alpha-tested", Path_Old},
        {Step_Material, "blended", Path_Old},
        {Step_Material, "water-indirect", Path_Old},
        {Step_Material, "billboard", Path_Old},
        {Step_Material, "player-light", Path_Old},
        {Step_Material, "reflection-alpha", Path_Old},
        {Step_Material, "player-opacity", Path_Old},
        {Step_Material, "flexible-coordinates", Path_Old},
    };

    // A group's number by its plan-line name, or Group_Count.
    inline Group groupNamed(const char* pName) {
        for (uint32_t i = 0; i < Group_Count; i++) {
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

    // Every group of `step`.
    inline Groups groupsOf(Step step) {
        Groups out = 0;
        for (uint32_t i = 0; i < Group_Count; i++) {
            if (cGroups[i].mStep == step) {
                out |= 1u << i;
            }
        }
        return out;
    }

    // The groups whose path is new by main's defaults.
    inline Groups defaultNew() {
        Groups out = 0;
        for (uint32_t i = 0; i < Group_Count; i++) {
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

    // The step-3 group of a material's form, from what the model file says of the form and its material. Its first
    // match, in this order: a replacing pass (the form's pass bits, then its replace mode: 5 the reflection's alpha,
    // 1 to 4 the player's and the search light's own values), a material on a billboard, an indirect stage (a warp
    // matrix: the cook keeps them only for a material whose indirect stages are on, NebulaModelGx.warp_count; the flag
    // NEBULA_MATERIAL_HAS_INDIRECT is set on every material, as the game's loader asks every material for its indirect
    // block), a translucent material, an alpha test, a lit channel (a light mask) or lighting at the pixel, else plain
    // unlit. R3.2b adds FORM's kind to what it reads (alpha-tested, blended, water).
    inline Group materialGroup(const NebulaModelMatl& rMatl, uint32_t warpCount, const NebulaModelFormEntry& rForm) {
        if ((rForm.pass & NEBULA_FORM_PASS_PLAYER_OPACITY) != 0) {
            return Group_PlayerOpacity;
        }
        if ((rForm.pass & NEBULA_FORM_PASS_FLEXIBLE_COORDINATES) != 0) {
            return Group_FlexibleCoordinates;
        }
        if ((rForm.pass & NEBULA_FORM_PASS_REFLECTION_ALPHA) != 0 || rForm.replace == 5) {
            return Group_ReflectionAlpha;
        }
        if ((rForm.pass & NEBULA_FORM_PASS_PLAYER_LIGHT) != 0 || rForm.replace != 0) {
            return Group_PlayerLight;
        }
        if ((rMatl.flags & NEBULA_MATL_ON_BILLBOARD) != 0) {
            return Group_Billboard;
        }
        if (warpCount != 0) {
            return Group_WaterIndirect;
        }
        if ((rMatl.flags & NEBULA_MATL_TRANSLUCENT) != 0) {
            return Group_Blended;
        }
        if ((rForm.flags & NEBULA_FORM_ALPHA_TEST) != 0) {
            return Group_AlphaTested;
        }
        const bool lightMasks = (rMatl.light_masks[0] | rMatl.light_masks[1] | rMatl.light_masks[2] | rMatl.light_masks[3]) != 0;
        if (lightMasks || (rForm.flags & NEBULA_FORM_LIT) != 0) {
            return Group_PlainLit;
        }
        return Group_PlainUnlit;
    }
}  // namespace RenderPath
