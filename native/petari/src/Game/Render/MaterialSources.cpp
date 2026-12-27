#include "Game/Render/MaterialSources.hpp"
#include "Game/Render/Transform.hpp"
#include "Game/System/NebulaArena.hpp"
#include <string.h>

namespace {
    bool sameInfo(const CoordMatrixInfo& rA, const CoordMatrixInfo& rB) {
        return rA.mProjection == rB.mProjection && rA.mMode == rB.mMode && rA.mOrder == rB.mOrder && memcmp(&rA.mCenter, &rB.mCenter, sizeof(rA.mCenter)) == 0 &&
               memcmp(&rA.mSRT, &rB.mSRT, sizeof(rA.mSRT)) == 0 && memcmp(rA.mEffectMtx, rB.mEffectMtx, sizeof(rA.mEffectMtx)) == 0;
    }
}  // namespace

CoordMatrix::CoordMatrix() {
    memset(&mInfo, 0, sizeof(mInfo));
    mInfo.mProjection = 1;
    mInfo.mSRT.mScaleX = 1.0f;
    mInfo.mSRT.mScaleY = 1.0f;
    NebulaMtx44Identity(mInfo.mEffectMtx);
    NebulaMtxIdentity(mMtx);
    mPending = true;
}

bool CoordMatrix::calc() {
    if (!mPending) {
        return false;
    }
    make();
    mPending = false;
    return true;
}

void CoordMatrix::setInfo(const CoordMatrixInfo& rInfo) {
    if (!sameInfo(mInfo, rInfo)) {
        mInfo = rInfo;
        mPending = true;
    }
}

void CoordMatrix::setSRT(const TextureTransform& rSRT) {
    if (memcmp(&mInfo.mSRT, &rSRT, sizeof(rSRT)) != 0) {
        mInfo.mSRT = rSRT;
        mPending = true;
    }
}

void CoordMatrix::setCenter(const Vec& rCenter) {
    if (memcmp(&mInfo.mCenter, &rCenter, sizeof(rCenter)) != 0) {
        mInfo.mCenter = rCenter;
        mPending = true;
    }
}

void CoordMatrix::setOrder(u8 order) {
    const u8 value = static_cast< u8 >(order & 1);
    if (value != mInfo.mOrder) {
        mInfo.mOrder = value;
        mPending = true;
    }
}

void CoordMatrix::setEffectMtx(const Mtx mtx) {
    Mtx44 effect;
    for (u32 r = 0; r < 3; r++) {
        for (u32 c = 0; c < 4; c++) {
            effect[r][c] = mtx[r][c];
        }
    }
    effect[3][0] = 0.0f;
    effect[3][1] = 0.0f;
    effect[3][2] = 0.0f;
    effect[3][3] = 1.0f;
    setEffectMtx44(effect);
}

void CoordMatrix::setEffectMtx44(const Mtx44 mtx) {
    if (memcmp(mInfo.mEffectMtx, mtx, sizeof(Mtx44)) != 0) {
        memcpy(mInfo.mEffectMtx, mtx, sizeof(Mtx44));
        mPending = true;
    }
}

// The matrix is made from mInfo alone: the same values are the same matrix, made or due at the next calc. A controller's
// own matrix is often never made (TexMtxCtrl), so its mMtx is not compared.
bool CoordMatrix::copyFrom(const CoordMatrix& rOther) {
    mCamera = rOther.mCamera;
    if (sameInfo(mInfo, rOther.mInfo)) {
        return false;
    }
    mInfo = rOther.mInfo;
    NebulaMtxCopy(rOther.mMtx, mMtx);
    mPending = true;
    return true;
}

void CoordMatrix::makeWith(const Mtx44 effect, Mtx out) const {
    CoordMatrix other = *this;
    other.setEffectMtx44(effect);
    other.calc();
    NebulaMtxCopy(other.mMtx, out);
}

