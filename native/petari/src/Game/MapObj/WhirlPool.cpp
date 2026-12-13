#include "Game/MapObj/WhirlPool.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Map/WaterAreaHolder.hpp"
#include "Game/Map/WhirlPoolAccelerator.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/LumaCore.hpp"

NebulaColor8 sWhirlPoolStageColor1 = {0x28, 0x28, 0x28, 0x14};
NebulaColor8 sWhirlPoolStageColor2 = {0x55, 0x96, 0xBE, 0xFF};

namespace {
    // 1024 repeats: below 2^10 a float holds a scroll to 2^-14 of a repeat (a sixteenth of a texel of a 1024 map), and a
    // step of 0.001 keeps its rate within 3%.
    const f32 cScrollBound = 1024.0f;
    // 32 turns: radians(11520 + 25 per point) stays inside +-100 pi, the range Direct3D specifies sin and cos over
    // (whirlpool.hlsl, whirlpool_accelerator.hlsl material_band_offset), for up to 259 points.
    const f32 cAngleBound = 11520.0f;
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
}  // namespace

WhirlPool::WhirlPool(const char* pName)
    : LiveActor(pName), mRadius(100.0f), mHeight(100.0f), mAxis(0.0f, 1.0f, 0.0f), mPointCount(), mPoints(), mRotation(), mTexOffsetU0(),
      mTexOffsetV0(), mTexOffsetU1(), mTexOffsetV1(), mTexOffsetU2(), mTexOffsetV2(), mTexture(), mIndirectTexture(),
      mClippingCenter(0.0f, 0.0f, 0.0f) {
    lumacore::setClass(this, lumacore::kClassId< WhirlPool >);
}

void WhirlPool::init(const TableIter& rIter) {
    MR::connectToScene(this, MR::MovementType_MapObj, -1, -1, MR::DrawType_WhirlPoolAccelerator);
    mPosition.set(*MR::getPlayerPos());
    mPosition.y = 1500.0f;
    MR::initDefaultPos(this, rIter);
    mRadius = 100.0f * mScale.x;
    mHeight = 100.0f * mScale.y;
    MR::calcActorAxisY(&mAxis, this);
    initPoints();
    mTexture = new GameTexture(MR::loadTexFromArc("WaterWave", "Water.bti"));
    mIndirectTexture = new GameTexture(MR::loadTexFromArc("WaterWave", "WaterIndirect.bti"));
    initSound(4, false);
    mClippingCenter.set(mPosition);
    mClippingCenter.y -= mRadius / 2.0f;
    MR::setClippingTypeSphere(this, mRadius, &mClippingCenter);
    WaterAreaFunction::entryWhirlPool(this);
    makeActorAppeared();
}

void WhirlPool::movement() {
    // The turn and the scrolls reach the shader as material constants (constants[24..29]), blended linearly
    // between steps: running sums, and a new motion life on the step one is brought back by its bound.
    bool rebased = false;
    advanceVisualSum(mRotation, 2.0f, cAngleBound, rebased);
    advanceVisualSum(mTexOffsetU0, 0.001f, cScrollBound, rebased);
    advanceVisualSum(mTexOffsetV0, -0.001f, cScrollBound, rebased);
    advanceVisualSum(mTexOffsetU1, -0.001f, cScrollBound, rebased);
    advanceVisualSum(mTexOffsetV1, -0.001f, cScrollBound, rebased);
    advanceVisualSum(mTexOffsetU2, 0.001f, cScrollBound, rebased);
    advanceVisualSum(mTexOffsetV2, -0.01f, cScrollBound, rebased);
    if (rebased) {
        MotionSignal::newLife(this);
    }
    MR::startLevelSound(this, "SE_AT_LV_WHIRL_POOL");
}

void WhirlPool::initPoints() {
    mPointCount = static_cast< s32 >(mHeight / 50.0f) + 1;

    // A height of zero or less (a scale of 0 or below in y) keeps the one point, not a negative array.
    if (mPointCount < 1) {
        mPointCount = 1;
    }

    mPoints = new WhirlPoolPoint*[mPointCount];
    Pos3f rotation;
    rotation.identity();
    MR::makeMtxRotate(rotation, 0.0f, 10.0f, 0.0f);
    Vec3f normal(0.0f, 0.0f, 1.0f);

    f32 angle = 0.0f;

    for (s32 i = 0; i < mPointCount; i++) {
        Vec3f position(mAxis);
        f32 pointOffset = i;
        position.scale(-50.0f * pointOffset);
        position.add(mPosition);

        f32 rate = MR::getEaseInValue(static_cast< f32 >(mPointCount - i) / mPointCount, 0.0f, 1.0f, 1.0f);
        rate = MR::getEaseInValue(rate, 0.0f, 1.0f, 1.0f);
        f32 radius = 100.0f + rate * (mRadius - 100.0f);
        mPoints[i] = new WhirlPoolPoint(position, mAxis, normal, radius, angle / 360.0f, 0xFF);
        rotation.mult(normal, normal);
        angle = MR::repeat(10.0f + angle, 0.0f, 360.0f);
    }
}

