#include "Game/Map/WhirlPoolAccelerator.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Map/WaterAreaHolder.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Render/GameTexture.hpp"
#include <nebula_game_api.h>
#include "Game/System/LumaCore.hpp"

NebulaColor8 sWhirlPoolAcceleratorStageColor1 = {0x00, 0x34, 0x52, 0xFF};
NebulaColor8 sWhirlPoolAcceleratorStageColor2 = {0x7C, 0xA9, 0xBD, 0xFF};

namespace {
    extern const f32 sAlphaPointNum;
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
};  // namespace

WhirlPoolPoint::WhirlPoolPoint(const Vec3f& rPosition, const Vec3f& rDirection, const Vec3f& rNormal, f32 radius, f32 texCoord, u8 alpha)
    : mPosition(rPosition), mSide(1.0f, 0.0f, 0.0f), mNormal(rNormal), mDirection(0.0f, 0.0f, 1.0f), mRadius(radius), mTexCoord(texCoord),
      mAlpha(alpha) {
    mDirection.set(rDirection);
    mDirection.mult(-1.0f);
    mSide.cross(mNormal, mDirection);
    MR::normalize(&mSide);
    mNormal.cross(mDirection, mSide);
    MR::normalize(&mNormal);
}

WhirlPoolAccelerator::WhirlPoolAccelerator(const char* pName)
    : LiveActor(pName), mRadius(100.0f), mHeight(100.0f), mAxis(0.0f, 1.0f, 0.0f), mPointCount(), mPoints(), mRotation(),
      mTexOffsetU0(MR::getRandom()), mTexOffsetV0(MR::getRandom()), mTexture(), mClippingCenter(0.0f, 0.0f, 0.0f) {
    lumacore::setClass(this, lumacore::kClassId< WhirlPoolAccelerator >);
}

void WhirlPoolAccelerator::init(const TableIter& rIter) {
    MR::connectToScene(this, MR::MovementType_MapObj, -1, -1, MR::DrawType_WhirlPoolAccelerator);
    MR::initDefaultPos(this, rIter);
    mRadius = 100.0f * mScale.x;
    mHeight = 100.0f * mScale.y;
    MR::calcActorAxisY(&mAxis, this);
    initPoints();
    mTexture = new GameTexture(MR::loadTexFromArc("Whirlpool", "Whirlpool.bti"));
    initSound(4, false);
    mClippingCenter.set(mPosition);
    mClippingCenter.y += mHeight / 2.0f;
    MR::setClippingTypeSphere(this, mHeight / 2.0f, &mClippingCenter);
    WaterAreaFunction::entryWhirlPoolAccelerator(this);
    makeActorAppeared();
}

bool WhirlPoolAccelerator::calcInfo(const Vec3f& rPosition, Vec3f* pAcceleration) const {
    pAcceleration->zero();
    Vec3f relative(rPosition);
    relative.sub(mPosition);
    f32 height = mAxis.dot(relative);
    if (height < 0.0f || height > mHeight) {
        return false;
    }

    MR::vecKillElement(relative, mAxis, &relative);
    if (relative.length() > mRadius) {
        return false;
    }

    pAcceleration->cross(relative, mAxis);
    MR::normalize(pAcceleration);
    pAcceleration->scale(3.0f);
    return true;
}

void WhirlPoolAccelerator::movement() {
    // The turn and the two scrolls reach the shader as material constants (constants[8..10]), blended linearly
    // between steps: running sums, and a new motion life on the step one is brought back by its bound.
    bool rebased = false;
    advanceVisualSum(mRotation, -10.0f, cAngleBound, rebased);
    advanceVisualSum(mTexOffsetU0, 0.01f, cScrollBound, rebased);
    advanceVisualSum(mTexOffsetV0, -0.025f, cScrollBound, rebased);
    if (rebased) {
        MotionSignal::newLife(this);
    }
    MR::startLevelSound(this, "SE_AT_LV_WHIRL_POOL");
}

void WhirlPoolAccelerator::initPoints() {
    mPointCount = static_cast< s32 >(mHeight / 50.0f) + 1;
    // A height under zero still has the one point.
    if (mPointCount < 1) {
        mPointCount = 1;
    }
    mPoints = new WhirlPoolPoint*[mPointCount];
    Pos3f rotation;
    rotation.identity();
    MR::makeMtxRotate(rotation, 0.0f, -10.0f, 0.0f);
    Vec3f normal(0.0f, 0.0f, 1.0f);

    f32 angle = 360.0f;

    for (s32 i = 0; i < mPointCount; i++) {
        Vec3f position(mAxis);
        position.scale(mHeight - 50.0f * i);
        position.add(mPosition);

        f32 rate = MR::getEaseInValue(static_cast< f32 >(mPointCount - i) / mPointCount, 0.0f, 1.0f, 1.0f);
        f32 radius = mRadius * (rate + 0.6f * (1.0f - rate));
        u8 alpha = 0xFF;
        if (i < ::sAlphaPointNum) {
            alpha = (s32)(50.0f + 205.0f * (i / ::sAlphaPointNum));
        }

        if (i >= mPointCount - ::sAlphaPointNum) {
            alpha = (s32)(50.0f + 205.0f * ((mPointCount - 1 - i) / ::sAlphaPointNum));
        }

        mPoints[i] = new WhirlPoolPoint(position, mAxis, normal, radius, angle / 360.0f, alpha);
        rotation.mult(normal, normal);
        angle -= 10.0f;
    }
}

