#include <nebula_game_api.h>
#include "Game/Map/OceanRingPipeInside.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Map/OceanRingPipe.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const f32 sTexRateU0 = 0.08f;
    const f32 sTexRateV0 = 0.3f;
    const f32 sTexRateU1 = 0.04f;
    const f32 sTexRateV1 = 0.3f;
    const f32 sTexSpeedU0 = -0.006f;
    const f32 sTexSpeedU1 = -0.006f;
    const f32 sIndirectScale = 0.3f;
    const f32 sTexSpeedV0 = 0.0f;
    const f32 sTexSpeedV1 = 0.0f;
    // 1024 repeats: below 2^10 a float holds a scroll to 2^-14 of a repeat (a sixteenth of a texel of a 1024 map), and a
    // step of 0.001 keeps its rate within 3%.
    const f32 cScrollBound = 1024.0f;
    // T1/T2 (audit 01 2.5; audit 03 W3): a visual scroll or angle is a running sum, never wrapped, so the renderer's
    // pictures between two game steps never sweep back across a repeat. It is kept within `bound`, a whole number of
    // repeats chosen so the value stays exact to far under a texel (scrolls) or inside the range the shaders' sine and
    // cosine are specified over (angles). Taking `bound` off is exact (Sterbenz: the value is within [bound, 2 bound])
    // and shows the same texels and the same angle; `rRebased` is set on that step, so the owner can start a new motion
    // life and the step is shown at its own value, never blended across the jump. No gameplay value reads these sums.
    void advanceVisualSum(f32& rValue, f32 step, f32 bound, bool& rRebased) {
        rValue += step;
        if (rValue >= bound) {
            rValue -= bound;
            rRebased = true;
        } else if (rValue <= -bound) {
            rValue += bound;
            rRebased = true;
        }
    }

    static NebulaColor8 sStageColor0 = {0x00, 0x1C, 0x00, 0xFF};
    static NebulaColor8 sStageColor1 = {0x78, 0xA0, 0xF6, 0xFF};
};  // namespace

OceanRingPipeInside::OceanRingPipeInside(const OceanRingPipe* pPipe)
    : LiveActor("オーシャンリングの内側"), mRingPipe(pPipe), mTexU0(), mTexV0(), mTexU1(), mTexV1(), mWaterPipeInsideTex() {
    lumacore::setClass(this, lumacore::kClassId< OceanRingPipeInside >);
}

void OceanRingPipeInside::init(const TableIter& /*rIter*/) {
    MR::connectToScene(this, MR::MovementType_None, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_OceanRingPipeInside);
    initMesh();
    MR::invalidateClipping(this);
    mWaterPipeInsideTex = new GameTexture(MR::loadTexFromArc("OceanRing", "WaterPipeInside.bti"));
    makeActorAppeared();
}

void OceanRingPipeInside::movement() {
    bool rebased = false;
    advanceVisualSum(mTexU0, ::sTexSpeedU0, ::cScrollBound, rebased);
    advanceVisualSum(mTexV0, ::sTexSpeedV0, ::cScrollBound, rebased);
    advanceVisualSum(mTexU1, ::sTexSpeedU1, ::cScrollBound, rebased);
    advanceVisualSum(mTexV1, ::sTexSpeedV1, ::cScrollBound, rebased);
    if (rebased) {
        MotionSignal::newLife(this);
    }
}

void OceanRingPipeInside::initMesh() {
    mMesh.init(2 * mRingPipe->mNumSegments * (mRingPipe->mNumSides - 1));
    sendGD();
    mMesh.send();
}

void OceanRingPipeInside::draw() const {
    if (!MR::isValidDraw(mRingPipe) || !mRingPipe->mIsCameraInside) {
        return;
    }

    const SiteMaterial material = loadMaterial();
    TypedDraw site(material, nullptr, TypedDraw::cGameCamera);
    mMesh.draw(site);
}

SiteMaterial OceanRingPipeInside::loadMaterial() const {

    // runtime/src/render/materials/ocean_ring_pipe_inside.hlsl: the texture warped by itself (sIndirectScale texels a
    // step), sStageColor0 toward sStageColor1 by its colour, its alpha squared, both times four; blended by alpha, depth tested
    // and not written, back faces culled, no fog.
    SiteMaterial material;
    material.init(NEBULA_SHADER_OCEAN_RING_PIPE_INSIDE, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_LEQUAL,
                       false, NEBULA_CULL_BACK);
    Mtx34f mtx;
    mtx.identity();
    mtx.mMtx[0][2] = mTexU0;
    mtx.mMtx[1][2] = mTexV0;
    material.setMatrix(3, 0, mtx.toMtxPtr());
    mtx.mMtx[0][2] = mTexU1;
    mtx.mMtx[1][2] = mTexV1;
    material.setMatrix(3, 1, mtx.toMtxPtr());
    material.setColor(0, ::sStageColor0.r, ::sStageColor0.g, ::sStageColor0.b, ::sStageColor0.a);
    material.setColor(4, ::sStageColor1.r, ::sStageColor1.g, ::sStageColor1.b, ::sStageColor1.a);
    material.constants[8] = ::sIndirectScale;
    material.constants[10] = static_cast< f32 >(mWaterPipeInsideTex->getWidth());
    material.constants[11] = static_cast< f32 >(mWaterPipeInsideTex->getHeight());
    material.setTexture(0, mWaterPipeInsideTex);
    return material;
}

void OceanRingPipeInside::sendGD() {
    // One strip per side band, along the segments; U steps per segment, V per side. Sums run step by step (the order
    // fixes their rounding).
    f32 nearV0 = 0.0f;
    f32 nearV1 = 0.0f;
    f32 farV0 = ::sTexRateV0;
    f32 farV1 = ::sTexRateV1;

    for (s32 i = 0; i < mRingPipe->mNumSides - 1; i++) {
        f32 u0 = 0.0f;
        f32 u1 = 0.0f;
        VertexPT2* vtx = mMesh.strip((u16)(mRingPipe->mNumSegments << 1));
        for (s32 j = 0; j < mRingPipe->mNumSegments; j++) {
            const s32 segStart = j * mRingPipe->mNumSides;
            const Vec3f& rNear = mRingPipe->mPositions[i + segStart];
            const Vec3f& rFar = mRingPipe->mPositions[i + (segStart + 1)];
            *vtx++ = {rNear.x, rNear.y, rNear.z, u0, nearV0, u1, nearV1};
            *vtx++ = {rFar.x, rFar.y, rFar.z, u0, farV0, u1, farV1};

            u0 += ::sTexRateU0;
            u1 += ::sTexRateU1;
        }

        nearV0 = farV0;
        nearV1 = farV1;
        farV0 += ::sTexRateV0;
        farV1 += ::sTexRateV1;
    }
}
