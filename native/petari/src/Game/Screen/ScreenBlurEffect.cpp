#include "Game/Screen/ScreenBlurEffect.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/Screen/ImageEffectResource.hpp"
#include "Game/Screen/ImageEffectSystemHolder.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include <nebula_game_api.h>

namespace {
    // runtime/src/render/materials/screen_blur.hlsl: the blurred picture (texture 0) at the effect's alpha where the
    // depth (texture 1, full precision in the host's encoding) lies beyond the game's 240 of 255: the console's 8-bit
    // capture rounded above 240 from a depth of 240.5 / 255, the host's depth of 1 less that (reversed) and below;
    // depth tested, not written; blended by its alpha.
    SiteMaterial blurMaterial(GameTexture* pPicture, GameTexture* pDepth, f32 alpha) {
        SiteMaterial material;
        material.init(NEBULA_SHADER_SCREEN_BLUR, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_LEQUAL, false,
                           NEBULA_CULL_NONE);
        material.constants[0] = alpha < 1.0f ? alpha : 1.0f;
        material.constants[1] = 1.0f - 240.5f / 255.0f;
        material.setTexture(0, pPicture);
        material.setTexture(1, pDepth);
        
        return material;
    }
}  // namespace
#include <nebula_geometry.hpp>
#include "Game/Render/GameTexture.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"

namespace {
    const f32 sScale = 10000.0f;
};  // namespace

ScreenBlurEffect::ScreenBlurEffect(const char* pName)
    : ImageEffectBase(pName), mFullTexture(), mScale(::sScale), mSkipDraw(true), mIntensity(1.0f), mHasCapture(true) {
    lumacore::setClass(this, lumacore::kClassId< ScreenBlurEffect >);
    MR::connectToSceneImageEffect(this);
    MR::createImageEffectSystemHolder();
    MR::getImageEffectResource()->createBlurTexture();

    mFullTexture = MR::getImageEffectResource()->mFullTexture;
    mFrameDepthKey = ImageEffectLocalUtil::createFrameKey();
}

void ScreenBlurEffect::calcAnimSub() {
    mSkipDraw = false;
}

void ScreenBlurEffect::notifyTurnOn() {
    mSkipDraw = true;
}

void ScreenBlurEffect::draw() const {
    if (!isSomething()) {
        return;
    }
    // The enhanced and traced pictures trail their own far light (ScreenLens.hpp): no copy of the frame or its depth.
    // They leave no capture, so a return to the original look draws from its next one (from the start it draws as the
    // console did).
    if (!ScreenLens::screenBlurCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        if (!mSkipDraw) {
            ScreenLens::trail(ScreenLens::record(), getFadeLevel() * (220.0f / 255.0f) * mIntensity, MR::getRenderNearZ(), MR::getFarZ());
        }
        mHasCapture = false;
        return;
    }
    if (mHasCapture) {
        drawBlur();
    }
    captureBlur();
    mHasCapture = true;
}

void ScreenBlurEffect::drawBlur() const {
    if (mSkipDraw) {
        return;
    }

    Proj3f projectionMtx;
    projectionMtx.makePerspective(MR::getRenderFovy(), MR::getAspect(), MR::getRenderNearZ(), MR::getFarZ());
    Frame::View view = Frame::view();
    view.perspective(projectionMtx, MR::getRenderNearZ(), MR::getFarZ(), MR::getRenderFovy());
    Frame::useView(view);

    const SiteMaterial material = blurMaterial(mFullTexture, mFrameDepthKey, getFadeLevel() * (220.0f / 255.0f) * mIntensity);
    TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);

    f32 y = MR::tanDegree(MR::getRenderFovy() * 0.5f) * mScale;
    f32 x = MR::getAspect() * y;

    // The kept square (R4.6, kind 2) over the view at the blur's distance, its t from the top.
    Mtx place;
    ScreenQuads::place(place, nullptr, -x, y, x, -y, -mScale);
    ScreenQuads::drawPT(site, place);
}

void ScreenBlurEffect::captureBlur() const {
    mFullTexture->copyFrame();
    Frame::copyDepth(mFrameDepthKey->image());
    MR::loadProjectionMtx();
    MR::loadViewMtx();
}
