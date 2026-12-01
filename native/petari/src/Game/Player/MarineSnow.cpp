#include "Game/Player/MarineSnow.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Render/GameTexture.hpp"

namespace {
    // The cell's opacity is the draw's constant (flakes.constants[1]), not a vertex colour.
    void sendFlake(VertexPCT*& rVtx, const Vec3f& rPoint, f32 s, f32 t) {
        *rVtx++ = {rPoint.x, rPoint.y, rPoint.z, Rgba8(255), s, t};
    }

    // The draw object of the cell at world cell (x, y, z): the same cell is the same object from step to step, whichever
    // cells around the player are drawn and wherever the player's own cell is.
    u32 cellObject(s32 x, s32 y, s32 z) {
        u32 h = static_cast< u32 >(x) * 73856093u ^ static_cast< u32 >(y) * 19349663u ^ static_cast< u32 >(z) * 83492791u;
        h ^= h >> 15;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12;
        return h | 0x80000000u;
    }
}  // namespace

MarineSnow::MarineSnow() : mParticleCount(16), mParticlePositions(new Vec3f[mParticleCount]), mCellSize(1000.0f) {
    for (s32 idx = 0; idx < mParticleCount; idx++) {
        Vec3f randVec;
        // Drawn z, y, x: the console's right-to-left order of the arguments (as the Windows build's), on every platform.
        f32 z = MR::getRandom() * mCellSize;
        f32 y = MR::getRandom() * mCellSize;
        f32 x = MR::getRandom() * mCellSize;
        randVec.set(x, y, z);
        mParticlePositions[idx] = randVec;
    }

    mFadeStep = 0;

    mTexture = new GameTexture(MR::loadTexFromArc("MarineSnow"));
}

void MarineSnow::view() {
    if (mFadeStep < 60) {
        mFadeStep++;
    }
}

void MarineSnow::clear() {
    if (mFadeStep != 0) {
        mFadeStep--;
    }
}

