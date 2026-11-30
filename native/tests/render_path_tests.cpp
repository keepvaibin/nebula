// RenderPath (R3.2a, FRAME-MODEL 2.7.3): the switch's table. Every group of step 3 is listed once with its plan-line
// name and main's default (old until its landing's proof holds); a setting gives each group its path; a material's form
// falls in one group by the first rule it meets, in the table's order.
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

    NebulaModelMatl matl(uint32_t flags, uint8_t lightMask) {
        NebulaModelMatl out;
        memset(&out, 0, sizeof(out));
        out.flags = flags;
        out.light_masks[1] = lightMask;
        return out;
    }

    NebulaModelFormEntry form(uint8_t replace, uint8_t flags, uint8_t pass) {
        NebulaModelFormEntry out;
        memset(&out, 0, sizeof(out));
        out.replace = replace;
        out.flags = flags;
        out.pass = pass;
        return out;
    }
}  // namespace

int main() {
    using namespace RenderPath;

    // The table: every group named once, found by its name, of step 3, old by default at this landing.
    for (uint32_t i = 0; i < Group_Count; i++) {
        expect(groupNamed(cGroups[i].mName) == static_cast< Group >(i), "a group is found by its own name");
        for (uint32_t j = i + 1; j < Group_Count; j++) {
            expect(strcmp(cGroups[i].mName, cGroups[j].mName) != 0, "no two groups share a name");
        }
        expect(cGroups[i].mStep == Step_Material, "step 3's ten groups are the table's");
    }
    expect(groupNamed("plain-unlit") == Group_PlainUnlit, "plain-unlit names the first group");
    expect(groupNamed("plain unlit") == Group_Count && groupNamed(nullptr) == Group_Count, "an unknown name is no group");
    expect(groupsOf(Step_Material) == (1u << Group_Count) - 1u, "step 3 holds every group");
    expect(defaultNew() == 0u, "main's defaults are all old until a group's landing");

    // A setting gives each group its path, the others old.
    Setting setting = {groupBit(Group_PlainUnlit) | groupBit(Group_Blended)};
    expect(setting.of(Group_PlainUnlit) == Path_New && setting.of(Group_Blended) == Path_New, "the named groups are new");
    expect(setting.of(Group_PlainLit) == Path_Old && setting.of(Group_FlexibleCoordinates) == Path_Old, "the rest are old");
    Setting old = {0u};
    expect(old.of(Group_PlainUnlit) == Path_Old, "an empty set is every group old");

    // The group of a form: the first rule it meets.
    const uint32_t noGx = 0u;
    expect(materialGroup(matl(0, 0), noGx, form(0, 0, 0)) == Group_PlainUnlit, "nothing set: plain unlit");
    expect(materialGroup(matl(0, 1), noGx, form(0, 0, 0)) == Group_PlainLit, "a light mask: plain lit");
    expect(materialGroup(matl(0, 0), noGx, form(0, NEBULA_FORM_LIT, 0)) == Group_PlainLit, "lit at the pixel: plain lit");
    expect(materialGroup(matl(0, 1), noGx, form(0, NEBULA_FORM_ALPHA_TEST, 0)) == Group_AlphaTested, "an alpha test before light");
    expect(materialGroup(matl(NEBULA_MATL_TRANSLUCENT, 0), noGx, form(0, NEBULA_FORM_ALPHA_TEST, 0)) == Group_Blended,
           "translucent before the alpha test");
    expect(materialGroup(matl(NEBULA_MATL_TRANSLUCENT, 0), NEBULA_MATERIAL_HAS_INDIRECT, form(0, 0, 0)) == Group_WaterIndirect,
           "an indirect stage before translucent");
    expect(materialGroup(matl(NEBULA_MATL_ON_BILLBOARD, 0), NEBULA_MATERIAL_HAS_INDIRECT, form(0, 0, 0)) == Group_Billboard,
           "a billboard before an indirect stage");
    expect(materialGroup(matl(NEBULA_MATL_ON_BILLBOARD, 0), noGx, form(1, 0, 0)) == Group_PlayerLight, "a replace mode: player light");
    expect(materialGroup(matl(0, 0), noGx, form(4, 0, 0)) == Group_PlayerLight, "the search light's modes: player light");
    expect(materialGroup(matl(0, 0), noGx, form(5, 0, 0)) == Group_ReflectionAlpha, "replace mode 5: the reflection's alpha");
    expect(materialGroup(matl(0, 0), noGx, form(0, 0, NEBULA_FORM_PASS_REFLECTION_ALPHA)) == Group_ReflectionAlpha,
           "the reflection pass");
    expect(materialGroup(matl(0, 0), noGx, form(0, 0, NEBULA_FORM_PASS_PLAYER_LIGHT)) == Group_PlayerLight, "the player light pass");
    expect(materialGroup(matl(0, 0), noGx, form(5, 0, NEBULA_FORM_PASS_FLEXIBLE_COORDINATES)) == Group_FlexibleCoordinates,
           "flexible coordinates before the reflection");
    expect(materialGroup(matl(0, 0), noGx, form(0, 0, NEBULA_FORM_PASS_PLAYER_OPACITY | NEBULA_FORM_PASS_FLEXIBLE_COORDINATES)) ==
               Group_PlayerOpacity,
           "the player's opacity first of all");

    if (sFailures != 0) {
        printf("render_path_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("render_path_tests: pass\n");
    return 0;
}
