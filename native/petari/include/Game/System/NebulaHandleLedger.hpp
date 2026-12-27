#pragma once

// Which of the host's handles (meshes, models) the world and each snapshot of it (svc.state) name, so a restore neither
// keeps a handle nobody names nor names one the host has freed. While no snapshot is held nothing is recorded: the game's
// calls pass straight on. Game thread. No host call here: the caller gives how a handle is freed.
//
// A handle registered before the first snapshot is unknown until its free: it was there when every snapshot held was
// taken (the ledger starts with the first one), so each of them keeps it.

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// A test makes this fail to see what no memory does.
#ifndef NEBULA_HANDLE_REALLOC
#define NEBULA_HANDLE_REALLOC ::realloc
#endif

class NebulaHandleSet {
public:
    bool has(uint32_t id) const {
        const uint32_t at = find(id);
        return at < mCount && mIds[at] == id;
    }
    // False: no memory (nothing changed).
    bool add(uint32_t id) {
        const uint32_t at = find(id);
        if (at < mCount && mIds[at] == id) {
            return true;
        }
        if (!reserve(mCount + 1)) {
            return false;
        }
        memmove(mIds + at + 1, mIds + at, (mCount - at) * sizeof(uint32_t));
        mIds[at] = id;
        mCount++;
        return true;
    }
    bool remove(uint32_t id) {
        const uint32_t at = find(id);
        if (at >= mCount || mIds[at] != id) {
            return false;
        }
        memmove(mIds + at, mIds + at + 1, (mCount - at - 1) * sizeof(uint32_t));
        mCount--;
        return true;
    }
    bool copy(const NebulaHandleSet& rFrom) {
        if (!reserve(rFrom.mCount)) {
            return false;
        }
        if (rFrom.mCount != 0) {
            memcpy(mIds, rFrom.mIds, rFrom.mCount * sizeof(uint32_t));
        }
        mCount = rFrom.mCount;
        return true;
    }
    void release() {
        ::free(mIds);
        mIds = nullptr;
        mCount = mRoom = 0;
    }
    uint32_t count() const { return mCount; }
    uint32_t at(uint32_t index) const { return mIds[index]; }

private:
    uint32_t find(uint32_t id) const {
        uint32_t low = 0;
        uint32_t high = mCount;
        while (low < high) {
            const uint32_t middle = low + (high - low) / 2;
            if (mIds[middle] < id) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        return low;
    }
    bool reserve(uint32_t count) {
        if (count <= mRoom) {
            return true;
        }
        uint32_t room = mRoom != 0 ? mRoom : 64;
        while (room < count) {
            room *= 2;
        }
        uint32_t* const pIds = static_cast< uint32_t* >(NEBULA_HANDLE_REALLOC(mIds, room * sizeof(uint32_t)));
        if (pIds == nullptr) {
            return false;
        }
        mIds = pIds;
        mRoom = room;
        return true;
    }

    uint32_t* mIds = nullptr;
    uint32_t mCount = 0;
    uint32_t mRoom = 0;
};

template < uint32_t N >
class NebulaHandleLedger {
public:
    bool active() const { return mHeld != 0; }
    // No memory once: a handle went unrecorded, so no restore is safe until every snapshot is released.
    bool broken() const { return mBroken; }

    void onRegister(uint32_t id) {
        if (active() && id != 0 && !mLive.add(id)) {
            mBroken = true;
        }
    }

    // True: the host frees it now. False: a snapshot names it, so it stays until none does.
    bool onFree(uint32_t id) {
        if (!active() || id == 0) {
            return true;
        }
        if (!mLive.remove(id) && !named(id)) {
            // Unknown: there when each held snapshot was taken.
            for (uint32_t i = 0; i < N; i++) {
                if (mUsed[i] && !mSnapshots[i].add(id)) {
                    mBroken = true;
                }
            }
        }
        return !named(id);
    }

    // What a snapshot taken now would name, into rNext (empty). False: no memory, or the ledger lost a handle before
    // (mBroken); every slot is as it was.
    bool prepare(NebulaHandleSet& rNext) const {
        return !mBroken && rNext.copy(mLive);
    }

    // Snapshot `slot` names what prepare gave from now, which takes it (rNext empties). What only the slot's old
    // snapshot named is freed. No handle may be registered or freed between the two.
    template < class Free >
    void commit(uint32_t slot, NebulaHandleSet& rNext, Free free) {
        NebulaHandleSet old = mSnapshots[slot];
        mSnapshots[slot] = rNext;
        rNext = NebulaHandleSet();
        if (!mUsed[slot]) {
            mUsed[slot] = true;
            mHeld++;
        }
        for (uint32_t i = 0; i < old.count(); i++) {
            const uint32_t id = old.at(i);
            if (!mBroken && !mLive.has(id) && !named(id)) {
                free(id);
            }
        }
        old.release();
    }

    // prepare and commit.
    template < class Free >
    bool capture(uint32_t slot, Free free) {
        NebulaHandleSet next;
        if (!prepare(next)) {
            return false;
        }
        commit(slot, next, free);
        return true;
    }

    // The world is snapshot `slot` again: what it names lives, what only the world named is freed.
    template < class Free >
    bool restore(uint32_t slot, Free free) {
        if (mBroken || !mUsed[slot]) {
            return false;
        }
        NebulaHandleSet next;
        if (!next.copy(mSnapshots[slot])) {
            // What the world names is no longer known: nothing may be freed or put back from it.
            mBroken = true;
            return false;
        }
        for (uint32_t i = 0; i < mLive.count(); i++) {
            const uint32_t id = mLive.at(i);
            if (!next.has(id) && !named(id)) {
                free(id);
            }
        }
        mLive.release();
        mLive = next;
        return true;
    }

    // Drops the snapshot; what nobody names any more is freed.
    template < class Free >
    void release(uint32_t slot, Free free) {
        if (!mUsed[slot]) {
            return;
        }
        NebulaHandleSet gone = mSnapshots[slot];
        mSnapshots[slot] = NebulaHandleSet();
        mUsed[slot] = false;
        mHeld--;
        for (uint32_t i = 0; i < gone.count(); i++) {
            const uint32_t id = gone.at(i);
            // A broken ledger does not know what the world names: it frees nothing (the handles stay with the host).
            if (!mBroken && !mLive.has(id) && !named(id)) {
                free(id);
            }
        }
        gone.release();
        if (mHeld == 0) {
            mLive.release();
            mBroken = false;
        }
    }

    // The handles kept alive only for snapshots.
    uint32_t heldBack() const {
        uint32_t count = 0;
        NebulaHandleSet seen;
        for (uint32_t i = 0; i < N; i++) {
            for (uint32_t k = 0; mUsed[i] && k < mSnapshots[i].count(); k++) {
                const uint32_t id = mSnapshots[i].at(k);
                if (!mLive.has(id) && !seen.has(id) && seen.add(id)) {
                    count++;
                }
            }
        }
        seen.release();
        return count;
    }

private:
    bool named(uint32_t id) const {
        for (uint32_t i = 0; i < N; i++) {
            if (mUsed[i] && mSnapshots[i].has(id)) {
                return true;
            }
        }
        return false;
    }

    NebulaHandleSet mLive;
    NebulaHandleSet mSnapshots[N];
    bool mUsed[N] = {};
    uint32_t mHeld = 0;
    bool mBroken = false;
};
