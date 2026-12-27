#pragma once

// The game's memory: arenas. Each has its own stretch of addresses from the host and takes memory as it grows; destroying one
// (a scene's, say) gives all of it back at once, destroys the objects it owns and the arenas made under it. There is no size
// to give and nothing to run out of but the machine's memory. A pointer's arena is found by its address.

#include "Game/System/NebulaList.hpp"
#include <NebulaGpu.h>
#include <nebula_math.h>
#include <stddef.h>

class NebulaArena;

// An object its arena destroys when the arena is destroyed or emptied, unless it is destroyed first. One made outside every
// arena (a static, a member of such) is nobody's.
class ArenaOwned : public NebulaListLink< ArenaOwned > {
public:
    ArenaOwned();
    virtual ~ArenaOwned();

private:
    NebulaArena* mArena;
};

class NebulaArena {
public:
    // Makes an arena current for its lifetime.
    class CurrentScope {
    public:
        explicit CurrentScope(NebulaArena* pArena) : mPrevious(pArena->makeCurrent()) {
        }

        ~CurrentScope() {
            mPrevious->makeCurrent();
        }

        CurrentScope(const CurrentScope&) = delete;
        CurrentScope& operator=(const CurrentScope&) = delete;

    private:
        NebulaArena* mPrevious;
    };

    // The arena of what the mods' kernel keeps for as long as a mod runs (its tables, its saved values, its textures):
    // a child of the root, made at first use, which no save state puts back (NebulaState). What the kernel makes for one
    // scene stays in that scene's arenas. Game thread.
    static NebulaArena* kept();
    // Where a buffer goes whose owner, at pOwner, lies in no arena (MR::GrowBuffer): the root for a global of a world
    // file, which a restore puts back whole, its pointer and its size together; else kept(), which no restore touches
    // (a global of Nebula's own files, the host's heap). Inline, so a header's user links without the arenas.
    static inline NebulaArena* sOutside = nullptr;  // kept(), where it was made
    static inline const void* sWorld[2][2] = {};     // the world's global sections, from and to (NebulaState::noteSections)
    static NebulaArena* outside(const void* pOwner) {
        for (const auto& rSection : sWorld) {
            if (pOwner >= rSection[0] && pOwner < rSection[1]) {
                return sRoot;
            }
        }
        return sOutside != nullptr ? sOutside : sRoot;
    }

    // A new arena under `pParent`, which destroys it when it goes. The root (null parent) becomes the current arena.
    static NebulaArena* create(NebulaArena* pParent);
    static void destroy(NebulaArena* pArena);

    void* alloc(u32 size, int alignment);
    void free(void* pData);

    // Returns the arena that was current.
    NebulaArena* makeCurrent();

    void* getStartAddr() const {
        return mStart;
    }

    // The bytes of the blocks handed out and not given back.
    u64 bytesInUse() const {
        return mLive;
    }

    void* getEndAddr() const {
        return mEnd;
    }

    // Null means the current arena.
    static void* alloc(u32 size, int alignment, NebulaArena* pArena);
    static void free(void* pData, NebulaArena* pArena);
    // The arena `pData` lies in; null outside them all (a file's view, a static).
    static NebulaArena* findFromRoot(void* pData);

    // Lasts as long as the process (Arenas::create makes the game's arenas under it).
    static NebulaArena* root() {
        return sRoot;
    }

    // Where plain `new` allocates. Only the game thread allocates (the sound engine's thread takes nothing), except
    // while shareBetweenThreads(true) holds: the frame list's category runs on the workers (G3.6 part 2c-3), while the
    // game thread waits in their pass, each allocation and free taking a lock. Game thread.
    static NebulaArena* current() {
        return sCurrent;
    }
    static void shareBetweenThreads(bool shared);

    // The name logUse gives it (a string that lasts: a literal).
    void setName(const char* pName) {
        mName = pName;
    }

