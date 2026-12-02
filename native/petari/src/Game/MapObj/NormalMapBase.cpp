#include "Game/Render/FrameList.hpp"
#include "Game/MapObj/NormalMapBase.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/Util.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/Transform.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Render/GameTexture.hpp"
#include <cmath>
#include <cstring>
#include <nebula_format.h>
#include "Game/System/LumaCore.hpp"

namespace {
    // The object's native material (runtime/src/render/materials/normal_map.hlsl): drawSetting and setStageForObject
    // set its program, each normal-mapped shape its textures, colours and indirect matrix (drawMaterialSetting).
    SiteMaterial sNormalMap;
    // Its coordinate matrices' first row among its constants (MaterialConstants::coord).
    const u32 cCoordRows = 10;

    // A material the object draws through its normal map, by the name its model gives it.
    bool isNormalMapMaterial(const char* pName) {
        return strstr(pName, "Normal") != nullptr || strstr(pName, "Nrm") != nullptr;
    }
}  // namespace

NormalMapBase::NormalMapBase(const char* pName)
    : LiveActor(pName), mTextures(nullptr), mShapes(nullptr), mShapeCount(0), mPlainMaterials(nullptr), mPlainCount(0) {
    lumacore::setClass(this, lumacore::kClassId< NormalMapBase >);
    mTexFlags = 0;
    mGradTexMode = 0;
    mBackLightMode = 0;
}

void NormalMapBase::setup(const char* pName) {
    initModelManagerWithAnm(pName, nullptr, false);
    MR::connectToScene(this, MR::MovementType_MapObj, MR::CalcAnimType_MapObj, MR::DrawBufferType_None, MR::DrawType_NormalMap);
    MR::initLightCtrlNoDrawMapObj(this);
    setupLighting();
    setupTexture();
    MR::invalidateClipping(this);
    appear();
}

void NormalMapBase::initNormalMap() {
    setupLighting();
    setupTexture();
}

void NormalMapBase::setupLighting() {
    mStageColor0.r = 0;
    mStageColor0.g = 0;
    mStageColor0.b = 0;
    mStageColor0.a = 0;
    mStageColor1.r = 0;
    mStageColor1.g = 0;
    mStageColor1.b = 0;
    mStageColor1.a = 0;
    mDrawFlags = 0;
    mLightAMode = 0;
    mLightBMode = 1;
    mHardLightColorMask = 0;
    mHardLightAlphaMask = 4;
    mUseModelStageColor = 0;
    mUseModelLightReg = 0;
    mLightingHighLevel = 255;
    mLightingLowLevel = 0;
    mAmbColor = 64;
    mMatColor = 255;
    mAmbAlpha = 128;
    mMatAlpha = 255;
    MR::FormattedName fileName("%s.nrm.txt", MR::getModelResName(this));
    if (MR::getResourceHolder(this)->mFileInfoTable->isExistRes(fileName.c_str())) {
        const char* pData = static_cast< const char* >(MR::getResourceHolder(this)->mFileInfoTable->getRes(fileName.c_str()));
        loadData(pData, MR::getResourceHolder(this)->mFileInfoTable->findFileInfo(fileName.c_str())->mSize);
    }
}

