#pragma once

#include "Game/Util/Color.hpp"
#include "Game/Render/FrameList.hpp"
#include <nebula_geometry.hpp>
#include <NebulaGpu.h>
#include <nebula_math.h>

class LiveActor;

struct PointLightInfo {
    Vec mPos;
    NebulaColor8 mColor;
    f32 mRefDistance;
    f32 mRefBrightness;
    LightFalloff mDistAttnFn;
    // A mod's spotlight (draw.light 1.1): its axis (unit, world) and the angle to its edge; 0 degrees all round, as
    // every light of the game's.
    f32 mAxis[3];
    f32 mCone;
};

// One asker's point light (its key: an actor, or a mod's light of draw.light). It fades in over its blend time when its
// owner first asks, follows each request while lit, and fades out when the owner stops asking: as the game's one point
// light did for the nearest asker, now for every asker at once.
struct PointLightFade {
    PointLightFade();

    // Unasked and dark, as before any request (its record kept: the light it last loaded).
    void reset();
    void clear(PointLightInfo* pInfo);
    void update();
    void blend(f32 t);

    const void* mKey;     // compared only, never read through; null: a free slot
    bool mAsked;          // asked since the last choice
    f32 mAskedDistance;   // the nearest of those requests, to the player (the one taken)
    bool mOn;             // asked at the last choice
    bool mWasOn;          // asked at the choice before the blend in progress
    s32 mStep;            // the blend's step; -1: none in progress
    s32 mBlendTime;
    PointLightInfo mCurrent;
    PointLightInfo mTarget;
    PointLightInfo mPrevious;
    Frame::LightRecord mRecord;  // mCurrent as a light (LightFunction::recordPointLight)
};

class LightPointCtrl {
public:
    LightPointCtrl();

    // Every point light into the lights draws take: slot 0 at number 4, the others after the eight numbers
    // (Frame::usePointLights).
    void loadPointLight();
    void update();
    void requestPointLight(const LiveActor* pActor, Vec3f pos, Color8 color, f32 intensity, s32 duration);
    // A request by any owner (`pKey`: an actor, or a mod's light of draw.light), `distance` from it to the player now.
    // Every owner asking is lit, each fading on its own; of an owner's requests since the last choice the nearest is taken.
    void requestPointLightBy(const void* pKey, f32 distance, Vec3f pos, Color8 color, f32 intensity, s32 duration,
                             const f32* pAxis = nullptr, f32 cone = 0.0f);
    // Whether the owner's light is lit now.
    bool isLit(const void* pKey) const;

private:
    PointLightFade* find(const void* pKey) const;
    void recordLoaded();

    // The lights by slot: a slot keeps its number while its light lasts (a light that moves between numbers would be
    // mixed with another between two steps). Slot 0 is always there: unasked, it loads the dark light number 4 always had.
    PointLightFade* mFades;
    const Frame::LightRecord** mLoaded;  // each slot's record, for a load (recordLoaded)
    u32 mFadeCount;                      // the slots up to the last in use
    u32 mFadeRoom;
    Frame::LightRecord mFreeRecord;      // a free slot's light: none
};
