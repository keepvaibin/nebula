#include "Game/System/NebulaState.hpp"

#include "Game/AudioLib/AudBgm.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/Sound/SoundID.hpp"
#include "Game/System/LumaClasses.hpp"
#include "Game/Util/SoundUtil.hpp"

#include "Game/Render/RenderTexture.hpp"
#include "Game/Scene/GameScene.hpp"
#include "Game/Sound/EffectManager.hpp"
#include "Game/Sound/EffectSound.hpp"
#include "Game/Sound/SequenceManager.hpp"
#include "Game/Sound/SequenceSound.hpp"
#include "Game/Sound/StreamManager.hpp"
#include "Game/Sound/StreamSound.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemRestartProcess.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaCheckpoint.hpp"
#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <nebula_game_api.h>
#include <nebula_state_budget.h>
#include <string.h>

extern "C" const NebulaHostServices* nebula_host(void);

// ---- The sections NebulaStateSections.h names: where each starts and ends in this module ----

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define NEBULA_STATE_ABSENT 1
#endif
#endif

#if defined(_WIN32)
extern "C" char __ImageBase;
#elif defined(__APPLE__)
extern "C" {
extern char sWorldZStart[] __asm("section$start$__DATA$nsworldz");
extern char sWorldZStop[] __asm("section$end$__DATA$nsworldz");
extern char sWorldDStart[] __asm("section$start$__DATA$nsworldd");
extern char sWorldDStop[] __asm("section$end$__DATA$nsworldd");
extern char sRefsZStart[] __asm("section$start$__DATA$nsrefsz");
extern char sRefsZStop[] __asm("section$end$__DATA$nsrefsz");
extern char sRefsDStart[] __asm("section$start$__DATA$nsrefsd");
extern char sRefsDStop[] __asm("section$end$__DATA$nsrefsd");
}
#else
extern "C" {
extern char __start_nsworldz[] __attribute__((weak, visibility("hidden")));
extern char __stop_nsworldz[] __attribute__((weak, visibility("hidden")));
extern char __start_nsworldd[] __attribute__((weak, visibility("hidden")));
extern char __stop_nsworldd[] __attribute__((weak, visibility("hidden")));
extern char __start_nsrefsz[] __attribute__((weak, visibility("hidden")));
extern char __stop_nsrefsz[] __attribute__((weak, visibility("hidden")));
extern char __start_nsrefsd[] __attribute__((weak, visibility("hidden")));
extern char __stop_nsrefsd[] __attribute__((weak, visibility("hidden")));
}
#endif

namespace {
    struct Range {
        u8* mStart;
        u8* mEnd;
    };

    enum { cWorld = 0, cRefs = 1, cKinds = 2, cRanges = 2 };

#if defined(_WIN32)
    // The section of that name in this module's headers; empty when it has none.
    Range sectionOf(const char* pName) {
        u8* const pBase = reinterpret_cast< u8* >(&__ImageBase);
        u32 header;
        memcpy(&header, pBase + 0x3C, sizeof(header));
        u16 count;
        u16 optional;
        memcpy(&count, pBase + header + 6, sizeof(count));
        memcpy(&optional, pBase + header + 20, sizeof(optional));
        const u8* pSection = pBase + header + 24 + optional;
        for (u16 i = 0; i < count; i++, pSection += 40) {
            char name[9] = {};
            memcpy(name, pSection, 8);
            if (strcmp(name, pName) == 0) {
                u32 size;
                u32 at;
                memcpy(&size, pSection + 8, sizeof(size));
                memcpy(&at, pSection + 12, sizeof(at));
                return {pBase + at, pBase + at + size};
            }
        }
        return {nullptr, nullptr};
    }