void NormalMapBase::setupTexture() {
    mNormalTex = nullptr;
    const u32 textureCount = MR::getModelData(this)->getTextureCount();
    delete[] mTextures;
    mTextures = new GameTexture*[textureCount];
    for (u32 i = 0; i < textureCount; i++) {
        const ModelTexture* pOwn = MR::getModelTexture(this, i);
        const char* pName = MR::getTextureName(this, i);
        if (strstr(pName, "Nswap_")) {
            MR::FormattedName fileName("%s.bti", pName + 6);
            // The model's own picture stays when the archive lacks the swap file.
            const ResTIMG* pSwapImage = MR::getTexFromArc(fileName.c_str(), this);
            mNormalTex = pSwapImage != nullptr ? new GameTexture(pSwapImage) : new GameTexture(*pOwn);
            mTextures[i] = mNormalTex;
            mTextures[i]->setFilter(NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        } else if (strstr(pName, "ormal") && !mNormalTex) {
            mNormalTex = new GameTexture(*pOwn);
            mTextures[i] = mNormalTex;
        } else {
            mTextures[i] = new GameTexture(*pOwn);
        }
        // A "Zormal" normal map is final at the cook (cook::texture::swap_normal_map): read as it is.
    }
    findMaterials();
}

// The normal-mapped shapes, each with the first joint whose materials hold a normal-mapped one on it, and the other
// materials: by name, once.
void NormalMapBase::findMaterials() {
    const ModelData* pData = MR::getModelData(this);
    delete[] mShapes;
    delete[] mPlainMaterials;
    mShapes = new NormalMapShape[pData->getMeshCount()];
    mShapeCount = 0;
    for (u32 i = 0; i < pData->getMeshCount(); i++) {
        Mesh* pShape = pData->getMeshAt(i);
        for (u32 j = 0; j < pData->getJointCount(); j++) {
            Joint* pJoint = pData->getJointAt(j);
            Material* pMaterial = pJoint->getMesh();
            while (pMaterial != nullptr &&
                   !(isNormalMapMaterial(MR::getMaterialName(pData, pMaterial->mIndex)) && pMaterial->getMesh() == pShape)) {
                pMaterial = pMaterial->mNext;
            }
            if (pMaterial != nullptr) {
                NormalMapShape& rShape = mShapes[mShapeCount++];
                rShape.mShape = pShape;
                rShape.mJoint = pJoint;
                rShape.mMaterial = pMaterial;
                break;
            }
        }
    }
    mPlainMaterials = new Material*[pData->getMaterialCount()];
    mPlainCount = 0;
    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
        Material* pMaterial = pData->getMaterialAt(i);
        if (!isNormalMapMaterial(MR::getMaterialName(pData, pMaterial->mIndex))) {
            mPlainMaterials[mPlainCount++] = pMaterial;
        }
    }
}

void NormalMapBase::control() {
}

void NormalMapBase::calcAnim() {
    LiveActor::calcAnim();
    MR::getModel(this)->viewCalc();
}

void NormalMapBase::draw() const {
    if (!MR::isDead(this)) {
        MR::loadActorLight(this);
        MR::loadViewMtx();
        MR::loadProjectionMtx();
        const Pos3f& rCameraViewMtx = MR::getCameraViewMtx();
        Pos3f lightMtx;
        Mtx mtx;
        NebulaMtxIdentity(mtx);
        MR::makeMtxTRS(mtx, this);
        MR::multMtx(mtx, mtx, rCameraViewMtx);
        NebulaMtxCopy(mtx, mDrawMtx);

        MR::makeMtxTR(lightMtx, this);
        MR::normalize(&lightMtx);
        drawSetting(lightMtx);
        shapeAnalyzeDraw(MR::getModel(this));
        standardDraw(MR::getModel(this));
    }
}

void NormalMapBase::updateLightMtx(MtxPtr pMtx) const {
    Pos3f inverse;
    f32 indMtx[2][3];
    Vec3f lightA;
    Vec3f lightB;
    Vec3f localA;
    Vec3f localB;
    switch (mLightAMode) {
    case 0:
        MR::calcLightPos0(&lightA, this);
        break;
    case 1:
        MR::calcLightPos1(&lightA, this);
        break;
    default:
        lightA.zero();
        break;
    }

    MR::normalizeOrZero(&lightA);
    switch (mLightBMode) {
    case 1:
        MR::calcLightPos1(&lightB, this);
        break;
    case 2:
        lightB = mPosition - MR::getCamZdir() * 100000.0f;
        break;
    default:
        lightB.zero();
        break;
    }

    MR::normalizeOrZero(&lightB);
    localA = lightA;
    localB = lightB;
    NebulaMtxInverse(getBaseMtx(), inverse);
    MR::normalize(&inverse);
    NebulaMtxMultVecSR(inverse, &localA, &localA);
    NebulaMtxMultVecSR(inverse, &localB, &localB);
    if (pMtx) {
        Vec3f light(localA * 0.5f);
        light *= 1.0077f;
        indMtx[0][0] = light.x * pMtx[0][0] + light.y * pMtx[1][0] + light.z * pMtx[2][0];
        indMtx[0][1] = light.x * pMtx[0][1] + light.y * pMtx[1][1] + light.z * pMtx[2][1];
        indMtx[0][2] = light.x * pMtx[0][2] + light.y * pMtx[1][2] + light.z * pMtx[2][2];
        light = localB * 0.5f;
        light *= 1.0077f;
        indMtx[1][0] = light.x * pMtx[0][0] + light.y * pMtx[1][0] + light.z * pMtx[2][0];
        indMtx[1][1] = light.x * pMtx[0][1] + light.y * pMtx[1][1] + light.z * pMtx[2][1];
        indMtx[1][2] = light.x * pMtx[0][2] + light.y * pMtx[1][2] + light.z * pMtx[2][2];
    } else {
        indMtx[0][0] = 0.5f * -localA.x;
        indMtx[0][1] = 0.5f * -localA.y;
        indMtx[0][2] = 0.5f * -localA.z;
        indMtx[1][0] = 0.5f * -localB.x;
        indMtx[1][1] = 0.5f * -localB.y;
        indMtx[1][2] = 0.5f * -localB.z;
    }

    // The indirect matrix (scale exponent 0) as the material's rows.
    for (u32 c = 0; c < 3; c++) {
        sNormalMap.constants[16 + c] = indMtx[0][c];
        sNormalMap.constants[20 + c] = indMtx[1][c];
    }
}

