#include "Game/Render/FrameList.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Effect/EffectSystem.hpp"
#include "Game/NameObj/NameObjExecuteHolder.hpp"
#include "Game/NameObj/NameObjListExecutor.hpp"
#include "Game/Scene/SceneDataInitializer.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/System/DrawBuffer.hpp"
#include "Game/System/DrawBufferHolder.hpp"
#include "Game/System/NebulaArena.hpp"
#include <string.h>

namespace {
    SceneDataInitializer* getSceneDataInitializer() {
        return MR::getSceneObj< SceneDataInitializer >(SceneObj_SceneDataInitializer);
    }
};  // namespace

void SceneFunction::createStageDataHolder() {
    ::getSceneDataInitializer()->createStageDataHolder();
}

void SceneFunction::startActorPlacement() {
    ::getSceneDataInitializer()->startActorPlacement();
}

bool SceneFunction::startActorPlacementStep(LoadSlice& rSlice) {
    return ::getSceneDataInitializer()->startActorPlacementStep(rSlice);
}

void SceneFunction::initAfterScenarioSelected() {
    ::getSceneDataInitializer()->initAfterScenarioSelected();
}

void SceneFunction::initForNameObj() {
    MR::createSceneObj(SceneObj_NameObjExecuteHolder);
    MR::createSceneObj(SceneObj_StopSceneController);
    MR::createSceneObj(SceneObj_SceneNameObjMovementController);
}

void SceneFunction::initForLiveActor() {
    MR::createSceneObj(SceneObj_AllLiveActorGroup);
    MR::createSceneObj(SceneObj_ClippingDirector);
    MR::createSceneObj(SceneObj_DemoDirector);
    MR::createSceneObj(SceneObj_SensorHitChecker);
    MR::createSceneObj(SceneObj_CollisionDirector);
    MR::createSceneObj(SceneObj_MessageSensorHolder);
    MR::createSceneObj(SceneObj_LiveActorGroupArray);
    MR::createSceneObj(SceneObj_MovementOnOffGroupHolder);
    MR::createSceneObj(SceneObj_LightDirector);
    MR::createSceneObj(SceneObj_AreaObjContainer);
    MR::createSceneObj(SceneObj_CaptureScreenActor);
    MR::createSceneObj(SceneObj_StageSwitchContainer);
    MR::createSceneObj(SceneObj_SwitchWatcherHolder);
    MR::createSceneObj(SceneObj_SleepControllerHolder);
    MR::createSceneObj(SceneObj_TalkDirector);
    MR::createSceneObj(SceneObj_NPCDirector);
}

void SceneFunction::initEffectSystem(u32 emitterCount) {
    MR::createSceneObj(SceneObj_EffectSystem);
    MR::getEffectSystem()->entry(MR::getParticleResourceHolder(), emitterCount);
}

void SceneFunction::allocateDrawBufferActorList() {
    NameObjListExecutor* pListExecutor = SingletonHolder< GameSystem >::get()->mSceneController->getNameObjListExecutor();

    pListExecutor->allocateDrawBufferActorList();
    MR::initConnectting();
}

void CategoryList::execute(MR::MovementType type) {
    NameObjListExecutor* pListExecutor = SingletonHolder< GameSystem >::get()->mSceneController->getNameObjListExecutor();

    pListExecutor->executeMovement(type);
}

void CategoryList::execute(MR::CalcAnimType type) {
    NameObjListExecutor* pListExecutor = SingletonHolder< GameSystem >::get()->mSceneController->getNameObjListExecutor();

    pListExecutor->executeCalcAnim(type);
}

namespace {
    // G3.6 part 2c-3: the draw buffer groups' runs (a group's opaque or translucent draws) deferred while a
    // CategoryList::BufferBatch holds, recorded at its end on the workers (Frame::runChunks), or before any other
    // category run. Runs whose groups draw one model resource go on one thread, in their order: a resource's materials,
    // their form states and instance records are written by its draws, whichever group draws them.
    struct BufferRun {
        MR::DrawBufferType mType;
        bool mXlu;
    };
    const u32 cBufferRuns = 128;
    BufferRun sBufferRuns[cBufferRuns];
    u32 sBufferRunCount = 0;
    u32 sBatchDepth = 0;
    // Each run's group: first the run it is joined to (a forest), then the group's number; and its group's first run.
    u32 sRunGroup[cBufferRuns];
    u32 sRunRoot[cBufferRuns];