    void sectionsOf(u32 kind, Range* pRanges) {
        pRanges[0] = sectionOf(kind == cWorld ? "nsworldz" : "nsrefsz");
        pRanges[1] = sectionOf(kind == cWorld ? "nsworldd" : "nsrefsd");
    }
#else
    void sectionsOf(u32 kind, Range* pRanges) {
        const auto range = [](char* pStart, char* pEnd) {
            return Range{reinterpret_cast< u8* >(pStart), reinterpret_cast< u8* >(pEnd)};
        };
#if defined(__APPLE__)
        pRanges[0] = kind == cWorld ? range(sWorldZStart, sWorldZStop) : range(sRefsZStart, sRefsZStop);
        pRanges[1] = kind == cWorld ? range(sWorldDStart, sWorldDStop) : range(sRefsDStart, sRefsDStop);
#else
        pRanges[0] = kind == cWorld ? range(__start_nsworldz, __stop_nsworldz) : range(__start_nsrefsz, __stop_nsrefsz);
        pRanges[1] = kind == cWorld ? range(__start_nsworldd, __stop_nsworldd) : range(__start_nsrefsd, __stop_nsrefsd);
#endif
    }
#endif

    // Memory from the host's heap, kept from one capture to the next and grown when needed.
    struct Buffer {
        u8* mData;
        u64 mRoom;

        // What reserve allocates for a state of `size` bytes that does not fit what it has.
        static u64 roomFor(u64 size) {
            return size + size / 8 + 4096;
        }
        bool reserve(u64 size) {
            if (size <= mRoom) {
                return true;
            }
            const NebulaHostServices* const pHost = nebula_host();
            const u64 room = roomFor(size);
            u8* const pNew = static_cast< u8* >(pHost->heap_alloc(pHost->user, static_cast< size_t >(room)));
            if (pNew == nullptr) {
                return false;
            }
            release();
            mData = pNew;
            mRoom = room;
            return true;
        }
        void release() {
            if (mData != nullptr) {
                const NebulaHostServices* const pHost = nebula_host();
                pHost->heap_free(pHost->user, mData);
            }
            mData = nullptr;
            mRoom = 0;
        }
    };

    // Arenas: root, permanent, game, scene files, scene and what the game makes under them.
    const s32 cArenasMost = 64;
    // Sound handles attached when a snapshot was taken (effects, sequences, streams).
    const u32 cHandlesMost = 1024;

    u32 sScenes;
    u32 sSaveWrites;
    NebulaState::Snapshot* sTaken[NebulaState::cSnapshotsMost];

    // The sound engine's two arenas are its thread's to share, and "kept" is what the mods' kernel keeps (its own tables
    // are not put back, so what they point at is not either): a snapshot leaves them alone.
    bool isSoundArena(const NebulaArena* pArena) {
        const char* const pName = pArena->name();
        return pName != nullptr && (strcmp(pName, "sound") == 0 || strcmp(pName, "speaker") == 0 || strcmp(pName, "kept") == 0);
    }

    // The world's arenas now; -1 when there are more than cArenasMost.
    s32 worldArenas(NebulaArena** pArenas) {
        NebulaArena* all[cArenasMost + 2];
        const s32 count = NebulaArena::list(all, cArenasMost + 2);
        if (count > cArenasMost + 2) {
            return -1;
        }
        s32 kept = 0;
        for (s32 i = 0; i < count; i++) {
            if (!isSoundArena(all[i])) {
                if (kept == cArenasMost) {
                    return -1;
                }
                pArenas[kept++] = all[i];
            }
        }
        return kept;
    }

    struct ArenaPart {
        NebulaArena* mArena;
        u8* mStart;
        u64 mHanded;
        u64 mRecordAt;  // in Snapshot::mData
        u64 mBytesAt;
    };
}  // namespace

struct NebulaState::Snapshot {
    u32 mSlot;
    bool mHolds;
    ArenaPart mArenas[cArenasMost];
    s32 mArenaCount;
    Buffer mData;
    u32 mBornMark;  // NebulaArena::markBorn at the capture
    u64 mSubBgm;    // the sub music playing then (a power-up's), SoundID::cAnonymous: none
    u64 mSize;
    u64 mSectionAt[cKinds][cRanges];
    u32 mScene;
    u32 mSaveWrites;
    u32 mFiles;
    u64 mFileBytes;
    u64 mSoundAt[cHandlesMost];  // the addresses of the sound handles attached then
    u32 mSoundCount;
    bool mCheckpointOnly;
    NebulaCheckpoint mPoint;  // the stage, the scenario and the player, of a capture too (export)
};

