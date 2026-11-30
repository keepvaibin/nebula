#include "Game/Render/Material.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/Transform.hpp"
#include "Game/Render/GameTexture.hpp"
#include <nebula_format.h>
#include <string.h>

extern "C" const NebulaHostServices* nebula_host(void);

CoordMatrix::CoordMatrix() {
    memset(&mInfo, 0, sizeof(mInfo));
    mInfo.mProjection = 1;
    mInfo.mSRT.mScaleX = 1.0f;
    mInfo.mSRT.mScaleY = 1.0f;
    NebulaMtx44Identity(mInfo.mEffectMtx);
    NebulaMtxIdentity(mMtx);
}

void CoordMatrix::setEffectMtx(const Mtx mtx) {
    for (u32 r = 0; r < 3; r++) {
        for (u32 c = 0; c < 4; c++) {
            mInfo.mEffectMtx[r][c] = mtx[r][c];
        }
    }
    mInfo.mEffectMtx[3][0] = 0.0f;
    mInfo.mEffectMtx[3][1] = 0.0f;
    mInfo.mEffectMtx[3][2] = 0.0f;
    mInfo.mEffectMtx[3][3] = 1.0f;
}

// Maps of the world read the vertex stage's world rows: their own matrix starts from the world, not the eye.
void CoordMatrix::calc() {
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

namespace {
    f32 sAmbient[2][4];
    // Raised when an ambient colour takes another value: rows filled under one generation read the same colours.
    u32 sAmbientGeneration = 1;

    void setColor(f32* pOut, NebulaColor8 color) {
        pOut[0] = color.r / 255.0f;
        pOut[1] = color.g / 255.0f;
        pOut[2] = color.b / 255.0f;
        pOut[3] = color.a / 255.0f;
    }
}  // namespace

namespace MaterialAmbient {
    void set(u32 channel, NebulaColor8 color) {
        f32 value[4];
        setColor(value, color);
        f32* pAmbient = sAmbient[channel & 1];
        if (memcmp(pAmbient, value, sizeof(value)) != 0) {
            memcpy(pAmbient, value, sizeof(value));
            sAmbientGeneration++;
        }
    }

    const f32* get(u32 channel) {
        return sAmbient[channel & 1];
    }

    u32 generation() {
        return sAmbientGeneration;
    }
}  // namespace MaterialAmbient

MaterialSlots::MaterialSlots(const MaterialSlots& rOther) : mSlots(nullptr), mCount(0) {
    if (rOther.mCount != 0) {
        mSlots = new MaterialSlot[rOther.mCount];
        mCount = rOther.mCount;
        for (u32 i = 0; i < mCount; i++) {
            mSlots[i] = rOther.mSlots[i];
            mSlots[i].mMatrix = rOther.mSlots[i].mMatrix != nullptr ? new CoordMatrix(*rOther.mSlots[i].mMatrix) : nullptr;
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
    MaterialSlot* pSlots = new MaterialSlot[count];
    for (u32 i = 0; i < count; i++) {
        if (i < mCount) {
            pSlots[i] = mSlots[i];
        } else {
            pSlots[i].mTextureIndex = NEBULA_NONE32;
            pSlots[i].mCoord.mType = 0;
            pSlots[i].mCoord.mSource = 0;
            pSlots[i].mCoord.mMatrix = NEBULA_COORD_IDENTITY;
            pSlots[i].mMatrix = nullptr;
        }
    }
    delete[] mSlots;
    mSlots = pSlots;
    mCount = count;
}

const NebulaModelSlot& Material::fileSlot(u32 slot) const {
    return mData->getSlot(mFile->first_slot + slot);
}

void Material::setCoordMatrix(u32 index, const CoordMatrix& rMatrix) {
    MaterialSlot& rSlot = mSlots.at(index);
    if (rSlot.mMatrix == nullptr) {
        rSlot.mMatrix = new CoordMatrix(rMatrix);
    } else {
        *rSlot.mMatrix = rMatrix;
    }
    touch();
}

void Material::init(ModelData* pData, u32 index) {
    const NebulaModelMatl* pFile = pData->getMaterialFile(index);
    const NebulaModelGx* pGx = pData->getGx(pFile->gx);
    mFile = pFile;
    mGx = pGx;
    mData = pData;
    mNext = nullptr;
    mMesh = pFile->mesh != NEBULA_MODEL_NONE && pData->mMeshes != nullptr ? &pData->mMeshes[pFile->mesh] : nullptr;
    mJoint = pFile->joint != NEBULA_MODEL_NONE && pData->mJoints != nullptr ? &pData->mJoints[pFile->joint] : nullptr;
    mIndex = index;
    mStamp = 0;
    mTextureStamp = 0;
    mForms = nullptr;
    mSourceHash = pFile->name_hash;
    mFollowsView = false;

    mSlots.grow(pFile->slot_count);
    for (u32 i = 0; i < pFile->slot_count; i++) {
        mSlots.at(i).mTextureIndex = fileSlot(i).texture;
    }
    for (u32 i = 0; i < 2; i++) {
        memcpy(&mMaterialColor[i], pGx->material_color[i], 4);
        memcpy(&mAmbientColor[i], pGx->ambient_color[i], 4);
    }
    for (u32 i = 0; i < 4; i++) {
        mRegisters[i].r = pGx->registers[i][0];
        mRegisters[i].g = pGx->registers[i][1];
        mRegisters[i].b = pGx->registers[i][2];
        mRegisters[i].a = pGx->registers[i][3];
        memcpy(&mConstants[i], pGx->constants[i], 4);
    }
    mFog.mType = pGx->fog.type;
    mFog.mStartZ = pGx->fog.start;
    mFog.mEndZ = pGx->fog.end;
    mFog.mNearZ = pGx->fog.near_z;
    mFog.mFarZ = pGx->fog.far_z;
    memcpy(&mFog.mColor, pGx->fog.color, 4);

    for (u32 i = 0; i < pGx->coord_count; i++) {
        const NebulaModelCoord& rFile = pData->getCoord(pGx->first_coord + i);
        MaterialCoord& rCoord = mSlots.at(i).mCoord;
        rCoord.mType = rFile.type;
        rCoord.mSource = rFile.source;
        rCoord.mMatrix = rFile.matrix;
    }
    for (u32 i = 0; i < pGx->matrix_count; i++) {
        const NebulaModelCoordMatrix& rFile = pData->getCoordMatrix(pGx->first_matrix + i);
        MaterialSlot& rSlot = mSlots.at(rFile.slot);
        if (rSlot.mMatrix == nullptr) {
            rSlot.mMatrix = new CoordMatrix();
        }
        CoordMatrix& rMatrix = *rSlot.mMatrix;
        rMatrix.mInfo.mProjection = rFile.projection;
        rMatrix.mInfo.mInfo = rFile.info;
        rMatrix.mInfo.mCenter.x = rFile.center[0];
        rMatrix.mInfo.mCenter.y = rFile.center[1];
        rMatrix.mInfo.mCenter.z = rFile.center[2];
        rMatrix.mInfo.mSRT.mScaleX = rFile.scale[0];
        rMatrix.mInfo.mSRT.mScaleY = rFile.scale[1];
        rMatrix.mInfo.mSRT.mRotation = rFile.rotation;
        rMatrix.mInfo.mSRT.mTranslationX = rFile.translation[0];
        rMatrix.mInfo.mSRT.mTranslationY = rFile.translation[1];
        memcpy(rMatrix.mInfo.mEffectMtx, rFile.effect, sizeof(rFile.effect));
        mFollowsView = mFollowsView || rMatrix.followsView() || ((pFile->flags & NEBULA_MATL_ON_BILLBOARD) != 0 && rMatrix.readsEye());
    }
    calc();
}

void Material::calc() {
    bool changed = false;
    for (u32 i = 0; i < mSlots.count(); i++) {
        CoordMatrix* pMatrix = mSlots.find(i)->mMatrix;
        if (pMatrix != nullptr) {
            Mtx before;
            NebulaMtxCopy(pMatrix->getMtx(), before);
            pMatrix->calc();
            changed = changed || memcmp(before, pMatrix->getMtx(), sizeof(Mtx)) != 0;
        }
    }
    if (changed) {
        touch();
    }
}

s32 Material::findForm(const FormKey& rKey) const {
    const u8 flags = static_cast< u8 >((rKey.mNormalCoord ? NEBULA_FORM_NORMAL_COORD : 0) | (rKey.mLit ? NEBULA_FORM_LIT : 0) |
                                       (rKey.mFogLinear ? NEBULA_FORM_FOG_LINEAR : 0));
    const u8 mask = NEBULA_FORM_NORMAL_COORD | NEBULA_FORM_LIT | NEBULA_FORM_FOG_LINEAR;
    for (u32 i = 0; i < mFile->form_count; i++) {
        const NebulaModelFormEntry& rForm = mData->getForm(mFile->first_form + i);
        if (rForm.replace == rKey.mReplace && rForm.pass == rKey.mPass && (rForm.flags & mask) == flags) {
            return static_cast< s32 >(i);
        }
    }
    return -1;
}

const NebulaModelFormEntry* Material::getForm(s32 index) const {
    return &mData->getForm(mFile->first_form + static_cast< u32 >(index));
}

void Material::fillRow(u32 row, f32* pOut) const {
    const bool stageColors = (mGx->flags & NEBULA_MATERIAL_HAS_STAGE_COLORS) != 0;
    if (row >= NEBULA_ROW_COORD) {
        const u32 at = row - NEBULA_ROW_COORD;
        const u32 coord = at / 3;
        const u32 r = at % 3;
        pOut[0] = r == 0 ? 1.0f : 0.0f;
        pOut[1] = r == 1 ? 1.0f : 0.0f;
        pOut[2] = r == 2 ? 1.0f : 0.0f;
        pOut[3] = 0.0f;
        const MaterialSlot* pSlot = mSlots.find(coord);
        const u32 place = pSlot != nullptr ? pSlot->mCoord.mMatrix : NEBULA_COORD_IDENTITY;
        if (place != NEBULA_COORD_IDENTITY) {
            const u32 number = place;
            CoordMatrix* pMatrix = getCoordMatrix(number);
            if (pMatrix != nullptr) {
                memcpy(pOut, pMatrix->getMtx()[r], sizeof(f32) * 4);
                if ((mFile->flags & NEBULA_MATL_ON_BILLBOARD) != 0 && pMatrix->readsEye()) {
                    // A billboard's eye rows have turned to the eye; the coordinate reads the joint before that: world
                    // input, under this view. A direction takes no translation of it.
                    const f32 (*pView)[4] = ModelSys::mViewMtx;
                    const f32 a0 = pOut[0], a1 = pOut[1], a2 = pOut[2];
                    for (u32 c = 0; c < 3; c++) {
                        pOut[c] = a0 * pView[0][c] + a1 * pView[1][c] + a2 * pView[2][c];
                    }
                    if (pSlot->mCoord.mSource == 0) {
                        pOut[3] += a0 * pView[0][3] + a1 * pView[1][3] + a2 * pView[2][3];
                    }
                }
            }
        }
        return;
    }
    if (row >= NEBULA_ROW_WARP) {
        const u32 at = row - NEBULA_ROW_WARP;
        const u32 warp = at / 2;
        const u32 r = at % 2;
        pOut[3] = 0.0f;
        if ((mGx->flags & NEBULA_MATERIAL_HAS_INDIRECT) == 0) {
            pOut[0] = r == 0 ? 1.0f : 0.0f;
            pOut[1] = r == 1 ? 1.0f : 0.0f;
            pOut[2] = 0.0f;
            return;
        }
        if (warp >= mGx->warp_count) {
            pOut[0] = pOut[1] = pOut[2] = 0.0f;
            return;
        }
        const NebulaModelWarp& rWarp = mData->getWarp(mGx->first_warp + warp);
        for (u32 c = 0; c < 3; c++) {
            pOut[c] = rWarp.rows[r][c];
        }
        return;
    }
    if (row >= NEBULA_ROW_SCALE) {
        const u32 coord = row - NEBULA_ROW_SCALE;
        const auto sizeOf = [this](u32 map, f32* pSize) {
            const u32 number = getTextureIndex(map);
            if (number == NEBULA_NONE32) {
                pSize[0] = pSize[1] = 1.0f;
            } else {
                const ModelTexture* pTexture = mData->getTexture(number);
                pSize[0] = pTexture->mWidth;
                pSize[1] = pTexture->mHeight;
            }
        };
        sizeOf(coord, pOut + 2);
        const u32 map = coord < mFile->slot_count ? fileSlot(coord).scale_map : NEBULA_SLOT_NO_MAP;
        if (map != NEBULA_SLOT_NO_MAP) {
            sizeOf(map, pOut);
        } else {
            pOut[0] = pOut[2];
            pOut[1] = pOut[3];
        }
        return;
    }
    if (row == NEBULA_ROW_OVERRIDE) {
        pOut[0] = pOut[1] = pOut[2] = pOut[3] = 0.0f;
        return;
    }
    if (row == NEBULA_ROW_ALPHA_REF) {
        pOut[0] = mGx->alpha_ref0 / 255.0f;
        pOut[1] = mGx->alpha_ref1 / 255.0f;
        pOut[2] = 0.0f;
        pOut[3] = 0.0f;
        return;
    }
    if (row == NEBULA_ROW_FOG_COLOR) {
        const bool has = (mGx->flags & NEBULA_MATERIAL_HAS_FOG) != 0;
        pOut[0] = has ? mFog.mColor.r / 255.0f : 0.0f;
        pOut[1] = has ? mFog.mColor.g / 255.0f : 0.0f;
        pOut[2] = has ? mFog.mColor.b / 255.0f : 0.0f;
        pOut[3] = has ? static_cast< f32 >(mFog.mType) : 0.0f;
        return;
    }
    if (row == NEBULA_ROW_FOG) {
        const bool has = (mGx->flags & NEBULA_MATERIAL_HAS_FOG) != 0;
        pOut[0] = has ? mFog.mStartZ : 0.0f;
        pOut[1] = has ? mFog.mEndZ : 0.0f;
        pOut[2] = has ? mFog.mNearZ : 0.0f;
        pOut[3] = has ? mFog.mFarZ : 0.0f;
        return;
    }
    if (row >= NEBULA_ROW_AMBIENT_COLOR) {
        memcpy(pOut, MaterialAmbient::get(row - NEBULA_ROW_AMBIENT_COLOR), sizeof(f32) * 4);
        return;
    }
    if (row >= NEBULA_ROW_MATERIAL_COLOR) {
        setColor(pOut, mMaterialColor[row - NEBULA_ROW_MATERIAL_COLOR]);
        return;
    }
    if (row >= NEBULA_ROW_CONSTANT) {
        if (stageColors) {
            setColor(pOut, mConstants[row - NEBULA_ROW_CONSTANT]);
        } else {
            pOut[0] = pOut[1] = pOut[2] = pOut[3] = 1.0f;
        }
        return;
    }
    if (stageColors) {
        const NebulaColor16& rRegister = mRegisters[row - NEBULA_ROW_REGISTER];
        pOut[0] = rRegister.r / 255.0f;
        pOut[1] = rRegister.g / 255.0f;
        pOut[2] = rRegister.b / 255.0f;
        pOut[3] = rRegister.a / 255.0f;
    } else {
        pOut[0] = pOut[1] = pOut[2] = pOut[3] = 1.0f;
    }
}

void Material::fillRows(const NebulaModelFormEntry& rForm, f32 (*pOut)[4]) const {
    const u32* pVertex = mData->getFormRows(rForm.first_vertex_row);
    for (u32 i = 0; i < rForm.vertex_row_count; i++) {
        fillRow(pVertex[i], *pOut++);
    }
    const u32* pPixel = mData->getFormRows(rForm.first_pixel_row);
    for (u32 i = 0; i < rForm.pixel_row_count; i++) {
        fillRow(pPixel[i], *pOut++);
    }
}

Material::FormState* Material::formState(s32 index) {
    if (mForms == nullptr) {
        mForms = new FormState[mFile->form_count];
        memset(mForms, 0, sizeof(FormState) * mFile->form_count);
        for (u32 i = 0; i < mFile->form_count; i++) {
            mForms[i].mSlot = NEBULA_NONE32;
            mForms[i].mTable = NEBULA_NONE32;
            mForms[i].mPipeline = NEBULA_NONE32;
            mForms[i].mConstantsFrame = NEBULA_NONE32;
        }
    }
    return &mForms[index];
}

MaterialDraw::MaterialDraw() {
    clear();
}

MaterialDraw::MaterialDraw(Material* pMaterial) {
    send(pMaterial);
}

void MaterialDraw::clear() {
    mMaterial = nullptr;
    mOwn = nullptr;
    mKey.mReplace = 0;
    mKey.mPass = 0;
    mKey.mNormalCoord = false;
    mKey.mFogLinear = false;
    mKey.mLit = false;
    mFormLit = false;
    mEdits = 0;
    mHasOverride = false;
    mHasState = false;
    mZeroAlphaRef = false;
    mState = 0;
    mImageEdits = nullptr;
    mCoordEdits = nullptr;
    mCoordinateTexture = false;
    mFlat = false;
    mForm = -1;
    mOverride[0] = mOverride[1] = mOverride[2] = mOverride[3] = 0.0f;
}

void MaterialDraw::send(Material* pMaterial) {
    clear();
    mMaterial = pMaterial;
    if (pMaterial->hasAmbient()) {
        MaterialAmbient::set(0, pMaterial->mAmbientColor[0]);
        MaterialAmbient::set(1, pMaterial->mAmbientColor[1]);
    }
}

void MaterialDraw::sendOwn(Material* pMaterial, const Material* pShared) {
    mOwn = pMaterial != nullptr && pMaterial != pShared ? pMaterial : nullptr;
}

void MaterialDraw::override(u32 mode, f32 a0, f32 a1, f32 ref) {
    mKey.mReplace = static_cast< u8 >(mode);
    mHasOverride = true;
    mOverride[0] = static_cast< f32 >(mode);
    mOverride[1] = a0;
    mOverride[2] = a1;
    mOverride[3] = ref;
    mForm = -1;
}

void MaterialDraw::overrideAlpha(f32 alpha) {
    if (mOverride[0] == 5.0f) {
        mOverride[1] = alpha;
    }
}

void MaterialDraw::overrideCoordinate(u32 texture, u32 width, u32 height) {
    mKey.mNormalCoord = true;
    mForm = -1;
    mScale0[0] = mScale0[2] = width;
    mScale0[1] = mScale0[3] = height;
    mEdits |= Edit_Scale0;
    swapImage(0, texture);
    mCoordinateTexture = true;
}

MaterialDraw::ImageEdit* MaterialDraw::findImage(u32 map) const {
    for (ImageEdit* pEdit = mImageEdits; pEdit != nullptr; pEdit = pEdit->mNext) {
        if (pEdit->mMap == map) {
            return pEdit;
        }
    }
    return nullptr;
}

MaterialDraw::CoordEdit* MaterialDraw::findCoord(u32 coord) const {
    for (CoordEdit* pEdit = mCoordEdits; pEdit != nullptr; pEdit = pEdit->mNext) {
        if (pEdit->mCoord == coord) {
            return pEdit;
        }
    }
    return nullptr;
}

void MaterialDraw::swapImage(u32 map, u32 texture) {
    ImageEdit* pEdit = findImage(map);
    if (pEdit == nullptr) {
        pEdit = Frame::alloc< ImageEdit >(1);
        pEdit->mNext = mImageEdits;
        pEdit->mMap = map;
        mImageEdits = pEdit;
    }
    pEdit->mTexture = texture;
}

void MaterialDraw::applyPass(u8 pass) {
    mKey.mPass |= pass;
    if ((pass & NEBULA_FORM_PASS_PLAYER_OPACITY) != 0) {
        mZeroAlphaRef = true;
    }
    mForm = -1;
}

void MaterialDraw::setCoordinate(u32 coord, const f32 (*pMtx)[4]) {
    CoordEdit* pEdit = findCoord(coord);
    if (pEdit == nullptr) {
        pEdit = Frame::alloc< CoordEdit >(1);
        pEdit->mNext = mCoordEdits;
        pEdit->mCoord = coord;
        mCoordEdits = pEdit;
    }
    memcpy(pEdit->mRows, pMtx, sizeof(pEdit->mRows));
    mEdits |= Edit_Coord;
}

void MaterialDraw::setRegister(MaterialRegister reg, NebulaColor8 color) {
    const u32 number = reg - MaterialRegister_0;
    setColor(mRegisters[number], color);
    mEdits |= Edit_Register1 << number;
}

const f32* MaterialDraw::getRegister(MaterialRegister reg) {
    const u32 number = reg - MaterialRegister_0;
    if ((mEdits & (Edit_Register1 << number)) == 0) {
        getMaterial()->fillRow(static_cast< u32 >(NEBULA_ROW_REGISTER + number), mRegisters[number]);
        mEdits |= Edit_Register1 << number;
    }
    return mRegisters[number];
}

void MaterialDraw::setMaterialColor(u32 channel, NebulaColor8 color) {
    setColor(mMaterialColors[channel & 1], color);
    mEdits |= Edit_MaterialColor0 << (channel & 1);
}

void MaterialDraw::setAmbient(u32 channel, NebulaColor8 color) {
    setColor(mAmbient[channel & 1], color);
    mEdits |= Edit_Ambient0 << (channel & 1);
}

void MaterialDraw::setFog(f32 start, f32 end, f32 nearZ, f32 farZ, NebulaColor8 color) {
    mFogValues[0][0] = start;
    mFogValues[0][1] = end;
    mFogValues[0][2] = nearZ;
    mFogValues[0][3] = farZ;
    mFogValues[1][0] = color.r / 255.0f;
    mFogValues[1][1] = color.g / 255.0f;
    mFogValues[1][2] = color.b / 255.0f;
    mFogValues[1][3] = 2.0f;
    mEdits |= Edit_Fog;
    mKey.mFogLinear = (mMaterial->mGx->flags & NEBULA_MATERIAL_HAS_FOG) == 0;
    mForm = -1;
}

void MaterialDraw::setState(u32 state) {
    mState = state;
    mHasState = true;
}

u32 MaterialDraw::getState() const {
    return mHasState ? mState : mMaterial->mFile->state;
}

void MaterialDraw::setFlatColor(f32 r, f32 g, f32 b, f32 a) {
    mFlat = true;
    mFlatColor[0] = r;
    mFlatColor[1] = g;
    mFlatColor[2] = b;
    mFlatColor[3] = a;
}

s32 MaterialDraw::resolveForm() {
    Material* pMaterial = getMaterial();
    mKey.mLit = Frame::pixelLit();
    s32 form = pMaterial->findForm(mKey);
    if (form < 0 && mKey.mLit) {
        mKey.mLit = false;
        form = pMaterial->findForm(mKey);
    }
    if (form < 0 && (mKey.mPass & NEBULA_FORM_PASS_FLEXIBLE_COORDINATES) != 0) {
        // A model a mod made for one object used by another: drawn as it is, not lost.
        mKey.mPass &= static_cast< u8 >(~NEBULA_FORM_PASS_FLEXIBLE_COORDINATES);
        form = pMaterial->findForm(mKey);
    }
    return form;
}

void MaterialDraw::applyEdits(const u32* pRows, u32 count, f32 (*pOut)[4]) const {
    for (u32 i = 0; i < count; i++) {
        const u32 row = pRows[i];
        f32* pRow = pOut[i];
        if (row >= NEBULA_ROW_COORD) {
            const u32 at = row - NEBULA_ROW_COORD;
            const CoordEdit* pEdit = findCoord(at / 3);
            if (pEdit != nullptr) {
                memcpy(pRow, pEdit->mRows[at % 3], sizeof(f32) * 4);
            }
        } else if (row == NEBULA_ROW_SCALE) {
            if ((mEdits & Edit_Scale0) != 0) {
                memcpy(pRow, mScale0, sizeof(mScale0));
            }
        } else if (row == NEBULA_ROW_OVERRIDE) {
            memcpy(pRow, mOverride, sizeof(mOverride));
        } else if (row == NEBULA_ROW_ALPHA_REF) {
            if (mZeroAlphaRef) {
                pRow[0] = pRow[1] = 0.0f;
            }
        } else if (row == NEBULA_ROW_FOG || row == NEBULA_ROW_FOG_COLOR) {
            if ((mEdits & Edit_Fog) != 0) {
                memcpy(pRow, mFogValues[row - NEBULA_ROW_FOG], sizeof(f32) * 4);
            }
        } else if (row >= NEBULA_ROW_AMBIENT_COLOR && row < NEBULA_ROW_AMBIENT_COLOR + 2) {
            if ((mEdits & (Edit_Ambient0 << (row - NEBULA_ROW_AMBIENT_COLOR))) != 0) {
                memcpy(pRow, mAmbient[row - NEBULA_ROW_AMBIENT_COLOR], sizeof(f32) * 4);
            }
        } else if (row >= NEBULA_ROW_MATERIAL_COLOR && row < NEBULA_ROW_MATERIAL_COLOR + 2) {
            if ((mEdits & (Edit_MaterialColor0 << (row - NEBULA_ROW_MATERIAL_COLOR))) != 0) {
                memcpy(pRow, mMaterialColors[row - NEBULA_ROW_MATERIAL_COLOR], sizeof(f32) * 4);
            }
        } else if (row >= NEBULA_ROW_REGISTER && row < NEBULA_ROW_REGISTER + 3) {
            if ((mEdits & (Edit_Register1 << (row - NEBULA_ROW_REGISTER))) != 0) {
                memcpy(pRow, mRegisters[row - NEBULA_ROW_REGISTER], sizeof(f32) * 4);
            }
        }
    }
}

namespace {
    // Which vertex rows begin a coordinate matrix: between two game frames these move as matrices, the rest mix.
    u32* coordRowsOf(const u32* pRows, u32 count, u32* pCount) {
        *pCount = 0;
        for (u32 i = 0; i < count; ++i) {
            if (pRows[i] >= NEBULA_ROW_COORD && (pRows[i] - NEBULA_ROW_COORD) % 3 == 0) { ++*pCount; }
        }
        u32* rows = *pCount != 0 ? new u32[*pCount] : nullptr;
        u32 next = 0;
        for (u32 i = 0; i < count; ++i) {
            if (pRows[i] >= NEBULA_ROW_COORD && (pRows[i] - NEBULA_ROW_COORD) % 3 == 0) { rows[next++] = i; }
        }
        return rows;
    }

    bool readsAmbient(const NebulaModelFormEntry& rForm, const ModelData* pData) {
        const u32* pPixel = pData->getFormRows(rForm.first_pixel_row);
        for (u32 i = 0; i < rForm.pixel_row_count; i++) {
            if (pPixel[i] == NEBULA_ROW_AMBIENT_COLOR || pPixel[i] == NEBULA_ROW_AMBIENT_COLOR + 1) {
                return true;
            }
        }
        const u32* pVertex = pData->getFormRows(rForm.first_vertex_row);
        for (u32 i = 0; i < rForm.vertex_row_count; i++) {
            if (pVertex[i] == NEBULA_ROW_AMBIENT_COLOR || pVertex[i] == NEBULA_ROW_AMBIENT_COLOR + 1) {
                return true;
            }
        }
        return false;
    }
}  // namespace

u32 MaterialDraw::constantsOf(s32 formIndex, const NebulaModelFormEntry& rForm) {
    Material* pMaterial = getMaterial();
    Material::FormState* pState = pMaterial->formState(formIndex);
    const u32 rowCount = rForm.vertex_row_count + rForm.pixel_row_count;
    if (!pState->mAnalysed) {
        pState->mAnalysed = true;
        pState->mReadsAmbient = readsAmbient(rForm, pMaterial->mData);
        pState->mCoordRows = coordRowsOf(pMaterial->mData->getFormRows(rForm.first_vertex_row), rForm.vertex_row_count, &pState->mCoordRowCount);
        pState->mGroup = RenderPath::materialGroup(*pMaterial->mFile, pMaterial->mGx->warp_count, rForm);
    }
    // The switch (FRAME-MODEL 2.7.3): the path the form's group is drawn by in this list, marked on what it writes.
    // Until R3.2c gives step 3's new path its code, the new path writes what the old one writes, with its bit.
    const RenderPath::Group group = static_cast< RenderPath::Group >(pState->mGroup);
    const u32 pathFlags = Frame::paths().of(group) == RenderPath::Path_New ? static_cast< u32 >(NEBULA_CONSTANTS_PATH_MATERIAL) : 0u;
#if defined(NEBULA_TEST_PATHS_PLANT)
    // The plant of R3.2a's test tool (a test build only, never shipped): plain unlit's new path writes one row moved,
    // a difference the gate's paths/<renderer> checks must refuse.
    const bool planted = pathFlags != 0 && group == RenderPath::Group_PlainUnlit;
#else
    const bool planted = false;
#endif
    const bool plain = mEdits == 0 && !mHasOverride && !mZeroAlphaRef && !planted;

    if (pMaterial->mFollowsView) {
        // The effect matrices these maps hold are the game's to change at any time.
        pMaterial->calc();
    }

    // A material nothing moves is one registered slot, for as long as it stays as it was registered.
    if (plain && mOwn == nullptr && !pState->mReadsAmbient && !pMaterial->mFollowsView &&
        (pState->mSlot == NEBULA_NONE32 || pState->mSlotStamp == pMaterial->mStamp)) {
        if (pState->mSlot == NEBULA_NONE32) {
            f32 (*pRows)[4] = static_cast< f32 (*)[4] >(Frame::arena(rowCount * 16, 16));
            pMaterial->fillRows(rForm, pRows);
            const NebulaHostServices* pHost = nebula_host();
            pState->mSlot = pHost->material_register(pHost->user, pRows, rForm.vertex_row_count, rForm.pixel_row_count);
            pState->mSlotStamp = pMaterial->mStamp;
        }
        return Frame::addConstants(pState->mSlot, rForm.vertex_row_count, rForm.pixel_row_count, nullptr, pState->mCoordRows, pState->mCoordRowCount,
                                   pathFlags);
    }

    // Moved, edited or lit by the ambient colours: rows in the frame, once a frame while they stay the same (for a form
    // that reads the ambient colours, while those are the ones its rows were filled with; in the plain module only: a
    // module with hook points fills such a form's rows at every draw).
#if defined(NEBULA_PLAIN_MODULE)
    const bool ambientKept = !pState->mReadsAmbient || pState->mConstantsAmbient == MaterialAmbient::generation();
#else
    const bool ambientKept = !pState->mReadsAmbient;
#endif
    if (plain && pState->mConstantsFrame == Frame::number() && pState->mConstantsStamp == pMaterial->mStamp && ambientKept &&
        pState->mConstantsFlags == pathFlags) {
        return pState->mConstantsIndex;
    }
    f32 (*pRows)[4] = static_cast< f32 (*)[4] >(Frame::arena(rowCount * 16, 16));
    pMaterial->fillRows(rForm, pRows);
    if (!plain) {
        applyEdits(pMaterial->mData->getFormRows(rForm.first_vertex_row), rForm.vertex_row_count, pRows);
        applyEdits(pMaterial->mData->getFormRows(rForm.first_pixel_row), rForm.pixel_row_count, pRows + rForm.vertex_row_count);
    }
    if (planted && rowCount != 0) {
        // Past the compare's tolerance of 1 in a channel (8 steps of 1/255), on the first pixel row, else the first row.
        f32* pRow = pRows[rForm.pixel_row_count != 0 ? rForm.vertex_row_count : 0];
        pRow[0] = pRow[0] > 0.5f ? pRow[0] - 8.0f / 255.0f : pRow[0] + 8.0f / 255.0f;
    }
    const u32 index = Frame::addConstants(NEBULA_NONE32, rForm.vertex_row_count, rForm.pixel_row_count, pRows, pState->mCoordRows, pState->mCoordRowCount,
                                          pathFlags);
    if (plain) {
        pState->mConstantsFrame = Frame::number();
        pState->mConstantsStamp = pMaterial->mStamp;
        pState->mConstantsIndex = index;
        pState->mConstantsAmbient = MaterialAmbient::generation();
        pState->mConstantsFlags = pathFlags;
    }
    return index;
}

u32 MaterialDraw::tableOf(s32 formIndex, const NebulaModelFormEntry& rForm) {
    Material* pMaterial = getMaterial();
    Material::FormState* pState = pMaterial->formState(formIndex);
    ModelData* pData = pMaterial->mData;
    if (mImageEdits == nullptr && pState->mTable != NEBULA_NONE32 && pState->mTableStamp == pMaterial->mTextureStamp &&
        pState->mTableDataStamp == pData->getTextureStamp()) {
        return pState->mTable;
    }
    // A draw that swaps one map's image (PlayerModel, overrideCoordinate): the form keeps that swap's table, its list
    // built and registered once.
    const ImageEdit* pSwap = mImageEdits != nullptr && mImageEdits->mNext == nullptr ? mImageEdits : nullptr;
    if (pSwap != nullptr) {
        const u32 kept = pState->mSwaps.find(pSwap->mMap, pSwap->mTexture, mCoordinateTexture, pMaterial->mTextureStamp,
                                             pData->getTextureStamp());
        if (kept != SwapTables::cNone) {
            return kept;
        }
    }

    NebulaFrameTexture* list = rForm.texture_count != 0 ? Frame::alloc< NebulaFrameTexture >(rForm.texture_count) : nullptr;
    const u8* pNumbers = pData->getFormMaps(rForm.first_texture);
    for (u32 i = 0; i < rForm.texture_count; i++) {
        const u32 map = pNumbers[i];
        NebulaFrameTexture& rOut = list[i];
        memset(&rOut, 0, sizeof(rOut));
        const u32 number = pMaterial->getTextureIndex(map);
        if (number != NEBULA_NONE32) {
            rOut.texture = pData->getTextureId(number);
            setFrameSampler(rOut, pData->getTexture(number)->mSampler);
        }
        const ImageEdit* pImage = findImage(map);
        if (pImage != nullptr) {
            rOut.texture = pImage->mTexture;
            if (map == 0 && mCoordinateTexture) {
                memset(&rOut, 0, sizeof(rOut));
                rOut.texture = pImage->mTexture;
                rOut.wrap_s = 1;
                rOut.wrap_t = 1;
                rOut.min_linear = 1;
                rOut.mag_linear = 1;
            }
        }
    }
    const NebulaHostServices* pHost = nebula_host();
    const u32 table = pHost->texture_table(pHost->user, list, rForm.texture_count);
    if (mImageEdits == nullptr) {
        pState->mTable = table;
        pState->mTableStamp = pMaterial->mTextureStamp;
        pState->mTableDataStamp = pData->getTextureStamp();
    } else if (pSwap != nullptr) {
        pState->mSwaps.keep(pSwap->mMap, pSwap->mTexture, mCoordinateTexture, pMaterial->mTextureStamp,
                            pData->getTextureStamp(), table);
    }
    return table;
}

void meshLayoutInput(NebulaPipelineDesc* pDesc, NebulaLayoutInput* pInputs, u16 semantic, const NebulaModelMesh& rMesh) {
    {
        NebulaLayoutInput& rInput = pInputs[pDesc->input_count++];
        rInput.semantic = semantic;
        const auto place = [&rInput](u8 stream, u8 format, u32 offset, u32 stride) {
            rInput.stream = stream;
            rInput.format = format;
            rInput.offset = offset;
            rInput.stride = stride;
        };
        const auto further = [&rMesh, &place](u8 format, u32 offset) {
            place(3, format, offset, rMesh.further_stride);
        };
        const NebulaModelMeshCoord* pCoords = nebula_mesh_coords(&rMesh);
        u32 coords = 0;
        for (u32 n = 1; n < rMesh.coord_count; n++) {
            if (pCoords[n].stream != NEBULA_MESH_NO_COORD) {
                coords++;
            }
        }
        const u32 afterCoords = static_cast< u32 >(coords * 8);
        const u32 afterColor = static_cast< u32 >(afterCoords + ((rMesh.attributes & NEBULA_MESH_COLOR1) != 0 ? 4 : 0));
        switch (semantic) {
        case NEBULA_INPUT_NORMAL:
            if ((rMesh.attributes & NEBULA_MESH_NORMAL) != 0) {
                place(1, 0, 0, 24);
                return;
            }
            break;
        case NEBULA_INPUT_COLOR0:
            if ((rMesh.attributes & NEBULA_MESH_COLOR0) != 0) {
                place(1, 2, 12, 24);
                return;
            }
            break;
        case NEBULA_INPUT_COLOR1:
            if ((rMesh.attributes & NEBULA_MESH_COLOR1) != 0) {
                further(2, afterCoords);
                return;
            }
            break;
        case NEBULA_INPUT_TANGENT:
            if ((rMesh.attributes & NEBULA_MESH_TANGENTS) != 0) {
                further(0, afterColor);
                return;
            }
            break;
        case NEBULA_INPUT_BINORMAL:
            if ((rMesh.attributes & NEBULA_MESH_TANGENTS) != 0) {
                further(0, static_cast< u32 >(afterColor + 12));
                return;
            }
            break;
        default: {
            const u32 number = semantic - NEBULA_INPUT_COORD0;
            if (number < rMesh.coord_count && pCoords[number].stream != NEBULA_MESH_NO_COORD) {
                const NebulaModelMeshCoord& rCoord = pCoords[number];
                if (rCoord.stream == 1) {
                    place(1, 1, rCoord.offset, 24);
                } else {
                    further(1, rCoord.offset);
                }
                return;
            }
            break;
        }
        }
        // What the mesh has none of reads zero.
        place(NEBULA_STREAM_ZERO,
              semantic >= NEBULA_INPUT_COORD0                                    ? 1
              : semantic == NEBULA_INPUT_COLOR0 || semantic == NEBULA_INPUT_COLOR1 ? 2
                                                                                 : 0,
              0, 0);
    }
}

// Exact for meshes with up to six coordinates (attributes 5 bits, stride 11 bits, a byte a coordinate: its stream 1,
// 3 or none and its place among stream 3's in eights); a 64-bit hash of them past that.
u64 meshLayoutKey(const NebulaModelMesh& rMesh) {
    const NebulaModelMeshCoord* pCoords = nebula_mesh_coords(&rMesh);
    u64 key = static_cast< u64 >(rMesh.attributes & 0x1F) | static_cast< u64 >(rMesh.further_stride & 0x7FF) << 5;
    if (rMesh.coord_count <= 6) {
        for (u32 n = 0; n < rMesh.coord_count; n++) {
            const u64 code = pCoords[n].stream == NEBULA_MESH_NO_COORD ? 0 : pCoords[n].stream == 1 ? 1 : 2 + pCoords[n].offset / 8;
            key |= code << (16 + n * 8);
        }
        return key;
    }
    key = (key ^ rMesh.coord_count) * 0x100000001B3ull | 1ull << 63;
    for (u32 n = 0; n < rMesh.coord_count; n++) {
        key = (key ^ pCoords[n].stream ^ static_cast< u64 >(pCoords[n].offset) << 8) * 0x100000001B3ull;
    }
    return key | 1ull << 63;
}

u32 MaterialDraw::pipelineOf(s32 formIndex, const NebulaModelFormEntry& rForm, const Mesh* pMesh) {
    Material* pMaterial = getMaterial();
    Material::FormState* pState = pMaterial->formState(formIndex);
    const u32 state = Frame::finishState(getState());
    const u64 layout = meshLayoutKey(*pMesh->mFile);
    if (pState->mPipeline != NEBULA_NONE32 && pState->mPipelineState == state && pState->mPipelineLayout == layout) {
        return pState->mPipeline;
    }
    NebulaPipelineDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.vertex = rForm.vertex;
    desc.pixel = rForm.pixel;
    desc.state = state;
    const u8* pInputs = pMaterial->mData->getFormInputs(rForm.first_input);
    u16 programCoord = 0;
    NebulaLayoutInput* pRoom = Frame::layoutRoom(Frame::cLayoutRoomBuild, rForm.input_count);
    for (u32 i = 0; i < rForm.input_count; i++) {
        meshLayoutInput(&desc, pRoom, pInputs[i], *pMesh->mFile);
        if (pInputs[i] >= NEBULA_INPUT_COORD0) {
            pRoom[desc.input_count - 1].semantic = static_cast< u16 >(NEBULA_INPUT_COORD0 + programCoord++);
        }
    }
    const NebulaHostServices* pHost = nebula_host();
    pState->mPipeline = pHost->pipeline_register(pHost->user, &desc, pRoom);
    pState->mPipelineState = state;
    pState->mPipelineLayout = layout;
    return pState->mPipeline;
}

void MaterialDraw::bind(TypedDraw& rDraw) {
    Material* pMaterial = getMaterial();
    if (mForm < 0 || mFormLit != Frame::pixelLit()) {
        mFormLit = Frame::pixelLit();
        mForm = resolveForm();
        if (mForm < 0) {
            Frame::notDrawn(pMaterial->mData, pMaterial->mIndex, mKey.mReplace, mKey.mPass);
            return;
        }
    }
    const NebulaModelFormEntry& rForm = *pMaterial->getForm(mForm);
    rDraw.setForm(rForm.vertex, rForm.pixel, pMaterial->mData->getFormInputs(rForm.first_input), rForm.input_count,
                  constantsOf(mForm, rForm), tableOf(mForm, rForm), getState());
    rDraw.setSource(pMaterial->mSourceHash);
}

void MaterialDraw::draw(Model* pModel, Mesh* pMesh) {
    Material* pMaterial = getMaterial();
    if (mFlat) {
        drawFlat(pModel, pMesh);
        return;
    }
    if (mForm < 0 || mFormLit != Frame::pixelLit()) {
        mFormLit = Frame::pixelLit();
        mForm = resolveForm();
        if (mForm < 0) {
            Frame::notDrawn(pMaterial->mData, pMaterial->mIndex, mKey.mReplace, mKey.mPass);
            return;
        }
    }
    const NebulaModelFormEntry& rForm = *pMaterial->getForm(mForm);
    NebulaFrameItem& rItem = Frame::addItem();
    rItem.mesh = pMesh->mGpuMesh;
    rItem.pipeline = pipelineOf(mForm, rForm, pMesh);
    rItem.constants = constantsOf(mForm, rForm);
    rItem.textures = tableOf(mForm, rForm);
    rItem.block = pModel->block(pMaterial);
    rItem.slot = pModel->getSlot();
    // The life, then the steps whose constants must not blend (MarioShadowProjmapMtxSetter): the pose pairs through the life alone.
    rItem.generation = pModel->mMotionEpoch * 4099u + pModel->mItemJumps;
    rItem.part = pMesh->mIndex;
    rItem.source_hash = pMaterial->mSourceHash;
    rItem.matrix = pMesh->mFile->single_matrix != NEBULA_MODEL_NONE ? pMesh->mFile->single_matrix : 0;
    rItem.view = Frame::currentView();
    rItem.light_set = Frame::currentLightSet(rItem.block);
    rItem.flags = static_cast< u32 >(mKey.mReplace != 0 || mKey.mPass != 0 ? NEBULA_ITEM_PLAIN_MESH : 0);
    rItem.line_width = 0.0f;
    rItem.point_size = 0.0f;
}

void MaterialDraw::drawUnder(TypedDraw& rDraw, Mesh* pMesh) {
    Material* pMaterial = getMaterial();
    if (mForm < 0 || mFormLit != Frame::pixelLit()) {
        mFormLit = Frame::pixelLit();
        mForm = resolveForm();
        if (mForm < 0) {
            Frame::notDrawn(pMaterial->mData, pMaterial->mIndex, mKey.mReplace, mKey.mPass);
            return;
        }
    }
    const NebulaModelFormEntry& rForm = *pMaterial->getForm(mForm);
    const u32 block = rDraw.currentBlock();
    NebulaFrameItem& rItem = Frame::addItem();
    rItem.mesh = pMesh->mGpuMesh;
    rItem.pipeline = pipelineOf(mForm, rForm, pMesh);
    rItem.constants = constantsOf(mForm, rForm);
    rItem.textures = tableOf(mForm, rForm);
    rItem.block = block;
    rItem.slot = Frame::objectSlot();
    rItem.generation = Frame::objectGeneration();
    rItem.part = Frame::nextPart();
    rItem.source_hash = pMaterial->mSourceHash;
    rItem.matrix = 0;
    rItem.view = Frame::currentView();
    rItem.light_set = Frame::currentLightSet(rItem.block);
    rItem.flags = NEBULA_ITEM_PLAIN_MESH | NEBULA_ITEM_ONE_MATRIX;
    rItem.line_width = 0.0f;
    rItem.point_size = 0.0f;
}

void MaterialDraw::drawFlat(Model* pModel, Mesh* pMesh) {
    NebulaFrameItem& rItem = Frame::addItem();
    rItem.mesh = pMesh->mGpuMesh;
    rItem.pipeline = Frame::sitePipeline(NEBULA_SHADER_FLAT_COLOR, Frame::finishState(getState()), pMesh->mFile);
    f32 (*pRows)[4] = static_cast< f32 (*)[4] >(Frame::arena(16, 16));
    memcpy(pRows[0], mFlatColor, sizeof(mFlatColor));
    rItem.constants = Frame::addConstants(NEBULA_NONE32, 0, 1, pRows, nullptr, 0);
    rItem.textures = 0;
    rItem.block = pModel->block(getMaterial());
    rItem.slot = pModel->getSlot();
    rItem.generation = pModel->mMotionEpoch * 4099u + pModel->mItemJumps;
    rItem.part = pMesh->mIndex;
    rItem.source_hash = getMaterial()->mSourceHash;
    rItem.matrix = pMesh->mFile->single_matrix != NEBULA_MODEL_NONE ? pMesh->mFile->single_matrix : 0;
    rItem.view = Frame::currentView();
    rItem.light_set = Frame::currentLightSet(rItem.block);
    rItem.flags = NEBULA_ITEM_PLAIN_MESH;
    rItem.line_width = 0.0f;
    rItem.point_size = 0.0f;
}