void NormalMapBase::standardDraw(Model* pModel) const {
    if ((mDrawFlags & 0x10) == 0) {
        for (u32 i = 0; i < mPlainCount; i++) {
            MR::simpleDraw(pModel, mPlainMaterials[i]);
        }
    }
}

void NormalMapBase::shapeAnalyzeDraw(Model* pModel) const {
    for (u32 i = 0; i < mShapeCount; i++) {
        const NormalMapShape& rShape = mShapes[i];
        Joint* pJoint = rShape.mJoint;
        Pos3f localMtx;
        Pos3f viewMtx;
        const TransformInfo& rTransform = pJoint->getTransformInfo();
        f32 rotationZ = rTransform.mRotation.z * Angle::cRadianToDegree;
        f32 rotationY = rTransform.mRotation.y * Angle::cRadianToDegree;
        f32 rotationX = rTransform.mRotation.x * Angle::cRadianToDegree;
        MR::makeMtxTRS(localMtx, rTransform.mTranslate.x, rTransform.mTranslate.y, rTransform.mTranslate.z, rotationX, rotationY,
                       rotationZ, rTransform.mScale.x, rTransform.mScale.y, rTransform.mScale.z);
        NebulaMtxConcat(mDrawMtx, localMtx, viewMtx);
        if (pJoint->getMtxType() == 1) {
            billboardMtx(viewMtx);
            Pos3f inverse;
            NebulaMtxInverse(mDrawMtx, inverse);
            NebulaMtxConcat(inverse, viewMtx, localMtx);
        } else if (pJoint->getMtxType() == 2) {
            billboardYMtx(viewMtx);
            Pos3f inverse;
            NebulaMtxInverse(mDrawMtx, inverse);
            NebulaMtxConcat(inverse, viewMtx, localMtx);
        }

        MR::normalize(&localMtx);
        updateLightMtx(localMtx);
        drawMaterialSetting(pModel->getMaterial(rShape.mMaterial->mIndex));
        drawShape(pModel, rShape.mShape);
    }
}

void NormalMapBase::drawShape(Model* pModel, Mesh* pShape) const {
    TypedDraw site(sNormalMap, nullptr, TypedDraw::cGameCamera);
    site.setModelBlock(pModel->getModelData(), pModel->block(pShape->getMaterial()));
    site.drawMesh(pShape);
}

void NormalMapBase::loadNormalTex(const GameTexture* pTex, u32 slot) const {
    SiteTexture obj;
    SiteTextures::init(&obj, pTex->image(), pTex->getWidth(), pTex->getHeight(), NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP);
    if ((mTexFlags & 2) != 0 && (mTexFlags & 0x4) != 0) {
        SiteTextures::setFilter(&obj, NEBULA_FILTER_NEAREST, NEBULA_FILTER_NEAREST, 0.0f, 0.0f, 0.0f, false, 0);
    } else if ((mTexFlags & 0x2) != 0) {
        SiteTextures::setFilter(&obj, NEBULA_FILTER_NEAREST, NEBULA_FILTER_LINEAR, 0.0, 0.0, 0.0, 0, 0);
    } else if ((mTexFlags & 0x4) != 0) {
        SiteTextures::setFilter(&obj, NEBULA_FILTER_LINEAR, NEBULA_FILTER_NEAREST, 0.0, 0.0, 0.0, 0, 0);
    } else {
        SiteTextures::setFilter(&obj, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR, 0.0, 0.0, 0.0, 0, 0);
    }

    sNormalMap.setTexture(slot, obj);
}