namespace {
    // Whether the address lies in the memory a restore puts back.
    bool inWorld(const NebulaState::Snapshot* pSnapshot, const void* p) {
        for (s32 i = 0; i < pSnapshot->mArenaCount; i++) {
            const u8* const pStart = pSnapshot->mArenas[i].mStart;
            if (p >= pStart && p < static_cast< const u8* >(pSnapshot->mArenas[i].mArena->getEndAddr())) {
                return true;
            }
        }
        return false;
    }

    // Calls fn(sound) for every sound playing: effects, then sequences and streams (`lasting`).
    template < class Fn >
    void forEachSound(Fn fn) {
        if (EffectManager* const pEffects = EffectManager::getInstance()) {
            for (int c = 0; c < pEffects->getCategoryCount(); c++) {
                const NebulaList< EffectSound >* const pList = pEffects->getCategory(c)->getSeList();
                for (const NebulaListLink< EffectSound >* pLink = pList->getFirst(); pLink != pList->getEnd();) {
                    const NebulaListLink< EffectSound >* const pNext = pLink->getNext();
                    fn(static_cast< Sound* >(const_cast< EffectSound* >(pLink->getObject())), false);
                    pLink = pNext;
                }
            }
        }
        if (SequenceManager* const pSequences = SequenceManager::getInstance()) {
            NebulaList< SequenceSound >* const pList = pSequences->getSeqList();
            for (NebulaListLink< SequenceSound >* pLink = pList->getFirst(); pLink != pList->getEnd();) {
                NebulaListLink< SequenceSound >* const pNext = pLink->getNext();
                fn(static_cast< Sound* >(pLink->getObject()), true);
                pLink = pNext;
            }
        }
        if (StreamManager* const pStreams = StreamManager::getInstance()) {
            NebulaList< StreamSound >* const pList = pStreams->getStreamList();
            for (NebulaListLink< StreamSound >* pLink = pList->getFirst(); pLink != pList->getEnd();) {
                NebulaListLink< StreamSound >* const pNext = pLink->getNext();
                fn(static_cast< Sound* >(pLink->getObject()), true);
                pLink = pNext;
            }
        }
    }

    // The words of a section that point into the world's memory, in the snapshot or now, go back; the rest stay.
    void putBackReferences(const NebulaState::Snapshot* pSnapshot, const Range& rRange, const u8* pSaved) {
        u8* pAt = reinterpret_cast< u8* >((reinterpret_cast< uintptr_t >(rRange.mStart) + 7) & ~static_cast< uintptr_t >(7));
        for (; pAt + 8 <= rRange.mEnd; pAt += 8) {
            const u8* const pFrom = pSaved + (pAt - rRange.mStart);
            const void* saved;
            const void* now;
            memcpy(&saved, pFrom, sizeof(saved));
            memcpy(&now, pAt, sizeof(now));
            if (saved != now && (inWorld(pSnapshot, saved) || inWorld(pSnapshot, now))) {
                memcpy(pAt, &saved, sizeof(saved));
            }
        }
    }

    // The sub music now (a power-up's plays there until the power ends), or SoundID::cAnonymous: none.
    u64 subBgmNow() {
        AudBgm* const pBgm = AudWrap::getSubBgm();
        return pBgm != nullptr && !pBgm->isStopping() ? pBgm->getSoundID().value() : SoundID::cAnonymous;
    }

    // The music goes on through a restore, but the sub music belongs to what the player wears: put back with the world it
    // would else never stop, or be missing.
    void putSubBgm(u64 saved) {
        if (subBgmNow() == saved) {
            return;
        }
        if (saved == SoundID::cAnonymous) {
            MR::stopSubBGM(30);
        } else {
            AudWrap::startSubBgm(SoundID::fromValue(saved), false);
        }
    }

