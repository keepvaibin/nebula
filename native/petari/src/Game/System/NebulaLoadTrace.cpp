// --diagnostics scene-loads: a line at each press and each change of who has the screen, the times the load measurements
// read.
#include "Game/System/NebulaLoadTrace.hpp"

#include <nebula_module.h>

#include "Game/Player/MarioAccess.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"

namespace {
    u32 sPlaced = 0;

    // The option read once.
    bool enabled() {
        static s32 sEnabled = -1;
        if (sEnabled < 0) {
            sEnabled = nebula_host()->option(nebula_host()->user, NEBULA_OPTION_DIAGNOSE_SCENE_LOADS) != 0 ? 1 : 0;
        }
        return sEnabled != 0;
    }

    void change(const char* pName, bool value, bool& rLast) {
        if (value != rLast) {
            rLast = value;
            nebula_log("load: %s %d (%s)\n", pName, value ? 1 : 0, MR::getCurrentStageName());
        }
    }
}  // namespace

namespace NebulaLoadTrace {
    Scope::Scope(const char* name)
        : mName(name), mStart(0), mPageReads(0), mRegisterNs(0), mConvertNs(0), mBytes(0), mRegisters(0), mFiles(0) {
        if (!enabled()) return;
        const NebulaHostServices* const host = nebula_host();
        NebulaLoadCost cost = {};
        host->load_cost(host->user, &cost);
        u32 files = 0;
        u64 bytes = 0;
        GameAssets::loadCounts(&files, &bytes);
        mPageReads = cost.page_reads;
        mRegisterNs = cost.register_ns;
        mConvertNs = cost.convert_ns;
        mRegisters = cost.registers;
        mFiles = files;
        mBytes = bytes;
        mStart = host->clock_ns(host->user);
    }
    Scope::~Scope() {
        if (!mStart) return;
        const NebulaHostServices* const host = nebula_host();
        const auto elapsed = host->clock_ns(host->user) - mStart;
        if (elapsed < 1000000ull) return;
        NebulaLoadCost cost = {};
        host->load_cost(host->user, &cost);
        u32 files = 0;
        u64 bytes = 0;
        GameAssets::loadCounts(&files, &bytes);
        nebula_log("load-phase: %s %.3f ms, page reads %llu, registering %.3f ms (%u), files %u (%.2f MB), converting %.3f ms\n",
                   mName, elapsed / 1000000.0, static_cast< unsigned long long >(cost.page_reads - mPageReads),
                   (cost.register_ns - mRegisterNs) / 1000000.0, cost.registers - mRegisters, files - mFiles,
                   (bytes - mBytes) / (1024.0 * 1024.0), (cost.convert_ns - mConvertNs) / 1000000.0);
    }
    void frame() {
        if (enabled() && (MR::isPressedJump(0) || MR::isPressedFire(0))) {
            nebula_log("load: press\n");
        }
    }

    void gameScene() {
        if (!enabled() || !MR::isInitializeStateEnd() || !MR::isExistSceneObj(SceneObj_DemoDirector)) {
            return;
        }
        static bool sDemo, sWipe, sSystemWipe, sOpening, sControl;
        const bool demo = MR::isDemoActive();
        const bool wipe = MR::isWipeActive();
        const bool systemWipe = MR::isSystemWipeActive();
        const bool opening = MR::isStageStateScenarioOpeningCamera();
        change("demo", demo, sDemo);
        change("wipe", wipe, sWipe);
        change("systemwipe", systemWipe, sSystemWipe);
        change("opening", opening, sOpening);
        change("control", !demo && !wipe && !systemWipe && !opening && !MR::isPlayerDead() && !MR::isPlayerHidden(), sControl);
    }

    void sorted(const char* pName, int priority, int count) {
        if (enabled()) {
            nebula_log("place-set: %s priority %d count %d\n", pName, priority, count);
        }
    }

    void placed(const char* pName, int zoneId) {
        if (enabled()) {
            nebula_log("place: %u %s zone %d\n", sPlaced++, pName, zoneId);
        }
    }

    void placementDone() {
        if (enabled()) {
            nebula_log("place-end: %s %u objects random %08x\n", MR::getCurrentStageName(), sPlaced,
                         SingletonHolder< GameSystem >::get()->mObjHolder->mRandom.mSeed);
        }
        sPlaced = 0;
    }
}  // namespace NebulaLoadTrace