void NormalMapBase::loadTexture1(Material* pMaterial) const {
    // A material without the two pictures keeps the ones the last material set.
    const u32 textureCount = MR::getModelData(this)->getTextureCount();
    const u32 baseIndex = pMaterial->getTextureIndex(0);
    const u32 normalIndex = pMaterial->getTextureIndex(1);

    if (baseIndex < textureCount) {
        sNormalMap.setTexture(2, mTextures[baseIndex]);
    }

    if (normalIndex < textureCount) {
        loadNormalTex(mTextures[normalIndex], 0);
    }
}

void NormalMapBase::drawMaterialSetting(Material* pMaterial) const {
    loadTexture1(pMaterial);
    // A material with no texture matrix uses the identity.
    const CoordMatrix* pCoordMatrix = pMaterial->getCoordMatrix(0);
    if (pCoordMatrix != nullptr) {
        sNormalMap.setMatrix(::cCoordRows, 2, pCoordMatrix->getMtx());
    } else {
        Mtx identity;
        NebulaMtxIdentity(identity);
        sNormalMap.setMatrix(::cCoordRows, 2, identity);
    }
    Color8 ambient;
    Color8 material;
    ambient.set(mAmbColor, mAmbColor, mAmbColor, mAmbAlpha);
    material.set(mMatColor, mMatColor, mMatColor, mMatAlpha);
    // The material's colours as it holds them, read without marking anything (P-173).
    const NebulaColor8 modelAmbient = colorBytes(pMaterial->mSources.getAmbientColor(0));
    const NebulaColor8 modelMaterial = colorBytes(pMaterial->mSources.getMaterialColor(0));
    if (mUseModelLightReg & 1) {
        ambient.r = modelAmbient.r;
        ambient.g = modelAmbient.g;
        ambient.b = modelAmbient.b;
    }

    if (mUseModelLightReg & 2) {
        ambient.a = modelAmbient.a;
    }

    if (mUseModelLightReg & 4) {
        material.r = modelMaterial.r;
        material.g = modelMaterial.g;
        material.b = modelMaterial.b;
    }

    if (mUseModelLightReg & 8) {
        material.a = modelMaterial.a;
    }

    sNormalMap.setColor(0, material.r, material.g, material.b, material.a);
    sNormalMap.setColor(4, ambient.r, ambient.g, ambient.b, ambient.a);
    // The two stage colours as the shader reads them: the low 8 bits of each channel's step (a model's register in 255ths
    // rounded to its step), 0 to 1.
    const auto setStageColor = [](u32 at, bool fromModel, const f32* pRegister, const Color10& rColor) {
        const u8 channels[4] = {static_cast< u8 >(rColor.r), static_cast< u8 >(rColor.g), static_cast< u8 >(rColor.b),
                                static_cast< u8 >(rColor.a)};
        for (u32 c = 0; c < 4; c++) {
            const u8 step = fromModel ? static_cast< u8 >(colorStep(pRegister[c], -32768, 32767)) : channels[c];
            sNormalMap.constants[at + c] = step / 255.0f;
        }
    };
    setStageColor(8, mUseModelStageColor, pMaterial->mSources.getRegister(0), mStageColor0);
    setStageColor(12, mUseModelStageColor, pMaterial->mSources.getRegister(1), mStageColor1);
}

void NormalMapBase::drawSetting(MtxPtr pMtx) const {
    sNormalMap.init(NEBULA_SHADER_NORMAL_MAP, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_LEQUAL, true,
                       NEBULA_CULL_BACK);
    sNormalMap.mState.color_write = 1;
    sNormalMap.mState.alpha_write = 0;
    updateLightMtx(pMtx);

    // Channel 0: lit by the hard light mask with the ambient colour from the material and the material colour from
    // the vertex; else by no lights from the material's colours (the model's light registers) or the vertex's. Its
    // alpha: the alpha mask's lights, signed, from the material.
    u32 sources;
    if (mHardLightColorMask) {
        sources = 1;
    } else if (mUseModelLightReg) {
        sources = 0;
    } else {
        sources = 3;
    }
    sNormalMap.constants[24] = static_cast< f32 >(mHardLightColorMask & 0xFF);
    sNormalMap.constants[25] = static_cast< f32 >(mHardLightAlphaMask & 0xFF);
    sNormalMap.constants[26] = static_cast< f32 >(sources);
    setStageForObject();
}

