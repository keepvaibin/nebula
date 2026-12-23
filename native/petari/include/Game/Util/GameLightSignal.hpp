#pragma once

#include "Game/Util/Color.hpp"
#include <nebula_geometry.hpp>
#include <nebula_math.h>

class LiveActor;

// Nebula: what the game tells a ray tracer, in a record of its own (Game/Util/RtSignals.h, exported as
// nebula_rt_signals). It is not the frame list, and nothing in the game reads it: the objects that own a signal write it
// as they run, GameScene::draw3D opens it at its begin and publishes it at its end.
namespace GameLightSignal {
    // LightDirector's construction: a new scene, before its actors are made.
    void sceneStart();
    // GameScene::draw3D's begin: opens this frame's record (the sun, the star core, the lamps asked for, the landing
    // cue's input), then the mods' lights (luma::draw::light::frame) add theirs.
    void frame();
    // GameScene::draw3D's end: the record is whole; the renderer's reads see it from here.
    void publish();
    // LightDirector::movement: one pass of the scene's movement. None runs while the pause menu or the galaxy map is
    // open or the scene stops for a hit, so the actors asking for lamps ask nothing then; a lamp's and the sun's age is
    // counted in these passes, never in draws, and they hold with the scene (as the game's own point light does).
    void step();

    // BrightSun::control: the visible sun at `rPosition`.
    void sun(const Vec3f& rPosition);
    // AstroCore::init: the Comet Observatory's star core.
    void registerStarCore(const LiveActor* pCore);
    // An actor of a part the game can hold switched off (the Comet Observatory's), once, at its init: every publish asks
    // `pDark` how much of it is still off (RtSignals.h NebulaRtDarkPart).
    void registerPart(const LiveActor* pPart, f32 (*pDark)(const LiveActor*));
    // LightPointCtrl::requestPointLight: an actor asking for the game's one point light, its brightness at the reference
    // distance and its body's radius (0: a point). Every actor asking is a light of the record, chosen or not.
    void pointRequest(const LiveActor* pActor, const Vec3f& rPosition, Color8 color, f32 brightness, f32 radius);
    // luma::draw::light::frame: a mod's light (draw.light), `flags` the LumaDrawLightDesc's.
    void modLight(u64 id, const f32 position[3], const f32 colour[3], f32 reach, f32 candela, f32 radius, u32 flags);
    // ShadowVolumeDrawer::draw: a drop shadow drawn as a volume now (while the scene's draw is open).
    void dropShadow(const Vec3f& rPosition, const Vec3f& rDirection, f32 length, u32 caster, u32 volume);

    // What the host's picture takes from the frame list itself (RtSignals.h NEBULA_PICTURE_TAKES_*), for draw code
    // alone: a footprint's and a screen effect's form.
    u32 pictureTakes();
};  // namespace GameLightSignal
