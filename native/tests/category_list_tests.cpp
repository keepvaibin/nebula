// SPDX-License-Identifier: GPL-3.0-only
// A category's run (NameObjCategoryList::execute, P-265): it walks its list by index, and an add or remove made during
// the run waits for the run's end, then is made in the order made. Before, a removal at the cursor skipped the last object
// for the pass, and an add that grew the list left the run's cursor in the freed block.
#include "Game/NameObj/NameObjCategoryList.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/System/LumaPlayer.hpp"

#include <new>
#include <stdio.h>
#include <string.h>

// What the list calls past its own file: the objects' base, the arena's lookup and the frame's draw slots.
NameObj::NameObj(const char* pName)
    : mName(pName), mMovementFlag(0), mLumaClass(0), mExecutorIdx(-1), mDrawSlot(0), mMotionEpoch(0), mDrawBufferPlace(-1),
      mNameHolder(nullptr), mHolderPlace(-1) {
    mListPlace[0] = mListPlace[1] = mListPlace[2] = -1;
}
NameObj::~NameObj() {
}
void NameObj::init(const TableIter&) {
}
void NameObj::initAfterPlacement() {
}
void NameObj::movement() {
}
void NameObj::draw() const {
}
void NameObj::calcAnim() {
}
void NameObj::calcViewAndEntry() {
}
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
void* operator new[](size_t size, NebulaArena*, int) {
    return ::operator new[](size);
}
namespace Frame {
    u32 newSlot() {
        return 1;
    }
    void setObject(u32, u32) {
    }
}  // namespace Frame

namespace {
    // A mod's extra player, and the object that holds it.
    u32 sExtras;
    const NameObj* sHolder;
    MarioActor* sActing;
    MarioActor* const cExtra = reinterpret_cast< MarioActor* >(0x40);
}  // namespace
namespace luma::player {
    u32 count() {
        return sExtras;
    }
    MarioActor* heldBy(const NameObj* pObj) {
        return pObj == sHolder ? cExtra : nullptr;
    }
}  // namespace luma::player
namespace MarioAccess {
    ActingPlayer::ActingPlayer(MarioActor* pExtra) : mBefore(sActing), mChannelBefore(0) {
        sActing = pExtra;
    }
    ActingPlayer::~ActingPlayer() {
        sActing = mChannelBefore == 0 ? mBefore : nullptr;
    }
}  // namespace MarioAccess

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    NameObjCategoryList* sList;
    char sRan[64];
    int sRanCount;

    // An object that notes its run and may change the list as it runs.
    class Probe : public NameObj {
    public:
        explicit Probe(char id) : NameObj("probe"), mId(id), mAdd(nullptr), mRemove(nullptr), mAddCategory(0) {
        }

        void movement() override {
            sRan[sRanCount++] = mId;
            if (sActing != nullptr) {
                sRan[sRanCount++] = '+';
            }
            if (mRemove != nullptr) {
                sList->remove(mRemove, 0);
            }
            if (mAdd != nullptr) {
                sList->add(mAdd, mAddCategory);
            }
        }

        char mId;
        Probe* mAdd;
        Probe* mRemove;
        int mAddCategory;
    };

    void run(int category) {
        sRanCount = 0;
        sList->execute(category);
        sRan[sRanCount] = 0;
    }

    bool listIs(int category, const char* pIds) {
        const MR::Vector< MR::AssignableArray< NameObj* > >& rArray = sList->mCategoryInfo[category].mNameObjArr;
        if (rArray.size() != static_cast< s32 >(strlen(pIds))) {
            return false;
        }
        for (s32 i = 0; i < rArray.size(); i++) {
            const Probe* pProbe = static_cast< const Probe* >(rArray[i]);
            if (pProbe->mId != pIds[i] || pProbe->mListPlace[0] != i) {
                return false;
            }
        }
        return true;
    }
}  // namespace

