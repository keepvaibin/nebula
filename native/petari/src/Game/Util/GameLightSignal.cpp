#include "Game/System/LumaDisplay.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Util/RtRecord.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/ModelManager.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/System/NebulaHost.hpp"
#include <nebula_game_api.h>

// The ray-tracing record (Game/Util/RtSignals.h). The game only writes it: no step, actor, random number or draw reads
// what is here, so a run with a tracer, without one, or replayed plays the same. All of it is on the game thread but the
// published copy, which the renderer's thread reads under the record's sequence number.

namespace {
    // An actor that asked for the point light, with its last request as a light of the record.
    struct Requester {
        const LiveActor* mActor;
        NebulaRtLight mLight;
        u32 mStep;
    };

    // A requester silent for more movement passes than this keeps its light only while the game clips it: a clipped actor
    // runs no control, which is where it asks. One that died, or that the game runs but that stopped asking, lets its light
    // go. Counted in passes (step()), not draws: a paused or stopped scene draws on with no actor running, and its lamps
    // stay lit as the game's own point light does (LightPointCtrl fades only in LightDirector::movement).
    const u32 cRequestGap = 2;
    const u32 cRequesterMax = 256;

    Requester sRequesters[cRequesterMax];
    u32 sRequesterCount;
    u32 sRequestsDropped;  // requests in this frame's span that found no room
    const LiveActor* sStarCore;
    struct Part {
        const LiveActor* mActor;
        f32 (*mDark)(const LiveActor*);
    };
    const u32 cPartMax = 128;  // the Observatory's stage holds 29
    Part sParts[cPartMax];
    u32 sPartCount;
    NebulaRtLight sSun;
    u32 sSunStep;  // the movement pass the sun was last placed in
    bool sSunPlaced;  // the sun was placed in this scene
    u32 sStep;  // movement passes run (step())
    bool sOpen;  // between frame() and publish()
    u32 sLastCuts;

    // A form's own light (the tracer's alone; the game draws none): about the player's body's middle, cFormLift above his
    // feet against his gravity, as wide as his body, so it lights the ground and walls about him standing as in flight.
    // Fire's warm orange (his fireballs' colour, rt_glow.tsv mariofireball) and the Red Star's crimson gold, in candela.
    const f32 cFormLift = 80.0f, cFormRadius = 70.0f;
    const f32 cFireCandela = 300.0f, cFlyingCandela = 400.0f;

    // Whether the host's ray tracing draws (nebula_rt_set_tracing): set from the renderer's side, echoed in the record and
    // read by no game code (W3/T11). A file-scope word, no function-local static. 0 is what every run starts with and what
    // a replay sees.
    u32 sTracing;
    // What the host's picture takes from the frame list itself (nebula_picture_takes; RtSignals.h): read by draw code
    // alone, to hand over one form of a footprint or a screen effect. A file-scope word; 0 at every start.
    u32 sPictureTakes;

    // What is being made, and what the renderer reads (version and size fixed from the start).
    NebulaRtSignals sWork;
    NebulaRtSignals sOut = {NEBULA_RT_SIGNALS_VERSION, static_cast< u32 >(sizeof(NebulaRtSignals))};

    f32 channel(u8 value) {
        return static_cast< f32 >(value) / 255.0f;
    }

    NebulaRtLight lightOf(u64 id, u32 kind, const Vec3f& rPosition, f32 r, f32 g, f32 b, f32 reach, f32 radius) {
        NebulaRtLight light = {};
        light.id = id;
        light.kind = kind;
        light.position[0] = rPosition.x;
        light.position[1] = rPosition.y;
        light.position[2] = rPosition.z;
        light.color[0] = r;
        light.color[1] = g;
        light.color[2] = b;
        light.reach = reach;
        light.radius = radius;
        return light;
    }
};  // namespace

// The record's pointer, for the host's side to find in the loaded module (runtime/src/rt_game_bridge.cpp).
extern "C" NEBULA_GAME_API const NebulaRtSignals* nebula_rt_signals(void) {
    return &sOut;
}

// The host says whether ray tracing is drawing this frame (any non-zero value: yes). The record echoes it; no game code
// reads it.
extern "C" NEBULA_GAME_API void nebula_rt_set_tracing(uint32_t on) {
    const u32 value = on != 0 ? 1u : 0u;
#if defined(__clang__) || defined(__GNUC__)
    __atomic_store_n(&sTracing, value, __ATOMIC_RELAXED);
#else
    std::atomic_ref< u32 >(sTracing).store(value, std::memory_order_relaxed);
#endif
}

