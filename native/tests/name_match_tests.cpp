// P-204 (G8.4): names are matched by name and their whole hash, not by its low 16 bits. Two joint names whose hashes
// share their low 16 bits each find their own sound box (AudSeKeeper::getBoxEqualName, the game's own code).
#include "Game/GameAudio/AudSeKeeper.hpp"
#include "Game/Util/HashUtil.hpp"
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

    // A box named pName, as AudSeKeeperBox::add names it, with no joint or sound object.
    AudSeKeeperBox* box(const char* pName) {
        AudSeKeeperBox* const pBox = new AudSeKeeperBox();
        const size_t size = strlen(pName) + 1;
        char* const pCopy = new char[size];
        memcpy(pCopy, pName, size);
        pBox->mName = pCopy;
        pBox->mHash = MR::getHashCode(pName);
        return pBox;
    }
}  // namespace

int main() {
    // Two names whose hashes share their low 16 bits: more names than 16-bit values, so two do.
    static int sFirst[0x10000];
    memset(sFirst, -1, sizeof(sFirst));
    char a[16] = {};
    char b[16] = {};
    for (int i = 0; i <= 0x10000 && a[0] == 0; i++) {
        char name[16];
        snprintf(name, sizeof(name), "Joint%05d", i);
        const u32 hash = MR::getHashCode(name);
        int& first = sFirst[hash & 0xFFFF];
        if (first < 0) {
            first = i;
            continue;
        }
        char other[16];
        snprintf(other, sizeof(other), "Joint%05d", first);
        if (MR::getHashCode(other) != hash) {
            memcpy(a, other, sizeof(a));
            memcpy(b, name, sizeof(b));
        }
    }
    expect(a[0] != 0, "two names with the same low 16 bits of their hashes");
    printf("names %s and %s: hashes %08x and %08x\n", a, b, MR::getHashCode(a), MR::getHashCode(b));

    for (int order = 0; order < 2; order++) {
        AudSeKeeper keeper(nullptr, 2);
        keeper.mBoxes.push_back(box(order == 0 ? a : b));
        keeper.mBoxes.push_back(box(order == 0 ? b : a));
        expect(keeper.getBoxEqualName(a) == (order == 0 ? 0 : 1), "the first name finds its own box");
        expect(keeper.getBoxEqualName(b) == (order == 0 ? 1 : 0), "the second name finds its own box, not the first");
        expect(keeper.getBoxEqualName("JointNone") == -1, "a name no box has finds none");
        expect(keeper.mBoxes[0]->isEqualName(keeper.mBoxes[0]->mName, keeper.mBoxes[0]->mHash) &&
                   !keeper.mBoxes[0]->isEqualName(keeper.mBoxes[1]->mName, keeper.mBoxes[0]->mHash),
               "a box is equal to its own name only, at the same hash");
    }

    if (sFailures == 0) {
        printf("name_match_tests: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