void WhirlPool::draw() const {
    SiteMaterial material = loadMaterial();
    // The points never move: their records are handed once; the scrolls and the spiral's turn are values.
    material.constants[24] = mTexOffsetU0;
    material.constants[25] = mTexOffsetU1;
    material.constants[26] = mTexOffsetV0;
    material.constants[27] = mTexOffsetV1;
    material.constants[28] = mTexOffsetV2;
    material.constants[29] = mRotation;
    material.constants[30] = 50.0f;
    TypedDraw site(material, nullptr, TypedDraw::cGameCamera);
    if (!mBand.held()) {
        writeWhirlBand(mBand, mPoints, mPointCount, 0.01f);
    }
    mBand.drawBand(site);
}

// Scroll A feeds the first swirl sample and the indirect texture, scroll B the second swirl sample.
void WhirlPool::drawPlane(TypedDraw& rDraw, f32 side0, f32 normal0, f32 side1, f32 normal1, f32 scrollAU0, f32 scrollAU1, f32 scrollBU0,
                          f32 scrollBU1) const {
    f32 v0 = mTexOffsetV0;
    f32 v1 = mTexOffsetV1;
    f32 v2 = mTexOffsetV2;

    Vec3f offset(0.0f, 0.0f, 50.0f);
    Pos3f rotation;
    rotation.identity();
    MR::makeMtxRotate(rotation, 0.0f, mRotation, 0.0f);
    rotation.mult(offset, offset);
    MR::makeMtxRotate(rotation, 0.0f, 25.0f, 0.0f);
    VertexPCT3* vtx = rDraw.vertices< VertexPCT3 >(NEBULA_PRIMITIVE_TRIANGLE_STRIP, mPointCount * 2);
    const WhirlPoolPoint* pPoint;

    for (s32 i = 0; i < mPointCount; i++) {
        pPoint = mPoints[i];
        Vec3f side(pPoint->mSide);
        Vec3f normal(pPoint->mNormal);
        side.scale(pPoint->mRadius);
        normal.scale(pPoint->mRadius);
        Vec3f position(pPoint->mPosition);
        position.add(offset);
        rotation.mult(offset, offset);

        *vtx++ = {position.x + side.x * side0 + normal.x * normal0, position.y + side.y * side0 + normal.y * normal0, position.z + side.z * side0 + normal.z * normal0, Rgba8(0xFF, 0xFF, 0xFF, pPoint->mAlpha), scrollAU0 + pPoint->mTexCoord, v0, scrollBU0 + pPoint->mTexCoord, v1, scrollAU0 + pPoint->mTexCoord, v2};

        *vtx++ = {position.x + side.x * side1 + normal.x * normal1, position.y + side.y * side1 + normal.y * normal1, position.z + side.z * side1 + normal.z * normal1, Rgba8(0xFF, 0xFF, 0xFF, pPoint->mAlpha), scrollAU1 + pPoint->mTexCoord, v0, scrollBU1 + pPoint->mTexCoord, v1, scrollAU1 + pPoint->mTexCoord, v2};
        v0 += 0.01f;
        v1 += 0.01f;
        v2 += 0.01f;
    }
}

SiteMaterial WhirlPool::loadMaterial() const {
    // runtime/src/render/materials/whirlpool.hlsl: the swirl (texture 0) over the screen behind (texture 1) warped by
    // the indirect texture (texture 2); blended by its alpha where above zero, depth tested and written.
    const GameTexture& screenTexture = MR::getScreenTexture();
    SiteMaterial material;
    material.init(NEBULA_SHADER_WHIRLPOOL, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_LEQUAL, true,
                       NEBULA_CULL_NONE);
    material.setColor(0, sWhirlPoolStageColor1.r, sWhirlPoolStageColor1.g, sWhirlPoolStageColor1.b,
                           sWhirlPoolStageColor1.a);
    material.setColor(4, sWhirlPoolStageColor2.r, sWhirlPoolStageColor2.g, sWhirlPoolStageColor2.b,
                           sWhirlPoolStageColor2.a);
    Pos3f screen;
    MR::calcTexProjectionMtx(&screen);
    for (u32 row = 0; row < 3; row++) {
        for (u32 column = 0; column < 4; column++) {
            material.constants[8 + row * 4 + column] = screen.mMtx[row][column];
        }
    }
    // The warp: 0.2 screen texels per indirect step.
    material.constants[20] = 0.2f / screenTexture.getWidth();
    material.constants[21] = 0.2f / screenTexture.getHeight();
    material.setTexture(0, mTexture);
    material.setTexture(1, &screenTexture);
    material.setTexture(2, mIndirectTexture);
    return material;
}
