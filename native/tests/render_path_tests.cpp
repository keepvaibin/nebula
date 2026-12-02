// RenderPath (R3.2a, FRAME-MODEL 2.7.3): the switch's table. Step 3's groups went at R3.13; step 4's (R4.0) are the families
// of draw sites, each named as a plan line names it, each by the old path until its landing sets its default.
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

    expect(Step_Count == 1 && Group_Count == 7, "one step is switched, in seven groups");
    const char* const names[] = {"site-quads", "site-strips", "site-shadows", "site-particles", "site-wide", "site-chosen", "site-2d"};
    for (uint32_t i = 0; i < Group_Count; i++) {
        expect(groupNamed(names[i]) == static_cast< Group >(i), "each group is found by its plan-line name");
        expect(strcmp(cGroups[i].mName, names[i]) == 0 && cGroups[i].mStep == Step_Sites, "each group is step 4's");
    }
    expect(cGroups[Group_Count].mName[0] == '\0', "the table ends at the entry of no name");
    expect(groupNamed("plain-unlit") == Group_Count && groupNamed("") == Group_Count && groupNamed(nullptr) == Group_Count,
           "step 3's names and no name are no group");
    expect(everyGroup() == 0x7Fu && groupsOf(Step_Sites) == 0x7Fu && groupsOf(Step_Count) == 0u, "every group is step 4's");

    // The defaults the landings have set: the index patterns (quads and fans, strips), the shadows (R4.3), the particles
    // (R4.4), the widened lines (R4.5) and the 2-D sites (R4.6) on the new path, the other groups by the old path until
    // their own landing.
    const Groups landed = groupBit(Group_SiteQuads) | groupBit(Group_SiteStrips) | groupBit(Group_SiteShadows) |
                          groupBit(Group_SiteParticles) | groupBit(Group_SiteWide) | groupBit(Group_Site2D);
    expect(defaultNew() == landed, "main's defaults are the landed groups' alone");

    Setting setting = {defaultNew() | groupBit(Group_SiteStrips)};
    expect(setting.of(Group_SiteStrips) == Path_New && setting.of(Group_SiteShadows) == ((landed & groupBit(Group_SiteShadows)) != 0u ? Path_New : Path_Old),
           "a run's setting puts its named group on the new path and leaves the others at their default");
    Setting old = {0u};
    expect(old.of(Group_SiteQuads) == Path_Old, "`paths old` draws every group by the old path");

    if (sFailures != 0) {
        printf("render_path_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("render_path_tests: pass\n");
    return 0;
}