// The host says what its picture takes from the frame list itself (NEBULA_PICTURE_TAKES_* bits).
extern "C" NEBULA_GAME_API void nebula_picture_takes(uint32_t bits) {
#if defined(__clang__) || defined(__GNUC__)
    __atomic_store_n(&sPictureTakes, bits, __ATOMIC_RELAXED);
#else
    std::atomic_ref< u32 >(sPictureTakes).store(bits, std::memory_order_relaxed);
#endif
}

namespace GameLightSignal {
    u32 pictureTakes() {
        // svc.display: a display's picture takes nothing from the list, so the game draws it all.
        if (luma::display::current() >= 0) {
            return 0u;
        }
#if defined(__clang__) || defined(__GNUC__)
        return __atomic_load_n(&sPictureTakes, __ATOMIC_RELAXED);
#else
        return std::atomic_ref< u32 >(sPictureTakes).load(std::memory_order_relaxed);
#endif
    }

    void sceneStart() {
        sRequesterCount = 0;
        sRequestsDropped = 0;
        sStarCore = nullptr;
        sPartCount = 0;
        sSunPlaced = false;
        sWork.scene_serial++;
        sWork.steady_frames = 0;
    }

    void step() {
        sStep++;
    }

    void frame() {
        sOpen = true;
        RtRecord::beginFrame(sWork);
        sWork.light_overflow = sRequestsDropped;
        sRequestsDropped = 0;
#if defined(__clang__) || defined(__GNUC__)
        sWork.tracing = __atomic_load_n(&sTracing, __ATOMIC_RELAXED) != 0 ? 1u : 0u;
#else
        sWork.tracing = std::atomic_ref< u32 >(sTracing).load(std::memory_order_relaxed) != 0 ? 1u : 0u;
#endif

        // The visible sun: placed each step by BrightSun::control.
        if (sSunPlaced && sStep - sSunStep <= cRequestGap) {
            RtRecord::addLight(sWork, sSun);
        }
        if (sStarCore != nullptr && !MR::isDead(sStarCore)) {
            const Vec3f& p = sStarCore->mPosition;
            RtRecord::addLight(sWork, lightOf(NebulaHost::objectId(sStarCore), NEBULA_RT_LIGHT_STAR_CORE, p, 1.0f, 1.0f, 1.0f, 0.0f,
                                              sStarCore->mScale.x));
        }
        // Every lamp asked for in the last steps, and those of actors clipped now (a clipped actor runs no control, so
        // asks no more).
        for (u32 i = 0; i < sRequesterCount;) {
            Requester& r = sRequesters[i];
            if (sStep - r.mStep > cRequestGap) {
                if (MR::isDead(r.mActor) || !MR::isClipped(r.mActor)) {
                    sRequesters[i] = sRequesters[--sRequesterCount];
                    continue;
                }
            }
            RtRecord::addLight(sWork, r.mLight);
            i++;
        }

        // The landing cue's input: where the player's feet are, and his gravity.
        const Vec3f* pFeet = MR::getPlayerPos();
        const Vec3f* pGravity = MR::getPlayerGravity();
        if (pFeet != nullptr && pGravity != nullptr) {
            sWork.landing.valid = 1;
            sWork.landing.feet[0] = pFeet->x;
            sWork.landing.feet[1] = pFeet->y;
            sWork.landing.feet[2] = pFeet->z;
            sWork.landing.gravity[0] = pGravity->x;
            sWork.landing.gravity[1] = pGravity->y;
            sWork.landing.gravity[2] = pGravity->z;
            // Read only: whether he stands on ground (the airborne landing cue gives way to it on any ground's shape).
            sWork.landing.flags = MR::isOnGroundPlayer() ? NEBULA_RT_LANDING_ON_GROUND : 0u;
        } else {
            sWork.landing.valid = 0;
            sWork.landing.flags = 0u;
        }

        // The player's form's light: read only (his form and place), never written.
        const MarioActor* pPlayer = MarioAccess::getPlayerActor();
        if (pPlayer != nullptr && pFeet != nullptr && pGravity != nullptr && !MR::isDead(pPlayer) && !MR::isHiddenModel(pPlayer) &&
            (pPlayer->mPlayerMode == PlayerMode_Fire || pPlayer->mPlayerMode == PlayerMode_Foo)) {
            const bool fire = pPlayer->mPlayerMode == PlayerMode_Fire;
            const Vec3f middle(pFeet->x - pGravity->x * cFormLift, pFeet->y - pGravity->y * cFormLift, pFeet->z - pGravity->z * cFormLift);
            NebulaRtLight light = fire ? lightOf(NebulaHost::objectId(pPlayer), NEBULA_RT_LIGHT_PLAYER, middle, 1.0f, 0.5f, 0.15f, 0.0f, cFormRadius)
                                       : lightOf(NebulaHost::objectId(pPlayer), NEBULA_RT_LIGHT_PLAYER, middle, 1.0f, 0.42f, 0.2f, 0.0f, cFormRadius);
            light.candela = fire ? cFireCandela : cFlyingCandela;
            RtRecord::addLight(sWork, light);
        }
    }