void MarineSnow::draw(const Vec3f& rPosition, const Vec3f& rUp, f32 surfaceDistance) const {
    if (mFadeStep == 0) {
        return;
    }

    f32 fadeRate = static_cast< f32 >(mFadeStep) / 60.0f;

    s32 cellX = static_cast< s32 >((rPosition.x + mCellSize / 2.0f) / mCellSize);
    s32 originX = cellX * mCellSize;
    s32 cellY = static_cast< s32 >((rPosition.y + mCellSize / 2.0f) / mCellSize);
    s32 originY = cellY * mCellSize;
    s32 cellZ = static_cast< s32 >((rPosition.z + mCellSize / 2.0f) / mCellSize);
    s32 originZ = cellZ * mCellSize;

    SiteMaterial material;
    TDDraw::setupNative(&material, 0, 1, 0);
    material.setDepth(true, NEBULA_COMPARE_LEQUAL, false);
    material.mState.point_size = 4.5f;

    static u8 phase = 0;
    phase = (phase + 1) & 3;
    u32 pointCount;
    u32 start = (mParticleCount / 2) * phase;
    u32 end = start + mParticleCount / 2;
    pointCount = mParticleCount;

    Vec3f cameraForward = -MR::getCamZdir();
    Vec3f cameraUp = MR::getCamYdir();

    Vec3f billboardRight;
    billboardRight.cross(cameraForward, cameraUp);
    MR::normalizeOrZero(&billboardRight);

    Vec3f billboardUp;
    billboardUp.cross(billboardRight, cameraForward);
    MR::normalizeOrZero(&billboardUp);

    Vec3f diagonalUp = (billboardRight + billboardUp) * 10.0f;
    Vec3f diagonalDown = (billboardRight - billboardUp) * 10.0f;

    // Each cell draws as an object of its own (the caller's slot, a generation from the cell's place in the world), and
    // the caller's object and numbers are back when the snow is done: a cell left out, or the player crossing into
    // another cell, renumbers neither the other cells nor what the caller draws after.
    const u32 callerSlot = Frame::objectSlot();
    const u32 callerGeneration = Frame::objectGeneration();
    const u32 callerPart = Frame::nextPart();

    // runtime/src/render/materials/tex_vertex_alpha.hlsl: the flake texture, its alpha times the cell's opacity (the
    // constant alpha scale, so a generated frame blends the fade of a cell between two steps); blended by alpha, depth
    // tested. The vertices' alpha is 1.
    SiteMaterial flakes;
    TDDraw::setupNative(&flakes, 1, 1, 0);
    flakes.setShader(NEBULA_SHADER_TEX_VERTEX_ALPHA);
    flakes.constants[0] = 1.0f;
    flakes.setDepth(true, NEBULA_COMPARE_LEQUAL, false);
    flakes.setTexture(0, mTexture);

    for (s32 i = -4; i < 4; i++) {
        for (s32 j = -4; j < 4; j++) {
            for (s32 k = -4; k < 4; k++) {
                Vec3f cellOrigin;
                cellOrigin.x = originX + i * mCellSize;
                cellOrigin.y = originY + j * mCellSize;
                cellOrigin.z = originZ + k * mCellSize;
                Vec3f surfaceOffset = cellOrigin + rUp * mCellSize - rPosition;

                if (surfaceOffset.dot(rUp) > surfaceDistance) {
                    continue;
                }

                f32 cellDistance = (i >= 0 ? i : -i) + (j >= 0 ? j : -j) + (k >= 0 ? k : -k);

                s32 particleStride = 1;
                if (cellDistance > 3.0f) {
                    particleStride = 2;
                }

                if (cellDistance > 5.0f) {
                    particleStride = 4;
                }

                if (cellDistance > 8.0f) {
                    particleStride = 8;
                }

                f32 opacity = 1.0f - cellDistance / 12.0f;
                if (opacity < 0.0f) {
                    opacity = 0.0f;
                }

                opacity *= opacity * opacity;
                u32 alpha = 242.0f * opacity * fadeRate;

                if (alpha == 0) {
                    continue;
                }

                Frame::setObject(callerSlot, ::cellObject(cellX + i, cellY + j, cellZ + k));
                flakes.constants[1] = static_cast< f32 >(alpha) / 255.0f;
                TypedDraw site(flakes, MR::tmpMtxTrans(cellOrigin), TypedDraw::cGameCamera);
                if (Frame::paths().of(RenderPath::Group_SiteWide) == RenderPath::Path_New) {
                    // The cell's flakes at its stride, one draw: band quads whose corners face the picture's view
                    // (binormal z 3: the view's right and up by +-10), made once (R4.5).
                    const u32 which = particleStride == 1 ? 0u : particleStride == 2 ? 1u : particleStride == 4 ? 2u : 3u;
                    SiteStateMesh< VertexBand >& rFlakes = mFlakes[which];
                    if (!rFlakes.held()) {
                        rFlakes.begin();
                        for (s32 point = 0; point < mParticleCount; point += particleStride) {
                            const Vec3f& rAt = mParticlePositions[point];
                            VertexBand* pOut = rFlakes.quads(4);
                            const f32 corners[4][4] = {{-10.0f, 10.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 1.0f, 0.0f}, {10.0f, -10.0f, 1.0f, 1.0f},
                                                       {-10.0f, -10.0f, 0.0f, 1.0f}};
                            for (u32 c = 0; c < 4; c++) {
                                *pOut++ = {rAt.x, rAt.y, rAt.z, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, corners[c][0], corners[c][1], 3.0f, Rgba8(255u),
                                           corners[c][2], corners[c][3]};
                            }
                        }
                        rFlakes.send();
                    }
                    rFlakes.drawBand(site);
                    continue;
                }

                u16 lastParticle;
                u16 firstParticle;

                if (opacity > 3.0f) {
                    firstParticle = start;
                    lastParticle = end;
                } else {
                    firstParticle = 0;
                    lastParticle = pointCount;
                }

                for (u16 point = firstParticle; point < lastParticle; point += particleStride) {
                    // A flake keeps its number when the cell's stride (its distance from the player) changes.
                    site.setPart(point);
                    VertexPCT* vtx = site.vertices< VertexPCT >(NEBULA_PRIMITIVE_QUADS, 4);
                    {
                        sendFlake(vtx, mParticlePositions[point] - diagonalDown, 0.0f, 0.0f);

                        sendFlake(vtx, mParticlePositions[point] + diagonalUp, 1.0f, 0.0f);

                        sendFlake(vtx, mParticlePositions[point] + diagonalDown, 1.0f, 1.0f);

                        sendFlake(vtx, mParticlePositions[point] - diagonalUp, 0.0f, 1.0f);
                    }
                }
            }
        }
    }

    Frame::setObject(callerSlot, callerGeneration);
    Frame::setPart(callerPart);
}

