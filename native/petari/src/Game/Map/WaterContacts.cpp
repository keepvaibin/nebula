#include "Game/Map/WaterContacts.hpp"
#include "Game/LiveActor/AllLiveActorGroup.hpp"
#include "Game/LiveActor/Binder.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/HitSensorInfo.hpp"
#include "Game/LiveActor/HitSensorKeeper.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/ObjUtil.hpp"

// No local statics here (a game module's runtime-initialised local static fails): every buffer is plain, zero at load.
namespace {
    // A body as big as a boat at most: the stage's own big pieces (an ocean, a floor that dips into the sea) are the
    // water's or the scene's, not a body moving through it.
    const f32 cMostRadius = 600.0f;
    // Farther from the camera than this a body's ripple is under a pixel; the area checks are not made for it.
    const f32 cFarthest = 12000.0f;
    // A sphere resting on the surface (IceStep's tile, its body's bottom at the water) reaches past it by this share.
    const f32 cReach = 1.25f;
    const u32 cMostSeen = 512u;  // bodies checked a step, nearest kept

    struct Seen {
        const LiveActor* mActor;
        NebulaWaterContact mContact;
        f32 mDistance;
    };

    Seen sSeen[cMostSeen];
    u32 sSeenCount;
    // The last step's bodies, for each one's `last`; and the step's list.
    const LiveActor* sLastActors[NEBULA_WATER_CONTACTS_MOST];
    Vec3f sLastPlaces[NEBULA_WATER_CONTACTS_MOST];
    u32 sLastCount;
    NebulaWaterContact sReady[NEBULA_WATER_CONTACTS_MOST];
    u32 sReadyCount;

    bool body(const LiveActor* pActor, Vec3f* pMiddle, f32* pRadius) {
        const HitSensorKeeper* pKeeper = pActor->getSensorKeeper();
        const HitSensor* pSensor = nullptr;
        if (pKeeper != nullptr && pKeeper->mSensorInfosSize > 0 && pKeeper->getNthSensorInfo(0) != nullptr) {
            pSensor = pKeeper->getNthSensorInfo(0)->mSensor;
        }
        if (pActor->mBinder != nullptr) {
            *pMiddle = pActor->mPosition;
            *pRadius = pActor->mBinder->mRadius;
        } else if (pSensor != nullptr) {
            *pMiddle = pSensor->mPosition;
            *pRadius = pSensor->mRadius;
        } else {
            return false;
        }
        return *pRadius > 0.0f && *pRadius <= cMostRadius;
    }

    bool last(const LiveActor* pActor, Vec3f* pPlace) {
        for (u32 i = 0; i < sLastCount; i++) {
            if (sLastActors[i] == pActor) {
                *pPlace = sLastPlaces[i];
                return true;
            }
        }
        return false;
    }
};  // namespace

namespace WaterContacts {
    void gather() {
        AllLiveActorGroup* pGroup = MR::getAllLiveActorGroup();
        sSeenCount = 0;
        if (pGroup != nullptr) {
            const LiveActor* pPlayer = MarioAccess::getPlayerActor();
            const Vec3f eye = MR::getCamPos();
            for (s32 i = 0; i < pGroup->getObjNum(); i++) {
                const LiveActor* pActor = pGroup->getActor(i);
                if (pActor == nullptr || pActor == pPlayer || pActor->mFlag.mIsDead || pActor->mFlag.mIsClipped) {
                    continue;
                }
                Vec3f middle;
                f32 radius;
                if (!body(pActor, &middle, &radius)) {
                    continue;
                }
                const f32 distance = middle.distance(eye);
                if (distance > cFarthest) {
                    continue;
                }
                // Down is the body's gravity (a sphere's sea is around a planet); one with none takes the stage's down.
                Vec3f down = pActor->mGravity;
                if (down.squared() < 0.25f) {
                    down = Vec3f(0.0f, -1.0f, 0.0f);
                }
                const Vec3f reach = down * (radius * cReach);
                if (MR::isInWater(middle + reach) == MR::isInWater(middle - reach)) {
                    continue;
                }
                // Full: the farthest seen gives way to a nearer one.
                u32 slot = sSeenCount;
                if (sSeenCount == cMostSeen) {
                    slot = 0;
                    for (u32 k = 1; k < sSeenCount; k++) {
                        if (sSeen[k].mDistance > sSeen[slot].mDistance) {
                            slot = k;
                        }
                    }
                    if (sSeen[slot].mDistance <= distance) {
                        continue;
                    }
                } else {
                    sSeenCount++;
                }
                Seen& rSeen = sSeen[slot];
                Vec3f before;
                if (!last(pActor, &before)) {
                    before = middle - pActor->mVelocity;
                }
                rSeen.mActor = pActor;
                rSeen.mDistance = distance;
                rSeen.mContact.last[0] = before.x;
                rSeen.mContact.last[1] = before.y;
                rSeen.mContact.last[2] = before.z;
                rSeen.mContact.now[0] = middle.x;
                rSeen.mContact.now[1] = middle.y;
                rSeen.mContact.now[2] = middle.z;
                rSeen.mContact.radius = radius;
                rSeen.mContact.reserved = 0;
            }
        }
        // Nearest first: the 64 nearest by selection (a step lists a few at most).
        sReadyCount = 0;
        sLastCount = 0;
        while (sReadyCount < NEBULA_WATER_CONTACTS_MOST && sReadyCount < sSeenCount) {
            u32 nearest = sReadyCount;
            for (u32 k = sReadyCount + 1; k < sSeenCount; k++) {
                if (sSeen[k].mDistance < sSeen[nearest].mDistance) {
                    nearest = k;
                }
            }
            const Seen pick = sSeen[nearest];
            sSeen[nearest] = sSeen[sReadyCount];
            sSeen[sReadyCount] = pick;
            sReady[sReadyCount] = pick.mContact;
            sLastActors[sLastCount] = pick.mActor;
            sLastPlaces[sLastCount] = Vec3f(pick.mContact.now[0], pick.mContact.now[1], pick.mContact.now[2]);
            sLastCount++;
            sReadyCount++;
        }
        Frame::setWaterContacts(sReady, sReadyCount);
    }

    void clear() {
        sSeenCount = 0;
        sLastCount = 0;
        sReadyCount = 0;
    }
};  // namespace WaterContacts