    void publish() {
        if (!sOpen) {
            return;
        }
        sOpen = false;
        // The camera's cuts, as the frame list counts them; a cut or a new scene restarts the steady count.
        const u32 cuts = MotionSignal::cameraCuts();
        sWork.camera_epoch = cuts;
        sWork.steady_frames = cuts != sLastCuts || sWork.steady_frames == 0 ? 1u : sWork.steady_frames + 1u;
        sLastCuts = cuts;
        for (u32 i = 0; i < sPartCount; i++) {
            const LiveActor* pActor = sParts[i].mActor;
            if (MR::isDead(pActor) || pActor->mModelManager == nullptr) {
                continue;
            }
            const f32 dark = sParts[i].mDark(pActor);
            if (dark > 0.0f) {
                const NebulaRtDarkPart part = {pActor->mModelManager->getModel()->getSlot(), dark};
                RtRecord::addDarkPart(sWork, part);
            }
        }
        RtRecord::publish(sOut, sWork);
    }

    void sun(const Vec3f& rPosition) {
        sSun = lightOf(1, NEBULA_RT_LIGHT_SUN, rPosition, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f);
        sSunStep = sStep;
        sSunPlaced = true;
    }

    void registerStarCore(const LiveActor* pCore) {
        sStarCore = pCore;
    }

    void registerPart(const LiveActor* pPart, f32 (*pDark)(const LiveActor*)) {
        if (sPartCount < cPartMax) {
            sParts[sPartCount++] = {pPart, pDark};
        }
    }

    // LightPointCtrl blends its light with a falloff that halves it at 15 sqrt(b / (1 - b)).
    void pointRequest(const LiveActor* pActor, const Vec3f& rPosition, Color8 color, f32 brightness, f32 radius) {
        const f32 clamped = brightness >= 0.95f ? (brightness <= 0.999999f ? brightness : 0.999999f) : 0.95f;
        const NebulaRtLight light = lightOf(NebulaHost::objectId(pActor), NEBULA_RT_LIGHT_ACTOR, rPosition, channel(color.r), channel(color.g),
                                            channel(color.b), 15.0f * __builtin_sqrtf(clamped / (1.0f - clamped)), radius);
        Requester* slot = nullptr;
        for (u32 i = 0; i < sRequesterCount && slot == nullptr; i++) {
            if (sRequesters[i].mActor == pActor) {
                slot = &sRequesters[i];
            }
        }
        if (slot == nullptr) {
            if (sRequesterCount >= cRequesterMax) {
                sRequestsDropped++;
                return;
            }
            slot = &sRequesters[sRequesterCount++];
        }
        slot->mActor = pActor;
        slot->mLight = light;
        slot->mStep = sStep;
    }

    void modLight(u64 id, const f32 position[3], const f32 colour[3], f32 reach, f32 candela, f32 radius, u32 flags) {
        if (!sOpen) {
            return;
        }
        NebulaRtLight light = {};
        light.id = id;
        light.kind = NEBULA_RT_LIGHT_MOD;
        light.flags = (flags & 1u) != 0 ? static_cast< u32 >(NEBULA_RT_LIGHT_CASTS) : 0u;
        for (u32 c = 0; c < 3; c++) {
            light.position[c] = position[c];
            light.color[c] = colour[c];
        }
        light.reach = reach;
        light.candela = candela;
        light.radius = radius;
        RtRecord::addLight(sWork, light);
    }

    void dropShadow(const Vec3f& rPosition, const Vec3f& rDirection, f32 length, u32 caster, u32 volume) {
        if (!sOpen) {
            return;
        }
        NebulaRtDropShadow drop = {};
        drop.position[0] = rPosition.x;
        drop.position[1] = rPosition.y;
        drop.position[2] = rPosition.z;
        drop.length = length;
        drop.direction[0] = rDirection.x;
        drop.direction[1] = rDirection.y;
        drop.direction[2] = rDirection.z;
        drop.caster = caster;
        drop.volume = volume;
        RtRecord::addDropShadow(sWork, drop);
    }
};  // namespace GameLightSignal