// The stages' selections (normal_map.hlsl): light A and B's colours, the raster, light B's alpha, the back-light mode.
void NormalMapBase::setStageForObject() const {
    // Light A: one, none where the colour mask leaves light 0 out, the ramp for modes 0 and 1. Light B: one, none
    // where the mask leaves light 1 out, the ramp's alpha for mode 1.
    f32 lightA = (mHardLightColorMask & 0x1) == 0 ? 0.0f : 1.0f;
    f32 lightB = (mHardLightColorMask & 0x2) == 0 ? 0.0f : 1.0f;
    if (mLightAMode <= 1) {
        lightA = 2.0f;
    }
    if (mLightBMode == 1) {
        lightB = 2.0f;
    }
    sNormalMap.constants[27] = mBackLightMode;
    sNormalMap.constants[28] = lightA;
    sNormalMap.constants[29] = lightB;
    sNormalMap.constants[30] = mBackLightMode == 4 ? 1.0f : 0.0f;
    sNormalMap.constants[31] = mLightBMode == 2 ? 1.0f : 0.0f;
    sNormalMap.constants[33] = 1.0f;
    // Light A's ramp, evaluated by the shader where the game made a texture of it: its low and high levels, the ambient
    // and material levels it runs between, its curve, nearest sampling and no alpha.
    sNormalMap.constants[34] = mLightingLowLevel;
    sNormalMap.constants[35] = mLightingHighLevel;
    sNormalMap.constants[36] = mAmbColor;
    sNormalMap.constants[37] = mMatColor;
    sNormalMap.constants[38] = static_cast< f32 >(mGradTexMode);
    sNormalMap.constants[39] = static_cast< f32 >(((mTexFlags & 1) != 0 ? 1u : 0u) | ((mDrawFlags & 1) != 0 ? 2u : 0u));
}

// One setting per line: the number leads the line and the name anywhere on it picks the setting.
void NormalMapBase::loadData(const char* pData, u32 size) {
    const char* const pEnd = pData + size;
    const char* pCursor = pData;
    MR::FormattedName lineText;
    while (pCursor < pEnd) {
        const char* pLineEnd = pCursor;
        while (pLineEnd < pEnd && *pLineEnd != '\n' && *pLineEnd != '\r') {
            pLineEnd++;
        }

        const u32 length = static_cast< u32 >(pLineEnd - pCursor);
        char* const line = lineText.room(length + 1);
        memcpy(line, pCursor, length);
        line[length] = '\0';

        pCursor = pLineEnd;
        while (pCursor < pEnd && (*pCursor == '\n' || *pCursor == '\r')) {
            pCursor++;
        }

        MR::scan8(line, "mLightingHighLevel", &mLightingHighLevel);
        MR::scan8(line, "mLightingLowLevel", &mLightingLowLevel);
        MR::scan8(line, "mLightAMode", &mLightAMode);
        MR::scan8(line, "mLightBMode", &mLightBMode);
        MR::scan16(line, "mUseModelLightReg", &mUseModelLightReg);
        MR::scan16(line, "mUseModelTevReg", &mUseModelStageColor);
        MR::scan16(line, "mHardLightColorMask", &mHardLightColorMask);
        MR::scan16(line, "mHardLightAlphaMask", &mHardLightAlphaMask);
        MR::scan8(line, "mBackLightMode", &mBackLightMode);
        MR::scan32(line, "mGradTexMode", &mGradTexMode);
        MR::scan8(line, "mAmbColor", &mAmbColor);
        MR::scan8(line, "mMatColor", &mMatColor);
        MR::scan8(line, "mAmbAlpha", &mAmbAlpha);
        MR::scan8(line, "mMatAlpha", &mMatAlpha);
        MR::scans16x4(line, "mTevColor0", reinterpret_cast< s16* >(&mStageColor0));
        MR::scans16x4(line, "mTevColor1", reinterpret_cast< s16* >(&mStageColor1));
    }
}
