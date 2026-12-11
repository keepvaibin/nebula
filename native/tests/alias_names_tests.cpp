// A pack member's kinds by the name its stage files place (LumaAliasNames.hpp, MODQA-045): "<mod id>/<name>" finds the
// member's "<pack id>+<mod id>/<name>", and nothing else.
#include "Game/System/LumaAliasNames.hpp"

#include <cstdio>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s\n", pWhat);
        }
    }
}  // namespace

int main() {
    using LumaAliasNames::memberAliasOf;
    expect(memberAliasOf("qa.packnpc+luma-keeper/LumaKeeper", "luma-keeper/LumaKeeper"), "a pack member's kind by its own id");
    expect(memberAliasOf("qa.packnpc+luma-keeper/LumaKeeper", "LUMA-KEEPER/lumakeeper"), "case ignored, as the class table does");
    expect(memberAliasOf("p+keeper/Ring_Sphere", "keeper/Ring_Sphere"), "an area's shape (a name with its shape's end)");
    expect(memberAliasOf("p+keeper/a/b", "keeper/a/b"), "a name with a slash in its own part");
    expect(!memberAliasOf("luma-keeper/LumaKeeper", "luma-keeper/LumaKeeper"), "the same name is no member's (the exact lookup has it)");
    expect(!memberAliasOf("qa.packnpc+luma-keeper/LumaKeeper", "qa.packnpc+luma-keeper/LumaKeeper"), "a member's full name is exact");
    expect(!memberAliasOf("+luma-keeper/LumaKeeper", "luma-keeper/LumaKeeper"), "no pack id");
    expect(!memberAliasOf("a+b+luma-keeper/LumaKeeper", "luma-keeper/LumaKeeper"), "a pack id with '+'");
    expect(!memberAliasOf("a/b+luma-keeper/LumaKeeper", "luma-keeper/LumaKeeper"), "a pack id with '/'");
    expect(!memberAliasOf("qa.packnpc-luma-keeper/LumaKeeper", "luma-keeper/LumaKeeper"), "no '+' before the mod id");
    expect(!memberAliasOf("qa.packnpc+other-keeper/LumaKeeper", "keeper/LumaKeeper"), "another mod whose id ends the same");
    expect(!memberAliasOf("qa.packnpc+luma-keeper/LumaKeeper2", "luma-keeper/LumaKeeper"), "another kind");
    expect(!memberAliasOf("qa.packnpc+luma-keeper/LumaKeeper", "b+luma-keeper/LumaKeeper"), "a name that is a member's");
    expect(!memberAliasOf("qa.packnpc+LumaKeeper", "LumaKeeper"), "a name naming no mod");
    expect(!memberAliasOf("p+/LumaKeeper", "/LumaKeeper"), "a mod named by nothing");
    expect(!memberAliasOf("p+keeper/", "keeper/"), "a kind named by nothing");
    expect(!memberAliasOf(nullptr, "keeper/a") && !memberAliasOf("p+keeper/a", nullptr), "null");
    if (sFailures != 0) {
        std::fprintf(stderr, "alias names tests FAILED (%d)\n", sFailures);
        return 1;
    }
    std::puts("alias names tests passed");
    return 0;
}