    // The model resources the batch's runs draw, each with a run that draws it: an open table by address, an entry of
    // another batch (its stamp) free.
    struct ResourceRun {
        const ModelData* mpData;
        u32 mStamp;
        u32 mRun;
    };
    const u32 cResourceSlots = 4096;
    ResourceRun sResourceRuns[cResourceSlots];
    u32 sResourceStamp = 0;

    u32 rootOf(u32 run) {
        while (sRunGroup[run] != run) {
            sRunGroup[run] = sRunGroup[sRunGroup[run]];
            run = sRunGroup[run];
        }
        return run;
    }

    void joinRuns(u32 a, u32 b) {
        a = rootOf(a);
        b = rootOf(b);
        if (a != b) {
            // The earlier run is the root: the group's number follows its first run.
            if (a < b) {
                sRunGroup[b] = a;
            } else {
                sRunGroup[a] = b;
            }
        }
    }

    NameObjListExecutor* listExecutor() {
        return SingletonHolder< GameSystem >::get()->mSceneController->getNameObjListExecutor();
    }

    void drawBufferRun(void* pContext, u32 job) {
        NameObjListExecutor* const pListExecutor = static_cast< NameObjListExecutor* >(pContext);
        const BufferRun& rRun = sBufferRuns[job];
        if (rRun.mXlu) {
            pListExecutor->drawXlu(rRun.mType);
        } else {
            pListExecutor->drawOpa(rRun.mType);
        }
    }

    // The deferred runs recorded: grouped by the resources they draw, then on the workers.
    void recordBufferRuns() {
        const u32 count = sBufferRunCount;
        if (count == 0) {
            return;
        }
        if (Frame::deferredChunks() != count) {
            NEBULA_PANIC("draw buffer runs: %u deferred, the frame list holds %u (G3.6 part 2c-3)", count, Frame::deferredChunks());
        }
        NameObjListExecutor* const pListExecutor = listExecutor();
        for (u32 run = 0; run < count; run++) {
            sRunGroup[run] = run;
        }
        if (++sResourceStamp == 0) {
            sResourceStamp = 1;
            memset(sResourceRuns, 0, sizeof(sResourceRuns));
        }
        u32 used = 0;
        bool full = false;
        for (u32 run = 0; run < count && !full; run++) {
            const DrawBufferGroup& rGroup = pListExecutor->mBufferHolder->mBufferGroups[sBufferRuns[run].mType];
            for (DrawBufferExecuter* const& rExecuter : rGroup.mActiveExecutors) {
                const ModelData* const pData = rExecuter->mDrawBuffer->mModelData;
                u32 at = static_cast< u32 >((reinterpret_cast< uintptr_t >(pData) >> 4) * 2654435761u) & (cResourceSlots - 1);
                while (sResourceRuns[at].mStamp == sResourceStamp && sResourceRuns[at].mpData != pData) {
                    at = (at + 1) & (cResourceSlots - 1);
                }
                ResourceRun& rEntry = sResourceRuns[at];
                if (rEntry.mStamp == sResourceStamp) {
                    joinRuns(run, rEntry.mRun);
                    continue;
                }
                if (++used * 2 > cResourceSlots) {
                    full = true;  // more resources than the table keeps apart: every run on one thread
                    break;
                }
                rEntry.mpData = pData;
                rEntry.mStamp = sResourceStamp;
                rEntry.mRun = run;
            }
        }
        // A root is its group's first run (joinRuns), so a run's root is numbered before it.
        for (u32 run = 0; run < count; run++) {
            sRunRoot[run] = full ? 0 : rootOf(run);
        }
        u32 groups = 0;
        for (u32 run = 0; run < count; run++) {
            sRunGroup[run] = sRunRoot[run] == run ? groups++ : sRunGroup[sRunRoot[run]];
        }
        NebulaArena::shareBetweenThreads(true);
        RenderTexture::shareBetweenThreads(true);
        Frame::runChunks(groups, sRunGroup, &drawBufferRun, pListExecutor);
        RenderTexture::shareBetweenThreads(false);
        NebulaArena::shareBetweenThreads(false);
        sBufferRunCount = 0;
    }

    // A group's run deferred into the batch: true when it was.
    bool deferBufferRun(MR::DrawBufferType type, bool xlu) {
        if (sBatchDepth == 0 || sBufferRunCount == cBufferRuns || !Frame::deferChunk(static_cast< u8 >(type + 1))) {
            return false;
        }
        BufferRun& rRun = sBufferRuns[sBufferRunCount++];
        rRun.mType = type;
        rRun.mXlu = xlu;
        return true;
    }
}  // namespace

