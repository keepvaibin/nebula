#pragma once

#include <NebulaGpuTypes.h>
#include <nebula_geometry.hpp>
#include "Game/Particle/ParticleMotion.hpp"

class EmitterCore;
class GameTexture;
class ParticleCore;
struct EmitterWork;
struct ParticleList;
struct SiteMaterial;

// An emitter's particles as draws (ParticleDraw.cpp): every particle a shape (NebulaParticleShape), its place in the world
// now and a game frame ago and what its kind needs, the vertex stage building it from the camera of the picture drawn
// (runtime/src/render/materials/particle_shapes.hlsl); no eye-space matrix is made here. A run ends at a new image, size
// or material.
namespace ParticleDraw {
    // The camera the emitters that follow are seen through.
    void camera(const f32 (*pMtx)[4]);
    // A new material.
    void begin();
    void flush();
    // The name the drawn effect's items carry.
    void setSource(u32 source);
    // What the corners that follow are drawn as: a strip stands alone, of `stripeCount` particles; others join the same
    // kind.
    void primitive(u8 primitive, u32 stripeCount = 0);
    // The particle being drawn: where it was a frame ago comes from it.
    void particle(ParticleCore* pParticle);
    // Its emitter, whose scale its velocity moves it by.
    void emitter(const EmitterCore* pEmitter);
    // Whether nothing the particle drew stands a game frame before this draw (its first, or its first again).
    bool isFirst();
    // The camera's rows (camera).
    const f32 (*cameraRows())[4];
    // Corner `index` (0-3) of the particle, given in the world.
    void corner(u32 index, f32 x, f32 y, f32 z, f32 s, f32 t);
    // Its texture coordinates: the corner's own, or two rows of the shape's coordinate animation.
    void clearCoord();
    void coordRows();
    // The image in the shape's place: a new one ends the run, and shows over from the one the particle had.
    void image(EmitterWork* pWork, s32 image);

    // The particle as a shape of `kind` (NEBULA_PARTICLE_*) at `rAt` in the world, its values a, b, c (no camera in them);
    // `crossed`, the material's second quad too. `pFirst`: for a first shape (isFirst), its values a game frame before.
    void shape(u32 kind, const Vec3f& rAt, const ParticleShapeValues& rValues, bool crossed, const ParticleShapeValues* pFirst);
    // The coordinates' animation frame for the rows that follow; a point's or line's size in lines of the 456-line
    // picture.
    void setCoordFrame(f32 frame);
    void size(f32 pixels);
    // The emitter's projection of a place in the view (its type 1 or 2) for the shapes' coordinates, once a draw.
    void projection(EmitterWork* pWork);
}  // namespace ParticleDraw

// P-262: the base axis of the particles of `pList` rebuilt once a step, as the draws that face along it did (they only
// read it now): `kind` 1 the direction shapes, 2 a stripe, 3 a crossed stripe; 0 none.
void ParticleRebuildAxes(EmitterWork* pWork, ParticleList* pList, u32 dirType, u32 kind);

// The particle material (runtime/src/render/materials/particle.hlsl) and the colours the emitter and particle functions
// set: prm and env, which travel on the particles and carry over from one emitter to the next.
namespace ParticleMaterial {
    const SiteMaterial& material();
    // In lines of a 456-line picture; the texture spreads by a texel across the width.
    void lineWidth(f32 pixels);
    void pointSize(f32 pixels);
    // The texture in the particle material's slot: 0 the shape, 1 a child's, 2 the indirect map, 3 the second, then the
    // shape's a game frame ago and the scene's depth.
    enum { Slot_ImageBefore = 4, Slot_SceneDepth = 5, Slot_Num = 6 };
    void texture(u32 slot, const SiteTexture* pTexture);
    // The colours as R << 24 | G << 16 | B << 8 | A.
    u32 prmWord();
    u32 envWord();
    // Whether the emitter being drawn is made of bubbles (ParticleLight::mBubbles).
    bool bubbles();
    // The material's colour mode (particle.hlsl params.x: how prm, env and the texture mix).
    u32 colourMode();
    void prm(const NebulaColor8& rColor);
    void env(const NebulaColor8& rColor);
    void prmEnv(const NebulaColor8& rPrm, const NebulaColor8& rEnv);
    // The emitter's projection rows, now and a game frame ago (particle.hlsl's prj, R4.4).
    void projection(const f32 (*pRows)[4], const f32 (*pBefore)[4]);
    // Whether the run's image is another than a game frame ago (Slot_ImageBefore).
    void imageChanges(bool changes);
    // The depth of the scene the emitters that follow are drawn over (Frame::copyDepth), or null: none to fade toward.
    void sceneDepth(const GameTexture* pDepth);
    // What the emitter's particles are made of and the light where it is (ParticleLighting), for its draw.
    void light(const EmitterCore* pEmitter);
}  // namespace ParticleMaterial
