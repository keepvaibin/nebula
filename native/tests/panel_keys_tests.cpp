// A mods' corner panel's key hints (NebulaPanelKeys.hpp, MODQA-023): the forms the game takes, an action of the
// panel's own mod and one naming another mod (a kit's panel drawn for the mod that asked it), and what it refuses.
#include "Game/Screen/NebulaPanelKeys.hpp"

#include <cstdio>
#include <cstring>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s\n", pWhat);
        }
    }

    bool same(const char* p, unsigned length, const char* pWant) {
        return std::strlen(pWant) == length && std::strncmp(p, pWant, length) == 0;
    }
}  // namespace

int main() {
    using NebulaPanelKeys::valid;
    expect(valid("key:f5"), "a key");
    expect(valid("key:w,key:a,mouse:middle"), "several items");
    expect(valid("action:fc_forward"), "an action of the panel's own mod");
    expect(valid("action:lumakit-dev-toolkit/fc_forward"), "an action of a mod named");
    expect(valid("action:qa.pack+qa.member/go,key:f7"), "an action of a pack's member, then a key");
    expect(!valid(""), "nothing");
    expect(!valid("key:F5"), "upper case");
    expect(!valid("action:/go"), "a mod named by nothing");
    expect(!valid("action:mod/"), "an action with no key");
    expect(!valid("action:a/b/c"), "two mods");
    expect(!valid("action:+pack/go"), "a member key starting with +");
    expect(!valid("key:a/b"), "a key naming a mod");
    expect(!valid("action:go,"), "a comma at the end");
    expect(!valid("button:a"), "another kind");
    // ui 1.5: raw pad inputs and chords.
    expect(valid("pad:a"), "a pad input");
    expect(valid("pad:dpad_up,pad:z"), "pad inputs");
    expect(valid("minus+plus"), "a bare chord");
    expect(valid("key:lctrl+key:f5"), "a key chord");
    expect(valid("pad:z+pad:a,mouse:left"), "a pad chord then a button");
    expect(valid("action:qa.pack+qa.member/go+key:f7"), "a member's action in a chord");
    expect(valid("action:go+plus"), "an action and a pad input");
    expect(valid("a+b+c+z"), "four parts");
    expect(!valid("a+b+c+z+plus"), "five parts");
    expect(!valid("plus"), "a bare input alone");
    expect(!valid("pad:x"), "no such input");
    expect(!valid("pad:a+"), "a chord with no end");
    expect(!valid("+pad:a"), "a chord with no start");
    expect(!valid("a++b"), "two joins");
    expect(!valid("minus+turbo"), "no such bare input");

    const char* const pOwn = "fc_forward";
    const NebulaPanelKeys::Action own = NebulaPanelKeys::action(pOwn, 10);
    expect(own.modLength == 0 && same(own.pKey, own.keyLength, "fc_forward"), "an own action names no mod");
    const char* const pNamed = "lumakit-dev-toolkit/fc_forward";
    const NebulaPanelKeys::Action named = NebulaPanelKeys::action(pNamed, 30);
    expect(same(named.pMod, named.modLength, "lumakit-dev-toolkit") && same(named.pKey, named.keyLength, "fc_forward"),
           "a named action splits into its mod and key");

    if (sFailures != 0) {
        std::fprintf(stderr, "panel keys: %d failed\n", sFailures);
        return 1;
    }
    std::puts("panel keys tests passed");
    return 0;
}