    NebulaState::Why whyNot(bool restoring) {
#if defined(NEBULA_STATE_ABSENT)
        return NebulaState::Why_Absent;
#else
        GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
        GameSystemSceneController* const pController = pSystem != nullptr ? pSystem->mSceneController : nullptr;
        if (pController == nullptr || pController->mCurrSceneControlInfo.mScene != SceneKind_Game || pController->mScene == nullptr ||
            !pController->isNerveNormal() || pController->isExistRequest() ||
            SingletonHolder< GameSystemRestartProcess >::get()->isActive() || Arenas::scene() == nullptr) {
            return NebulaState::Why_Loading;
        }
        const GameScene* const pScene = static_cast< const GameScene* >(pController->mScene);
        if (pSystem->mWasSceneHeld || pScene->isExecPauseMenuOrGalaxyMap()) {
            return NebulaState::Why_Menu;
        }
        if (MR::isActiveMoviePlayer() || NebulaCutsceneSkip::isSkipping()) {
            return NebulaState::Why_Movie;
        }
        const bool down = MR::isPlayerDead();
        if (pScene->isExecScenarioOpeningCamera() || pScene->isExecScenarioStarter() || pScene->isExecStageClearDemo() ||
            (MR::isDemoActive() && !(restoring && down))) {
            return NebulaState::Why_Cutscene;
        }
        if (down && !restoring) {
            return NebulaState::Why_Miss;
        }
        if (MR::isWipeActive() || MR::isSystemWipeActive()) {
            return NebulaState::Why_Wipe;
        }
        return NebulaState::Why_Fine;
#endif
    }
    void notePlayer(NebulaCheckpoint* pPoint) {
        *pPoint = NebulaCheckpoint();
        const char* const pStage = MR::getCurrentStageName();
        for (u32 i = 0; pStage != nullptr && pStage[i] != '\0' && i + 1 < sizeof(pPoint->mStage); i++) {
            pPoint->mStage[i] = pStage[i];
        }
        pPoint->mScenario = MR::getCurrentScenarioNo();
        const Vec3f* const pPosition = MR::getPlayerPos();
        Vec3f front;
        MR::getPlayerFrontVec(&front);
        pPoint->mPosition[0] = pPosition->x;
        pPoint->mPosition[1] = pPosition->y;
        pPoint->mPosition[2] = pPosition->z;
        pPoint->mFront[0] = front.x;
        pPoint->mFront[1] = front.y;
        pPoint->mFront[2] = front.z;
    }
}  // namespace

namespace NebulaState {
    Why whyNotCapture() {
        return whyNot(false);
    }

    Why whyNotRestore(const Snapshot* pSnapshot) {
        if (pSnapshot == nullptr || !pSnapshot->mHolds) {
            return Why_Empty;
        }
        if (pSnapshot->mCheckpointOnly) {
            const Why now = whyNot(false);
            if (now != Why_Fine) {
                return now;
            }
            const char* const pStage = MR::getCurrentStageName();
            return pStage != nullptr && strcmp(pStage, pSnapshot->mPoint.mStage) == 0 &&
                           MR::getCurrentScenarioNo() == pSnapshot->mPoint.mScenario
                       ? Why_Fine
                       : Why_Scene;
        }
        if (pSnapshot->mScene != sScenes) {
            return Why_Scene;
        }
        const Why why = whyNot(true);
        if (why != Why_Fine) {
            return why;
        }
        if (pSnapshot->mSaveWrites != sSaveWrites) {
            return Why_Saved;
        }
        u32 files = 0;
        u64 fileBytes = 0;
        GameAssets::loadCounts(&files, &fileBytes);
        if (handlesBroken() || NebulaArena::bornLost()) {
            return Why_Memory;
        }
        if (files != pSnapshot->mFiles || fileBytes != pSnapshot->mFileBytes) {
            return Why_Files;
        }
        NebulaArena* arenas[cArenasMost];
        const s32 count = worldArenas(arenas);
        if (count != pSnapshot->mArenaCount) {
            return Why_Arenas;
        }
        for (s32 i = 0; i < count; i++) {
            if (arenas[i] != pSnapshot->mArenas[i].mArena || arenas[i]->getStartAddr() != pSnapshot->mArenas[i].mStart) {
                return Why_Arenas;
            }
        }
        return Why_Fine;
    }