    // An arena's use: the bytes handed out (the most it ever held at once, as nothing goes back before it is destroyed), the
    // bytes of the blocks in use, and what is in memory. Handed out less in use is what waits in its free lists for blocks
    // of the same sizes (P-343: an arena whose memory grows over a long play holds either blocks still in use or freed
    // blocks of sizes the later ones do not ask for).
    struct Use {
        const char* mName;  // null when unnamed
        u64 mHanded;
        u64 mInUse;
        u64 mInMemory;
        // By size class (cClasses of them, getClassSize's bytes each): the blocks in use, and the blocks ever cut from new
        // memory (the rest of those wait in the class's free list). Valid while the arena lives.
        const u32* mLiveBlocks;
        const u32* mMadeBlocks;
    };

    enum { cClasses = 160 };

    // For the world snapshot (svc.state, NebulaState.cpp). Every arena, in the order of their addresses, up to `max` of
    // them; returns how many there are. Game thread, as the functions below.
    static s32 list(NebulaArena** pArenas, s32 max);
    // The name setName gave it; null when unnamed.
    const char* name() const {
        return mName;
    }
    // The bytes handed out: [getStartAddr(), getStartAddr() + handedOut()).
    u64 handedOut() const {
        return static_cast< u64 >(mNext - mStart);
    }
    // Its bookkeeping (free lists, counts, the objects it owns), recordBytes() of it.
    static u32 recordBytes();
    void record(void* pRecord) const;
    // Copies the first `bytes` handed out to pTo (8-byte aligned), the one way to read them all: an address-sanitizer
    // build keeps what no block holds poisoned, and the copy is poisoned in the same places, so that rewind puts the
    // poison back with the bytes (read such a copy only through rewind). Elsewhere a memcpy.
    void copyHandedOut(void* pTo, u64 bytes) const;
    // The arena as it was when `pRecord` was taken: pBytes (copyHandedOut of its handed-out bytes) and its bookkeeping back,
    // and what was handed out since as new memory again. The mods' handles on what was handed out since end first. The
    // record must be of this arena.
    void rewind(const void* pRecord, const void* pBytes);
    // The bytes `pRecord` says were handed out.
    u64 recordedHandedOut(const void* pRecord) const;
    // Every holder of pointers into [pStart, pEnd) outside the arenas forgets them: the memory is about to go.
    static void releaseRange(const void* pStart, const void* pEnd);

    // A block the record shows free, or another's, may have been given out again since, and a handle taken on it: such a
    // handle must not outlive the rewind either. So while a snapshot is held, every block handed out is noted.
    // markBorn starts the notes and gives the mark of a snapshot taken now; endBorn drops them. releaseBorn, before
    // rewind, ends the handles on each block below `handed` bytes that was handed out since `mark`. bornLost: a block
    // went unnoted (no memory), so no snapshot can be put back until every one is gone. Game thread.
    // What else forgets memory a rewind takes (a destroyed arena's goes with its scene): the mods' classes' objects.
    static void setRewindHolder(void (*forget)(const void* pStart, const void* pEnd));
    static u32 markBorn();
    static void endBorn();
    static bool bornLost();
    void releaseBorn(u32 mark, u64 handed) const;

    // Each arena's use, in the order of their addresses, up to `max` of them; returns how many arenas there are. Game thread.
    static s32 getUses(Use* pUses, s32 max);
    // The bytes of a block of size class `index`.
    static u32 getClassSize(s32 index);

private:
    friend class ArenaOwned;

    NebulaArena();
    ~NebulaArena();

    void destroyOwned();
    void* takeBlock(u32 bytes);
    void commitTo(u8* pEnd);

    static NebulaArena* sCurrent;
    static NebulaArena* sRoot;

    NebulaList< ArenaOwned > mOwned;
    u8* mStart;
    u8* mEnd;
    u8* mNext;       // the first byte never handed out
    u8* mCommitted;  // the first byte not in memory
    u64 mLive;       // the bytes of the blocks handed out and not freed (whole class sizes)
    const char* mName;
    u32 mLiveBlocks[cClasses];
    u32 mMadeBlocks[cClasses];
    void* mFree[cClasses];
    NebulaArena* mParent;
    NebulaArena* mFirstChild;
    NebulaArena* mNextSibling;
};

void* operator new(size_t, int);
void* operator new(size_t, NebulaArena*);
void* operator new(size_t, NebulaArena*, int);
void* operator new[](size_t, int);
void* operator new[](size_t, NebulaArena*, int);
