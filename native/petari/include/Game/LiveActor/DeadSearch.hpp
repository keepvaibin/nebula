#pragma once

#include <nebula_types.h>

/// @brief A pool's search for its first dead member (P-137), apart from the actors so a test drives it.
/// Every member before mFrom was alive at the last search, made when the count of deaths was mCheck. Members only join at
/// the end and die only through LiveActor::makeActorDead, which counts each death, so while the count is the same they
/// still are, and the next search starts at mFrom; after a death it starts at the first member.
struct DeadSearch {
    DeadSearch() : mFrom(0), mCheck(0) {
    }

    // The index of the first dead member of `num`, or -1; `isDead(i)` says whether member i is dead.
    template < typename IsDead >
    s32 find(s32 num, u64 deathCount, IsDead isDead) {
        s32 i = mCheck == deathCount ? mFrom : 0;
        mCheck = deathCount;
        for (; i < num; i++) {
            if (isDead(i)) {
                mFrom = i;
                return i;
            }
        }

        mFrom = num;
        return -1;
    }

    s32 mFrom;
    u64 mCheck;
};