    Snapshot* create() {
        for (u32 slot = 0; slot < cSnapshotsMost; slot++) {
            if (!sTaken[slot]) {
                const NebulaHostServices* const pHost = nebula_host();
                Snapshot* const pSnapshot = static_cast< Snapshot* >(pHost->heap_alloc(pHost->user, sizeof(Snapshot)));
                if (pSnapshot == nullptr) {
                    return nullptr;
                }
                memset(pSnapshot, 0, sizeof(Snapshot));
                pSnapshot->mSlot = slot;
                sTaken[slot] = pSnapshot;
                return pSnapshot;
            }
        }
        return nullptr;
    }

    void destroy(Snapshot* pSnapshot) {
        if (pSnapshot == nullptr) {
            return;
        }
        releaseHandles(pSnapshot->mSlot);
        sTaken[pSnapshot->mSlot] = nullptr;
        pSnapshot->mData.release();
        const NebulaHostServices* const pHost = nebula_host();
        pHost->heap_free(pHost->user, pSnapshot);
        for (const Snapshot* pTaken : sTaken) {
            if (pTaken != nullptr) {
                return;
            }
        }
        NebulaArena::endBorn();
    }

    Why capture(Snapshot* pSnapshot) {
        const Why why = whyNot(false);
        if (why != Why_Fine) {
            return why;
        }
        // Everything that can refuse comes first, into its own places: a refused capture leaves what the snapshot held.
        NebulaArena* arenas[cArenasMost];
        const s32 count = worldArenas(arenas);
        if (count < 0) {
            return Why_Arenas;
        }
        Range sections[cKinds][cRanges];
        u64 sectionAt[cKinds][cRanges];
        static ArenaPart sParts[cArenasMost];  // game thread
        u64 size = 0;
        for (u32 kind = 0; kind < cKinds; kind++) {
            sectionsOf(kind, sections[kind]);
            for (u32 r = 0; r < cRanges; r++) {
                sectionAt[kind][r] = size;
                size += (static_cast< u64 >(sections[kind][r].mEnd - sections[kind][r].mStart) + 15) & ~15ull;
            }
        }
        for (s32 i = 0; i < count; i++) {
            ArenaPart& rPart = sParts[i];
            rPart.mArena = arenas[i];
            rPart.mStart = static_cast< u8* >(arenas[i]->getStartAddr());
            rPart.mHanded = arenas[i]->handedOut();
            rPart.mRecordAt = size;
            size += (NebulaArena::recordBytes() + 15ull) & ~15ull;
            rPart.mBytesAt = size;
            size += (rPart.mHanded + 15) & ~15ull;
        }

        static u64 sSoundNow[cHandlesMost];  // game thread
        u32 soundCount = 0;
        bool tooMany = false;
        forEachSound([count, &soundCount, &tooMany](Sound* pSound, bool) {
            const u8* const pHandle = reinterpret_cast< const u8* >(pSound->mHandle);
            bool world = false;
            for (s32 i = 0; i < count; i++) {
                world = world || (pHandle >= sParts[i].mStart && pHandle < static_cast< const u8* >(sParts[i].mArena->getEndAddr()));
            }
            if (world) {
                if (soundCount == cHandlesMost) {
                    tooMany = true;
                } else {
                    sSoundNow[soundCount++] = reinterpret_cast< uintptr_t >(pHandle);
                }
            }
        });
        if (tooMany) {
            return Why_Memory;
        }

        // The states' memory together stays within the device's share (nebula_state_budget.h).
        const NebulaHostServices* const pHost = nebula_host();
        u64 held = 0;
        for (const Snapshot* pTaken : sTaken) {
            held += pTaken != nullptr && pTaken != pSnapshot ? pTaken->mData.mRoom : 0;
        }
        const u64 room = Buffer::roomFor(size);
        const u64 takes = pSnapshot->mData.mRoom >= size ? pSnapshot->mData.mRoom : room;
        if (!nebula_state_fits(pHost->state_budget != nullptr ? pHost->state_budget(pHost->user) : 0, held, takes)) {
            return Why_Memory;
        }
        if (!prepareHandles()) {
            return Why_Memory;
        }
        if (!pSnapshot->mData.reserve(size)) {
            dropPrepared();
            return Why_Memory;
        }

        pSnapshot->mHolds = false;  // what it held goes from here
        NebulaArena::setRewindHolder(luma::classes::stateReleased);
        pSnapshot->mBornMark = NebulaArena::markBorn();
        commitHandles(pSnapshot->mSlot);
        u8* const pData = pSnapshot->mData.mData;
        for (u32 kind = 0; kind < cKinds; kind++) {
            for (u32 r = 0; r < cRanges; r++) {
                pSnapshot->mSectionAt[kind][r] = sectionAt[kind][r];
                const Range& rRange = sections[kind][r];
                if (rRange.mEnd != rRange.mStart) {
                    memcpy(pData + sectionAt[kind][r], rRange.mStart, static_cast< size_t >(rRange.mEnd - rRange.mStart));
                }
            }
        }
        for (s32 i = 0; i < count; i++) {
            const ArenaPart& rPart = sParts[i];
            pSnapshot->mArenas[i] = rPart;
            rPart.mArena->record(pData + rPart.mRecordAt);
            rPart.mArena->copyHandedOut(pData + rPart.mBytesAt, rPart.mHanded);
        }
        pSnapshot->mArenaCount = count;
        pSnapshot->mSize = size;
        for (u32 i = 0; i < soundCount; i++) {
            pSnapshot->mSoundAt[i] = sSoundNow[i];
        }
        pSnapshot->mSoundCount = soundCount;
        pSnapshot->mSubBgm = subBgmNow();
        pSnapshot->mScene = sScenes;
        pSnapshot->mSaveWrites = sSaveWrites;
        GameAssets::loadCounts(&pSnapshot->mFiles, &pSnapshot->mFileBytes);
        notePlayer(&pSnapshot->mPoint);
        pSnapshot->mCheckpointOnly = false;
        pSnapshot->mHolds = true;
        return Why_Fine;
    }

