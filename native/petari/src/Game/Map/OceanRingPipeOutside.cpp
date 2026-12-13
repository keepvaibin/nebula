#include "Game/Map/OceanRingPipeOutside.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Map/OceanRingPipe.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const f32 sTexRateU = 0.08f;
    const f32 sTexRateV = 1.0f;
    const f32 sTexSpeedU = -0.004f;
    const f32 sIndirectScale = 0.15f;
    const f32 sEnvMapScale = 0.6f;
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

    static NebulaColor8 sStageColor0 = {0x14, 0x65, 0xFF, 0xB9};
};  // namespace

OceanRingPipeOutside::OceanRingPipeOutside(const OceanRingPipe* pPipe)
    : LiveActor("オーシャンリングの外側"), mRingPipe(pPipe), mTexU(0.0f), mWaterPipeIndirectTex(nullptr), mWaterPipeHighLightTex(nullptr) {
    lumacore::setClass(this, lumacore::kClassId< OceanRingPipeOutside >);
}

void OceanRingPipeOutside::init(const TableIter& /*rIter*/) {
    MR::connectToScene(this, MR::MovementType_None, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_OceanRingPipeOutside);
    initMesh();
    MR::invalidateClipping(this);
    mWaterPipeIndirectTex = new GameTexture(MR::loadTexFromArc("OceanRing", "WaterPipeIndirect.bti"));
    mWaterPipeHighLightTex = new GameTexture(MR::loadTexFromArc("OceanRing", "WaterPipeHighLight.bti"));
    makeActorAppeared();
}

void OceanRingPipeOutside::movement() {
    bool rebased = false;
    advanceVisualSum(mTexU, ::sTexSpeedU, ::cScrollBound, rebased);
    if (rebased) {
        MotionSignal::newLife(this);
    }
}

void OceanRingPipeOutside::initMesh() {
    mMesh.init(2 * mRingPipe->mNumSegments * (mRingPipe->mNumSides - 1));
    sendGD();
    mMesh.send();
}

void OceanRingPipeOutside::draw() const {
    if (!MR::isValidDraw(mRingPipe))
        return;

    const SiteMaterial material = loadMaterial();
    TypedDraw site(material, nullptr, TypedDraw::cGameCamera);
    mMesh.draw(site);
}


SiteMaterial OceanRingPipeOutside::loadMaterial() const {
    
    Pos3f mtx;
    mtx.identity();
    mtx.mMtx[0][2] = mTexU;
    mtx.mMtx[1][2] = 0.0f;

    Pos3f envMtx;
    envMtx.identity();
    envMtx.set(MR::getCameraViewMtx());
    envMtx.zeroTrans();

    Pos3f scaleMtx;
    scaleMtx.identity();
    scaleMtx.scale(::sEnvMapScale);

    static Mtx texRemap = {{0.5f, 0.0f, 0.0f, 0.5f}, {0.0f, -0.5f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 0.0f}};

    MR::multMtx(envMtx, scaleMtx, envMtx);
    MR::multMtx(envMtx, texRemap, envMtx);

    // runtime/src/render/materials/ocean_ring_pipe_outside.hlsl: the highlight texture (1) by the normal, warped by
    // the indirect texture (0) at sIndirectScale texels a step, over sStageColor0 with light 2's rim; opaque, depth tested
    // and written, back faces culled (or none). The alpha channel's material and ambient alphas are the drawing
    // state's (the site never sets them).
    SiteMaterial material;
    material.init(NEBULA_SHADER_OCEAN_RING_PIPE_OUTSIDE, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_LEQUAL,
                       true, mRingPipe->mIsCameraInside ? NEBULA_CULL_BACK : NEBULA_CULL_NONE);
    material.setMatrix(3, 0, mtx.toMtxPtr());
    material.setMatrix(3, 1, envMtx);
    material.setColor(0, ::sStageColor0.r, ::sStageColor0.g, ::sStageColor0.b, ::sStageColor0.a);
    material.constants[4] = ::sIndirectScale;
    material.constants[6] = static_cast< f32 >(mWaterPipeHighLightTex->getWidth());
    material.constants[7] = static_cast< f32 >(mWaterPipeHighLightTex->getHeight());
    material.constants[8] = 1.0f;
    material.constants[9] = Frame::ambientColor(0)[3];
    material.setTexture(0, mWaterPipeIndirectTex);
    material.setTexture(1, mWaterPipeHighLightTex);
    return material;
}

void OceanRingPipeOutside::sendGD() {
    // One strip per side band, along the segments; U steps per segment, V per side. Sums run step by step (the order
    // fixes their rounding).
    const auto vertex = [this](u16 at, f32 s, f32 t) {
        const Vec3f& rPlace = mRingPipe->mPositions[at];
        const Vec3f& rNormal = mRingPipe->mNormals[at];
        return VertexPNT{rPlace.x, rPlace.y, rPlace.z, rNormal.x, rNormal.y, rNormal.z, s, t};
    };
    f32 farV = 1.0f;
    f32 nearV = 0.0f;

    for (s32 i = 0; i < mRingPipe->mNumSides - 1; i++) {
        f32 u = 0.0f;
        VertexPNT* vtx = mMesh.strip((u16)(mRingPipe->mNumSegments << 1));
        for (s32 j = 0; j < mRingPipe->mNumSegments; j++) {
            const s32 segStart = j * mRingPipe->mNumSides;
            *vtx++ = vertex(i + segStart + 1, u, farV);
            *vtx++ = vertex(i + segStart, u, nearV);

            u += ::sTexRateU;
        }
        nearV = farV;
        farV += ::sTexRateV;
    }
}