CategoryList::BufferBatch::BufferBatch() {
    sBatchDepth++;
}

CategoryList::BufferBatch::~BufferBatch() {
    if (--sBatchDepth == 0) {
        recordBufferRuns();
    }
}

void CategoryList::execute(MR::DrawType type) {
    NameObjListExecutor* pListExecutor = listExecutor();
    // An empty pass (most of them in a galaxy) is skipped before its marks (P-128).
    if (pListExecutor->mDrawList->isEmpty(type)) {
        return;
    }
    // The batch's runs first: a category of another kind is recorded on the game thread, after them.
    recordBufferRuns();

    // What these draws are, for a renderer that needs to know (nebula_frame_list.h NEBULA_CATEGORY_*).
    const s32 number = static_cast< s32 >(type);
    const bool shadow = type == MR::DrawType_ShadowSurface || type == MR::DrawType_ShadowVolume || type == MR::DrawType_AlphaShadow;
    static_assert(NEBULA_CATEGORY_DRAW_PLAYER == NEBULA_CATEGORY_DRAW + MR::DrawType_Player, "the player's category");
    static_assert(MR::DrawType_PlayerSilhouette == 35, "rt_glue.cpp kRtCategoryPlayerSilhouette: the player's mark");
    Frame::category(static_cast< u8 >(shadow ? NEBULA_CATEGORY_GAME_SHADOW : number >= 0 && number < 128 ? NEBULA_CATEGORY_DRAW + number : 0));
    pListExecutor->executeDraw(type);
    Frame::category(0);
}

void CategoryList::entryDrawBuffer2D() {
    NameObjListExecutor* pListExecutor = listExecutor();

    pListExecutor->entryDrawBuffer2D();
}

void CategoryList::entryDrawBuffer3D() {
    NameObjListExecutor* pListExecutor = listExecutor();

    pListExecutor->entryDrawBuffer3D();
}

void CategoryList::entryDrawBufferMirror() {
    NameObjListExecutor* pListExecutor = listExecutor();

    pListExecutor->entryDrawBufferMirror();
}

void CategoryList::drawOpa(MR::DrawBufferType type) {
    NameObjListExecutor* pListExecutor = listExecutor();
    if (pListExecutor->mBufferHolder->isBufferGroupEmpty(type)) {
        return;
    }
    if (deferBufferRun(type, false)) {
        return;
    }
    recordBufferRuns();

    Frame::category(static_cast< u8 >(type + 1));
    pListExecutor->drawOpa(type);
    Frame::category(0);
}

void CategoryList::drawXlu(MR::DrawBufferType type) {
    NameObjListExecutor* pListExecutor = listExecutor();
    if (pListExecutor->mBufferHolder->isBufferGroupEmpty(type)) {
        return;
    }
    if (deferBufferRun(type, true)) {
        return;
    }
    recordBufferRuns();

    Frame::category(static_cast< u8 >(type + 1));
    pListExecutor->drawXlu(type);
    Frame::category(0);
}

void CategoryList::requestMovementOn(MR::MovementType type) {
    MR::requestMovementOnWithCategory(type);
}

void CategoryList::requestMovementOff(MR::MovementType type) {
    MR::requestMovementOffWithCategory(type);
}

static_assert(MR::DrawBufferType_Sky + 1 == NEBULA_CATEGORY_SKY && MR::DrawBufferType_Planet + 1 == NEBULA_CATEGORY_PLANET &&
              MR::DrawBufferType_NoShadowedMapObj + 1 == NEBULA_CATEGORY_NO_SHADOWED_MAP_OBJ && MR::DrawBufferType_NPC + 1 == NEBULA_CATEGORY_NPC &&
              MR::DrawBufferType_Player + 1 == NEBULA_CATEGORY_PLAYER && MR::DrawBufferType_CrystalBox + 1 == NEBULA_CATEGORY_CRYSTAL_BOX &&
              MR::DrawBufferType_BloomModel + 1 == NEBULA_CATEGORY_BLOOM_MODEL && MR::DrawBufferType_Crystal + 1 == NEBULA_CATEGORY_CRYSTAL &&
              MR::DrawBufferType_GlaringLight + 1 == NEBULA_CATEGORY_GLARING_LIGHT &&
              MR::DrawBufferType_AstroDomeSky + 1 == NEBULA_CATEGORY_ASTRO_DOME_SKY &&
              MR::DrawBufferType_MirrorMapObj + 1 == NEBULA_CATEGORY_MIRROR_MAP_OBJ,
              "nebula_frame_list.h's categories are the draw buffer types");