    Why restore(const Snapshot* pSnapshot) {
        const Why why = whyNotRestore(pSnapshot);
        if (why != Why_Fine) {
            return why;
        }
        if (pSnapshot->mCheckpointOnly) {
            const NebulaCheckpoint& rPoint = pSnapshot->mPoint;
            MR::setPlayerPosAndWait(Vec3f(rPoint.mPosition[0], rPoint.mPosition[1], rPoint.mPosition[2]));
            MR::setPlayerFrontVec(Vec3f(rPoint.mFront[0], rPoint.mFront[1], rPoint.mFront[2]), 1);
            MotionSignal::cameraCut();
            return Why_Fine;
        }
        u8* const pData = pSnapshot->mData.mData;

        // A block the snapshot has free, or as another object's, may have been given out again since and referred to from
        // outside the arenas: those references end before the memory is put back under them.
        for (s32 i = 0; i < pSnapshot->mArenaCount; i++) {
            const ArenaPart& rPart = pSnapshot->mArenas[i];
            rPart.mArena->releaseBorn(pSnapshot->mBornMark, rPart.mArena->recordedHandedOut(pData + rPart.mRecordAt));
        }

        // Sounds: the engine is not put back, so what it holds of the world's handles is let go. An effect stops (a level
        // sound starts again by itself the next step); music and other sequences play on in the handle they have, when the
        // snapshot holds that handle.
        struct Carried {
            SoundHandle* mHandle;
            Sound* mSound;
        };
        Carried carried[64];
        u32 carriedCount = 0;
        forEachSound([pSnapshot, &carried, &carriedCount](Sound* pSound, bool lasting) {
            SoundHandle* const pHandle = pSound->mHandle;
            if (!lasting) {
                pSound->stop();
                return;
            }
            if (pHandle == nullptr || !inWorld(pSnapshot, pHandle)) {
                return;
            }
            bool kept = false;
            for (s32 i = 0; i < pSnapshot->mArenaCount; i++) {
                const ArenaPart& rPart = pSnapshot->mArenas[i];
                const u8* const p = reinterpret_cast< const u8* >(pHandle);
                kept = kept || (p >= rPart.mStart && p < rPart.mStart + rPart.mHanded);
            }
            if (kept && carriedCount < sizeof(carried) / sizeof(carried[0])) {
                carried[carriedCount++] = {pHandle, pSound};
            } else {
                pSound->stop();
            }
        });

        for (s32 i = 0; i < pSnapshot->mArenaCount; i++) {
            const ArenaPart& rPart = pSnapshot->mArenas[i];
            RenderTexture::rewinding(rPart.mStart, rPart.mStart + rPart.mHanded, rPart.mStart + rPart.mArena->handedOut(),
                                     pData + rPart.mBytesAt);
        }
        Range refs[cRanges];
        sectionsOf(cRefs, refs);
        for (u32 r = 0; r < cRanges; r++) {
            putBackReferences(pSnapshot, refs[r], pData + pSnapshot->mSectionAt[cRefs][r]);
        }
        for (s32 i = 0; i < pSnapshot->mArenaCount; i++) {
            const ArenaPart& rPart = pSnapshot->mArenas[i];
            rPart.mArena->rewind(pData + rPart.mRecordAt, pData + rPart.mBytesAt);
        }
        Range world[cRanges];
        sectionsOf(cWorld, world);
        for (u32 r = 0; r < cRanges; r++) {
            if (world[r].mEnd != world[r].mStart) {
                memcpy(world[r].mStart, pData + pSnapshot->mSectionAt[cWorld][r], static_cast< size_t >(world[r].mEnd - world[r].mStart));
            }
        }
        restoreHandles(pSnapshot->mSlot);

        for (u32 i = 0; i < pSnapshot->mSoundCount; i++) {
            reinterpret_cast< SoundHandle* >(static_cast< uintptr_t >(pSnapshot->mSoundAt[i]))->mSound = nullptr;
        }
        for (u32 i = 0; i < carriedCount; i++) {
            carried[i].mHandle->mSound = carried[i].mSound;
        }
        putSubBgm(pSnapshot->mSubBgm);
        MotionSignal::cameraCut();
        return Why_Fine;
    }

