#include "Game/Util/FurDrawer.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/LiveActor/MaterialCtrl.hpp"
#include "Game/Util/FurMap.hpp"
#include "Game/Util/FurParam.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/ModelData.hpp"
#include <cmath>

namespace {
    const u32 cFurMapSeed = 1;
    // Shell pixels at or under this alpha (0-255) are not drawn.
    const f32 cAlphaReference = 32.0f;

    // The fur's material while a writer of lists draws fur (G3.6: each its own, Frame::local).
    struct FurState {
        // The fur's native material (runtime/src/render/materials/fur.hlsl) as setupMaterial set it; each shell sends it
        // with its own brightness, alphas and reach.
        SiteMaterial mMaterial;
    };

    FurState& drawerState() {
        return Frame::local< FurState >(Frame::Local_Fur);
    }

    void setChannelColor(f32* pOut, u8 intensity) {
        pOut[0] = pOut[1] = pOut[2] = intensity / 255.0f;
        pOut[3] = 1.0f;
    }
}  // namespace

FurDrawer::FurDrawer(u32 numLayers, const ModelTexture* pBody)
    : mBodyTexture(new GameTexture(*pBody)), mFurTexture(), mNumLayers(numLayers), mLength(), mShells(new f32[numLayers]), mBrightness(),
      mAlpha(), mColorBlend(), mFurUVScale(1.0f), mBodyUVScale(1.0f), mColor() {
    for (u32 layer = 0; layer < numLayers; layer++) {
        mShells[layer] = 0.0f;
    }
}

f32 FurDrawer::CLayerParam::calcValue(s32 layer, s32 numLayers) const {
    f32 t = pow(f32(layer + 1) / numLayers, mCurve);
    return mRoot + t * (mTip - mRoot);
}

void FurDrawer::setupMaterial(const DynamicFurParam& rParam) const {
    FurState& rLocal = drawerState();
    const FurLightParam& rLight = *rParam.mLightParam;
    const bool useSpecular = rLight.mSpecularLightMask != 0;

    rLocal.mMaterial.init(NEBULA_SHADER_FUR, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_LEQUAL, false, NEBULA_CULL_BACK);
    rLocal.mMaterial.mState.color_write = 1;
    rLocal.mMaterial.mState.alpha_write = 0;

    setChannelColor(rLocal.mMaterial.constants + 0, rLight.mMatIntensity);
    setChannelColor(rLocal.mMaterial.constants + 4, rLight.mAmbIntensity);
    setChannelColor(rLocal.mMaterial.constants + 8, rLight.mSpecularMatIntensity);
    setChannelColor(rLocal.mMaterial.constants + 12, rLight.mSpecularAmbIntensity);
    // Light masks, then the ambient and material sources per channel (a set bit takes the vertex colour).
    rLocal.mMaterial.constants[24] = static_cast< f32 >(rLight.mLightMask);
    rLocal.mMaterial.constants[25] = static_cast< f32 >(rLight.mSpecularLightMask);
    rLocal.mMaterial.constants[26] = static_cast< f32 >(rLight.mColorSource & (useSpecular ? 0xF : 0x3));
    rLocal.mMaterial.constants[27] = useSpecular ? 1.0f : 0.0f;

    // The fog: start, end, near, far; colour; type.
    const FogInfo& rFog = rParam.mFogCtrl->mFogInfo;
    f32* pFog = rLocal.mMaterial.constants + 28;
    pFog[0] = rFog.mStartZ;
    pFog[1] = rFog.mEndZ;
    pFog[2] = rFog.mNearZ;
    pFog[3] = rFog.mFarZ;
    pFog[4] = rFog.mColor.r / 255.0f;
    pFog[5] = rFog.mColor.g / 255.0f;
    pFog[6] = rFog.mColor.b / 255.0f;
    pFog[7] = rFog.mType;

    Mtx bodyMtx;
    Mtx furMtx;
    NebulaMtxScale(bodyMtx, mBodyUVScale, mBodyUVScale, 1.0f);
    NebulaMtxScale(furMtx, mFurUVScale, mFurUVScale, 1.0f);
    rLocal.mMaterial.setMatrix(9, 0, bodyMtx);
    rLocal.mMaterial.setMatrix(9, 1, furMtx);
    rLocal.mMaterial.constants[61] = cAlphaReference;

    rLocal.mMaterial.setTexture(0, mBodyTexture);
    rLocal.mMaterial.setTexture(1, mFurTexture);
}

void FurDrawer::setupLayerMaterial(s32 layer) const {
    FurState& rLocal = drawerState();
    const f32 brightness = mBrightness.calcValue(layer, mNumLayers);
    const f32 alpha = mAlpha.calcValue(mNumLayers - layer - 1, mNumLayers);
    const f32 baseAlpha = mColorBlend.calcValue(mNumLayers - layer - 1, mNumLayers);
    // The shell's brightness, alpha and base alpha as the parameters give them (0-255 to 0-1), not cut to bytes.
    rLocal.mMaterial.constants[16] = brightness / 255.0f;
    rLocal.mMaterial.constants[17] = alpha / 255.0f;
    rLocal.mMaterial.constants[18] = baseAlpha / 255.0f;
    rLocal.mMaterial.constants[19] = 1.0f;
    rLocal.mMaterial.setColor(20, mColor.r, mColor.g, mColor.b, 255);
    rLocal.mMaterial.constants[60] = mShells[layer];
}

const SiteMaterial& FurDrawer::material() const {
    FurState& rLocal = drawerState();
    return rLocal.mMaterial;
}

void FurDrawer::createFurMap(const FurParam& rParam) {
    // The strand field (Game/Util/FurMap.hpp): 256 x 256 with every level, the console's strands round and smooth.
    const u32 width = FurMap::cSize;
    const u32 height = FurMap::cSize;
    if (mFurTexture == nullptr) {
        u32 size = RenderTexture::linearSize(NEBULA_TEXTURE_LINEAR_LA8, width, height, FurMap::cLevels);
        ResTIMG* pImage = reinterpret_cast< ResTIMG* >(new u8[size + sizeof(ResTIMG)]);
        pImage->mFormat = NEBULA_TEXTURE_LINEAR_LA8;
        pImage->mWidth = width;
        pImage->mHeight = height;
        pImage->mWrapS = NEBULA_WRAP_REPEAT;
        pImage->mWrapT = NEBULA_WRAP_REPEAT;
        pImage->mImage = nullptr;
        pImage->mMipmap = true;
        pImage->mMaxAnisotropy = 0;
        pImage->mMinType = NEBULA_FILTER_LINEAR_BETWEEN_LEVELS;
        pImage->mMagType = NEBULA_FILTER_LINEAR;
        pImage->mMinLod = 0;
        pImage->mMaxLod = static_cast< f32 >(FurMap::cLevels - 1);
        pImage->mImageNum = FurMap::cLevels;
        pImage->mLodBias = 0;
        pImage->mImageDataOffset = sizeof(ResTIMG);
        mFurTexture = new GameTexture(pImage);
    }

    u8* pTexels = mFurTexture->image();
    FurMap::make(rParam, cFurMapSeed, pTexels);
    RenderTexture::linear(pTexels, NEBULA_TEXTURE_LINEAR_LA8, width, height, FurMap::cLevels);
}
