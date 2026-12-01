#pragma once

#include <nebula_geometry.hpp>
#include "Game/Render/TypedDraw.hpp"

class GameTexture;

class MarineSnow {
public:
    MarineSnow();

    void view();
    void clear();
    void draw(const Vec3f& rPosition, const Vec3f& rUp, f32 surfaceDistance) const;

    u32 mParticleCount;
    Vec3f* mParticlePositions;
    f32 mCellSize;
    u16 mFadeStep;
    GameTexture* mTexture;
    // The flakes as band quads facing the picture's view (R4.5): every flake, every second, fourth, eighth (a cell's
    // stride), made once.
    mutable SiteStateMesh< VertexBand > mFlakes[4];
};