int main() {
    // A removal at the run's place: every object runs once this pass; the removal is made after.
    {
        NameObjCategoryList list(2, &NameObj::movement, 0);
        sList = &list;
        Probe a('a'), b('b'), c('c'), d('d');
        list.add(&a, 0);
        list.add(&b, 0);
        list.add(&c, 0);
        list.add(&d, 0);
        b.mRemove = &b;
        run(0);
        expect(strcmp(sRan, "abcd") == 0, "a removal at the run's place skips nothing this pass");
        expect(listIs(0, "adc"), "the removal made at the run's end, the last object in its place");
        b.mRemove = nullptr;
        run(0);
        expect(strcmp(sRan, "adc") == 0, "the next run walks the list as it now is");
    }

    // A removal before the run's place.
    {
        NameObjCategoryList list(1, &NameObj::movement, 0);
        sList = &list;
        Probe a('a'), b('b'), c('c'), d('d');
        list.add(&a, 0);
        list.add(&b, 0);
        list.add(&c, 0);
        list.add(&d, 0);
        c.mRemove = &a;
        run(0);
        expect(strcmp(sRan, "abcd") == 0, "a removal before the run's place skips nothing this pass");
        expect(listIs(0, "dbc"), "removed at the end");
    }

    // An add that grows the list (16 objects fill its first block): the run sees the list it started with, and the
    // added object runs from the next run.
    {
        NameObjCategoryList list(1, &NameObj::movement, 0);
        sList = &list;
        Probe* probes[17];
        for (int i = 0; i < 17; i++) {
            probes[i] = new Probe(static_cast< char >('A' + i));
        }
        for (int i = 0; i < 16; i++) {
            list.add(probes[i], 0);
        }
        probes[3]->mAdd = probes[16];
        run(0);
        expect(strcmp(sRan, "ABCDEFGHIJKLMNOP") == 0, "an add that grows the list: the run walks its sixteen");
        expect(listIs(0, "ABCDEFGHIJKLMNOPQ"), "the add made at the run's end");
        probes[3]->mAdd = nullptr;
        run(0);
        expect(strcmp(sRan, "ABCDEFGHIJKLMNOPQ") == 0, "the added object runs from the next run");
        for (int i = 0; i < 17; i++) {
            delete probes[i];
        }
    }

    // Changes to another category of the list, and an add then a remove of one object, in the order made.
    {
        NameObjCategoryList list(2, &NameObj::movement, 0);
        sList = &list;
        Probe a('a'), b('b'), x('x');
        list.add(&a, 0);
        list.add(&b, 0);
        a.mAdd = &x;
        a.mAddCategory = 1;
        run(0);
        expect(strcmp(sRan, "ab") == 0 && listIs(1, "x"), "an add to another category made at the run's end");
        a.mAdd = nullptr;
        list.remove(&x, 1);
        a.mAdd = &x;
        a.mAddCategory = 0;
        b.mRemove = &x;
        run(0);
        expect(strcmp(sRan, "ab") == 0 && listIs(0, "ab") && listIs(1, ""), "an add then a remove: none");
        expect(x.mListPlace[0] == -1, "the object removed is in no place");
    }

    // The object that holds an extra player runs for it, and no other does; its change to the list is made as ever.
    {
        NameObjCategoryList list(1, &NameObj::movement, 0);
        sList = &list;
        Probe a('a'), b('b'), c('c');
        list.add(&a, 0);
        list.add(&b, 0);
        list.add(&c, 0);
        sHolder = &b;
        run(0);
        expect(strcmp(sRan, "abc") == 0, "no extra player stands: no object runs for one");
        sExtras = 1;
        b.mRemove = &b;
        run(0);
        expect(strcmp(sRan, "ab+c") == 0 && listIs(0, "ac"), "the holder runs for its player");
        sExtras = 0;
        sHolder = nullptr;
    }

    // Outside a run, adds and removes are made at once.
    {
        NameObjCategoryList list(1, &NameObj::movement, 0);
        sList = &list;
        Probe a('a'), b('b');
        list.add(&a, 0);
        list.add(&b, 0);
        list.remove(&a, 0);
        expect(listIs(0, "b"), "a removal outside a run is made at once");
    }

    if (sFailures == 0) {
        printf("category list: all passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
