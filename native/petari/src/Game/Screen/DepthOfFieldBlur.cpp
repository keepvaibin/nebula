#include "Game/Render/FrameList.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Screen/DepthOfFieldBlur.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/Screen/ImageEffectResource.hpp"
#include "Game/Screen/ImageEffectSystemHolder.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include <nebula_game_api.h>
#include <cstring>
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"

extern "C" const NebulaHostServices* nebula_host(void);

namespace {
    // The final pass (runtime/src/render/materials/dof_final.hlsl): the blurred picture (texture 0) over the frame,
    // weighed by the frame's depth (texture 1: full precision, the host's encoding) between the two distances, times
    // `alpha`; blended by that, no depth or culling.
    //
    // The distances are the area's, in the disc's byte units, turned here into the host's depth once. The console read
    // the depth to 8 bits, b = depth * 255, and looked up a ramp at b - 128 whose blur rose from none at near / 2 to all
    // at far / 2 (far below near turns it round, the two equal make it a step): a weight of
    // (depth * 255 - 128 - near / 2) / ((far - near) / 2), held to 0-1. The host's depth is 1 less the game's.
    SiteMaterial finalMaterial(GameTexture* pBlur, GameTexture* pDepth, f32 alpha, s32 nearDist, s32 farDist) {
        SiteMaterial material;
        material.init(NEBULA_SHADER_DOF_FINAL, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_ALWAYS, false,
                           NEBULA_CULL_NONE);
        const f32 start = (128.0f + nearDist * 0.5f) / 255.0f;
        material.constants[0] = alpha;
        material.constants[1] = 1.0f - start;
        material.constants[2] = farDist != nearDist ? -510.0f / static_cast< f32 >(farDist - nearDist) : 0.0f;
        material.setTexture(0, pBlur);
        material.setTexture(1, pDepth);
        return material;
    }

    // An area's distance (a mod's too): held to a byte, not wrapped; `fallback` when it gives none.
    s32 distanceOf(s32 dist, s32 fallback) {
        return dist < 0 ? fallback : (dist > 255 ? 255 : dist);
    }
};  // namespace

DepthOfFieldBlur::DepthOfFieldBlur(const char* pName)
    : ImageEffectBase(pName), mFrameKey(), mFrameDepthKey(), mQuarterTexture(), mIntensity(1.0f), mBlurMaxDist(248), mBlurMinDist(242) {
    lumacore::setClass(this, lumacore::kClassId< DepthOfFieldBlur >);
    MR::connectToSceneImageEffect(this);
    MR::createImageEffectSystemHolder();
    MR::getImageEffectResource()->createDOFTexture();
    mFrameKey = ImageEffectLocalUtil::createFrameKey();
    mFrameDepthKey = ImageEffectLocalUtil::createFrameKey();
    mQuarterTexture = MR::getImageEffectResource()->mQuarterTexture;
    mQuarter = GameTexture::createTarget(mQuarterTexture->shareAcross(), mQuarterTexture->shareDown());
    mQuarter->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
    mBlurScratch = GameTexture::createTarget(mQuarterTexture->shareAcross(), mQuarterTexture->shareDown());
    mBlurScratch->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
}

void DepthOfFieldBlur::draw() const {
    if (!isSomething()) {
        return;
    }
    // The enhanced and traced pictures focus their own light by the depth (ScreenLens.hpp): no copy of the frame.
    if (!ScreenLens::depthOfFieldCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        ScreenLens::focus(ScreenLens::record(), mIntensity * getFadeLevel(), distanceOf(mBlurMinDist, 242), distanceOf(mBlurMaxDist, 248), MR::getRenderNearZ(),
                          MR::getFarZ());
        return;
    }

    ImageEffectLocalUtil::setupDrawTexture();
    createBlurTexture();
    Frame::copyDepth(mFrameDepthKey->image());
    drawFinal();
    MR::loadProjectionMtx();
    MR::loadViewMtx();
}

void DepthOfFieldBlur::createBlurTexture() const {
    Frame::targetBeginOverFrame(mQuarter->image(), mQuarter->shareAcross(), mQuarter->shareDown(), 0, mFrameKey->image(), NEBULA_TARGET_RGB,
                                    nullptr);
    const NebulaColor8 none = {0, 0, 0, 0};
    ImageEffectLocalUtil::setMode(ImageEffectLocalUtil::Mode_QuarterBox, none);
    ImageEffectLocalUtil::drawTexture(mFrameKey, 255, ImageEffectLocalUtil::TexDrawType_0);
    ImageEffectLocalUtil::setupDrawTexture();
    Frame::targetEnd(mQuarter->image(), NEBULA_TARGET_RGB);
    ImageEffectLocalUtil::blurTexture(mQuarter, mBlurScratch, mQuarterTexture, mIntensity * getFadeLevel() * 0.005f, NEBULA_TARGET_RGB);
}

void DepthOfFieldBlur::drawFinal() const {
    ImageEffectLocalUtil::drawQuad(finalMaterial(mQuarterTexture, mFrameDepthKey, mIntensity * getFadeLevel(),
                                                 distanceOf(mBlurMinDist, 242), distanceOf(mBlurMaxDist, 248)));
    ImageEffectLocalUtil::setupDrawTexture();
}