    bool holds(const Snapshot* pSnapshot) {
        return pSnapshot != nullptr && pSnapshot->mHolds;
    }

    u64 bytes(const Snapshot* pSnapshot) {
        return holds(pSnapshot) && !pSnapshot->mCheckpointOnly ? pSnapshot->mSize : 0;
    }

    const char* stageName(const Snapshot* pSnapshot) {
        return holds(pSnapshot) ? pSnapshot->mPoint.mStage : "";
    }

    s32 scenario(const Snapshot* pSnapshot) {
        return holds(pSnapshot) ? pSnapshot->mPoint.mScenario : 0;
    }

    void setCheckpoint(Snapshot* pSnapshot, const NebulaCheckpoint& rPoint) {
        pSnapshot->mPoint = rPoint;
        pSnapshot->mCheckpointOnly = true;
        pSnapshot->mHolds = true;
    }

    bool checkpoint(const Snapshot* pSnapshot, NebulaCheckpoint* pOut) {
        if (!holds(pSnapshot)) {
            return false;
        }
        *pOut = pSnapshot->mPoint;
        return true;
    }

    bool isCheckpoint(const Snapshot* pSnapshot) {
        return holds(pSnapshot) && pSnapshot->mCheckpointOnly;
    }

    void noteSections() {
#if !defined(NEBULA_STATE_ABSENT)
        Range world[cRanges];
        sectionsOf(cWorld, world);
        for (u32 r = 0; r < cRanges; r++) {
            NebulaArena::sWorld[r][0] = world[r].mStart;
            NebulaArena::sWorld[r][1] = world[r].mEnd;
        }
#endif
    }

    void noteScene() {
        sScenes++;
    }

    void noteSaveWrite() {
        sSaveWrites++;
    }
}  // namespace NebulaState