// Maps of the world read the vertex stage's world rows: their own matrix starts from the world, not the eye.
void CoordMatrix::make() {
    Mtx44 mtx1;
    Mtx44 mtx2;

    // [-1, 1] to texture space [0, 1], V flipped. The current forms carry the 0.5 offset through the third input
    // (scaled by it), the old forms as a translation.
    const Mtx cToUV = {
        {0.5f, 0.0f, 0.5f, 0.0f}, {0.0f, -0.5f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f},
    };
    const Mtx cToUVOld = {
        {0.5f, 0.0f, 0.0f, 0.5f}, {0.0f, -0.5f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f, 0.0f},
    };

    // The animated SRT: Maya's order or the classic one about mCenter, in the current or the old form.
    const auto makeSrt = [this](bool isOld, MtxPtr pDst) {
        if (isOld) {
            if (isMaya()) {
                textureMtxMayaOld(mInfo.mSRT, pDst);
            } else {
                textureMtxOld(mInfo.mSRT, mInfo.mCenter, pDst);
            }
        } else if (isMaya()) {
            textureMtxMaya(mInfo.mSRT, pDst);
        } else {
            textureMtx(mInfo.mSRT, mInfo.mCenter, pDst);
        }
    };

    switch (getMode()) {
    case CoordMatrixMode_Projmap:
    case CoordMatrixMode_EnvmapEffectMtx:
        makeSrt(false, mtx2);
        NebulaMtxConcat(mtx2, cToUV, mtx2);
        projConcat(mtx2, mInfo.mEffectMtx, mtx1);
        NebulaMtxCopy(mtx1, mMtx);
        break;
    case CoordMatrixMode_ViewProjmap:
        makeSrt(false, mtx2);
        NebulaMtxConcat(mtx2, cToUV, mtx2);
        projConcat(mtx2, mInfo.mEffectMtx, mMtx);
        break;
    case CoordMatrixMode_Envmap:
        makeSrt(false, mtx1);
        NebulaMtxConcat(mtx1, cToUV, mMtx);
        break;
    case CoordMatrixMode_EnvmapOldEffectMtx:
        makeSrt(true, mtx2);
        NebulaMtxConcat(mtx2, cToUVOld, mtx2);
        projConcat(mtx2, mInfo.mEffectMtx, mtx1);
        NebulaMtxCopy(mtx1, mMtx);
        break;
    case CoordMatrixMode_EnvmapOld:
        makeSrt(true, mtx1);
        NebulaMtxConcat(mtx1, cToUVOld, mMtx);
        break;
    case CoordMatrixMode_ProjmapBasic:
    case CoordMatrixMode_ProjmapBasic2:
        makeSrt(true, mtx2);
        projConcat(mtx2, mInfo.mEffectMtx, mtx1);
        NebulaMtxCopy(mtx1, mMtx);
        break;
    case CoordMatrixMode_ViewProjmapBasic:
    case CoordMatrixMode_ViewProjmapBasic2:
        makeSrt(true, mtx2);
        projConcat(mtx2, mInfo.mEffectMtx, mMtx);
        break;
    default:
        makeSrt(true, mMtx);
        break;
    }
}

// A material's slots and matrices are made in its arena (the one holding this), whichever arena is the current one: a
// material copied or set at a draw or a step, while the arena that lasts the game is current, left them there (P-343).
MaterialSlots::MaterialSlots(const MaterialSlots& rOther) : mSlots(nullptr), mCount(0) {
    if (rOther.mCount != 0) {
        NebulaArena* const pArena = NebulaArena::findFromRoot(this);
        mSlots = new (pArena, 0) MaterialSlot[rOther.mCount];
        mCount = rOther.mCount;
        for (u32 i = 0; i < mCount; i++) {
            mSlots[i] = rOther.mSlots[i];
            mSlots[i].mMatrix = rOther.mSlots[i].mMatrix != nullptr ? new (pArena, 0) CoordMatrix(*rOther.mSlots[i].mMatrix) : nullptr;
        }
    }
}

MaterialSlots::~MaterialSlots() {
    for (u32 i = 0; i < mCount; i++) {
        delete mSlots[i].mMatrix;
    }
    delete[] mSlots;
}