void writeWhirlBand(SiteStateMesh< VertexBand >& rBand, WhirlPoolPoint* const* pPoints, s32 count, f32 tStep) {
    rBand.begin();
    for (s32 plane = 0; plane < 6; plane++) {
        VertexBand* pOut = rBand.strip(count * 2);
        for (s32 i = 0; i < count; i++) {
            const WhirlPoolPoint& rPoint = *pPoints[i];
            Vec3f side(rPoint.mSide);
            Vec3f normal(rPoint.mNormal);
            side.scale(rPoint.mRadius);
            normal.scale(rPoint.mRadius);
            const Rgba8 color(0xFF, 0xFF, 0xFF, rPoint.mAlpha);
            for (s32 k = 0; k < 2; k++) {
                const f32* pCorner = cWhirlPoolOutline[plane + k];
                *pOut++ = {rPoint.mPosition.x, rPoint.mPosition.y, rPoint.mPosition.z, side.x, side.y, side.z, normal.x, normal.y, normal.z,
                           pCorner[0], pCorner[1], static_cast< f32 >(i), color, (plane + k) / 6.0f + rPoint.mTexCoord, tStep * i};
            }
        }
    }
    rBand.send();
}

void WhirlPoolAccelerator::draw() const {
    SiteMaterial material = loadMaterial();
    // The points never move: their records are handed once; the scroll and the spiral's turn are values.
    material.constants[8] = mTexOffsetU0;
    material.constants[9] = mTexOffsetV0;
    material.constants[10] = mRotation;
    material.constants[11] = 30.0f;
    TypedDraw site(material, nullptr, TypedDraw::cGameCamera);
    if (!mBand.held()) {
        writeWhirlBand(mBand, mPoints, mPointCount, 0.02f);
    }
    mBand.drawBand(site);
}

void WhirlPoolAccelerator::drawPlane(TypedDraw& rDraw, f32 side0, f32 normal0, f32 side1, f32 normal1, f32 u0, f32 u1) const {
    f32 v0 = mTexOffsetV0;

    Vec3f offset(0.0f, 0.0f, 30.0f);
    Pos3f rotation;
    rotation.identity();
    MR::makeMtxRotate(rotation, 0.0f, mRotation, 0.0f);
    rotation.mult(offset, offset);
    MR::makeMtxRotate(rotation, 0.0f, 25.0f, 0.0f);
    VertexPCT* vtx = rDraw.vertices< VertexPCT >(NEBULA_PRIMITIVE_TRIANGLE_STRIP, mPointCount * 2);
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

        *vtx++ = {position.x + side.x * side0 + normal.x * normal0, position.y + side.y * side0 + normal.y * normal0, position.z + side.z * side0 + normal.z * normal0, Rgba8(0xFF, 0xFF, 0xFF, pPoint->mAlpha), u0 + pPoint->mTexCoord, v0};

        *vtx++ = {position.x + side.x * side1 + normal.x * normal1, position.y + side.y * side1 + normal.y * normal1, position.z + side.z * side1 + normal.z * normal1, Rgba8(0xFF, 0xFF, 0xFF, pPoint->mAlpha), u1 + pPoint->mTexCoord, v0};
        v0 += 0.02f;
    }
}

SiteMaterial WhirlPoolAccelerator::loadMaterial() const {
    // runtime/src/render/materials/whirlpool_accelerator.hlsl: the two colours mixed by the texture at the vertex
    // alpha; drawn where above zero and blended by it, depth tested and written, no culling.
    SiteMaterial material;
    material.init(NEBULA_SHADER_WHIRLPOOL_ACCELERATOR, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_LEQUAL,
                       true, NEBULA_CULL_NONE);
    const NebulaColor8& rLow = sWhirlPoolAcceleratorStageColor1;
    const NebulaColor8& rHigh = sWhirlPoolAcceleratorStageColor2;
    material.setColor(0, rLow.r, rLow.g, rLow.b, rLow.a);
    material.setColor(4, rHigh.r, rHigh.g, rHigh.b, rHigh.a);
    material.setTexture(0, mTexture);
    return material;
}

namespace {
    const f32 sAlphaPointNum = 2.0f;
};  // namespace