void MaterialSlots::grow(u32 count) {
    if (count <= mCount) {
        return;
    }
    MaterialSlot* pSlots = new (NebulaArena::findFromRoot(this), 0) MaterialSlot[count];
    for (u32 i = 0; i < count; i++) {
        if (i < mCount) {
            pSlots[i] = mSlots[i];
        } else {
            pSlots[i].mTextureIndex = NEBULA_NONE32;
            pSlots[i].mCoord.mInput = NEBULA_COORD_INPUT_POSITION;
            pSlots[i].mCoord.mRows = 3;
            pSlots[i].mCoord.mMatrix = NEBULA_COORD_IDENTITY;
            pSlots[i].mMatrix = nullptr;
        }
    }
    delete[] mSlots;
    mSlots = pSlots;
    mCount = count;
}

MaterialSources::MaterialSources() : mStamp(0), mTextureStamp(0) {
    memset(mRegisters, 0, sizeof(mRegisters));
    memset(mConstants, 0, sizeof(mConstants));
    memset(mMaterialColors, 0, sizeof(mMaterialColors));
    memset(mAmbientColors, 0, sizeof(mAmbientColors));
    memset(mFog, 0, sizeof(mFog));
}

void MaterialSources::write(f32* pTo, const f32* pFrom) {
    if (memcmp(pTo, pFrom, sizeof(f32) * 4) != 0) {
        memcpy(pTo, pFrom, sizeof(f32) * 4);
        mark();
    }
}

FogInfo MaterialSources::getFog() const {
    FogInfo fog;
    fog.mType = getFogType();
    fog.mStartZ = mFog[0][0];
    fog.mEndZ = mFog[0][1];
    fog.mNearZ = mFog[0][2];
    fog.mFarZ = mFog[0][3];
    const f32 color[4] = {mFog[1][0], mFog[1][1], mFog[1][2], 0.0f};
    fog.mColor = colorBytes(color);  // its alpha is not held: nothing draws with it
    return fog;
}

void MaterialSources::setFog(const FogInfo& rFog) {
    f32 fog[2][4];
    fog[0][0] = rFog.mStartZ;
    fog[0][1] = rFog.mEndZ;
    fog[0][2] = rFog.mNearZ;
    fog[0][3] = rFog.mFarZ;
    colorFromBytes(rFog.mColor, fog[1]);
    fog[1][3] = static_cast< f32 >(rFog.mType);
    if (memcmp(mFog, fog, sizeof(fog)) != 0) {
        memcpy(mFog, fog, sizeof(fog));
        mark();
    }
}

void MaterialSources::setTextureIndex(u32 map, u32 number) {
    MaterialSlot& rSlot = mSlots.at(map);
    if (rSlot.mTextureIndex != number) {
        rSlot.mTextureIndex = number;
        mTextureStamp++;
        mark();
    }
}

void MaterialSources::setCoord(u32 coord, const MaterialCoord& rCoord) {
    MaterialCoord& rTo = mSlots.at(coord).mCoord;
    if (rTo.mInput != rCoord.mInput || rTo.mRows != rCoord.mRows || rTo.mMatrix != rCoord.mMatrix) {
        rTo = rCoord;
        mark();
    }
}

void MaterialSources::setCoordMatrixPlace(u32 coord, u32 matrix) {
    MaterialCoord& rTo = mSlots.at(coord).mCoord;
    if (rTo.mMatrix != matrix) {
        rTo.mMatrix = matrix;
        mark();
    }
}

void MaterialSources::setCoordMatrix(u32 slot, const CoordMatrix& rMatrix) {
    MaterialSlot& rSlot = mSlots.at(slot);
    if (rSlot.mMatrix == nullptr) {
        rSlot.mMatrix = new (NebulaArena::findFromRoot(this), 0) CoordMatrix();
        rSlot.mMatrix->copyFrom(rMatrix);
        mark();
        return;
    }
    if (rSlot.mMatrix->copyFrom(rMatrix)) {
        mark();
    }
}

bool MaterialSources::calcMatrices() {
    bool made = false;
    for (u32 i = 0; i < mSlots.count(); i++) {
        CoordMatrix* pMatrix = mSlots.find(i)->mMatrix;
        if (pMatrix != nullptr && pMatrix->calc()) {
            made = true;
        }
    }
    if (made) {
        mark();
    }
    return made;
}
