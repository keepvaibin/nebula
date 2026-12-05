#include "Game/Screen/BloomEffect.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/Screen/ImageEffectSystemHolder.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include <NebulaGpuTypes.h>
#include <nebula_game_api.h>
#include <cstring>
#include "Game/System/NebulaHost.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const u32 sL1RoundPoints = 6;
    const u32 sL2RoundPoints = 12;

    // Whether the renderer's bloom is there (NEBULA_OPTION_BLOOM): decided at the frame's first pass, so a change in
    // between never draws a bloom over a scene that was not kept.
    u32 sBloomRoute;

};  // namespace

BloomEffect::BloomEffect(const char* pName) : ImageEffectBase(pName), mBloomIntensity(255.0f), mIntensity1(1.0f / ::sL1RoundPoints), mIntensity2(1.0f / ::sL2RoundPoints), mThreshold(128.0f) {
    lumacore::setClass(this, lumacore::kClassId< BloomEffect >);
    MR::connectToSceneNormalBloom(this);
    MR::createImageEffectSystemHolder();
}

void BloomEffect::preDraw() const {
    if (!isSomething()) {
        return;
    }

    sBloomRoute = NebulaHost::option(NEBULA_OPTION_BLOOM);
    if (sBloomRoute == 0) {
        return;
    }
    // The hold leaves the frame black under the bloom's objects (nebula_frame_list.h); with none drawn, the renderer
    // draws no bloom at all (render/core/frame_plan.h, empty_bloom).
    Frame::bloom(NEBULA_PASS_BLOOM_HOLD, nullptr, 0, 1.0f);

    MR::loadViewMtx();
    MR::loadProjectionMtx();
}

void BloomEffect::postDraw() const {
    if (!isSomething() || sBloomRoute == 0) {
        return;
    }

    // Drawn by the renderer at the frame's own size: the threshold, both blurs' tap weights, the intensity and the
    // rings' horizontal radius per unit, as floats (a fade moves smoothly).
    const f32 values[4] = {mThreshold, mIntensity1, mIntensity2, mBloomIntensity / 255.0f * getFadeLevel()};
    Frame::bloom(NEBULA_PASS_BLOOM_NORMAL, values, 0, 1.0f / MR::getAspect());
    initDraw();
}

u8 BloomEffect::getIntensity1Default() const {
    return 42;
}

u8 BloomEffect::getIntensity2Default() const {
    return 21;
}

bool BloomEffect::isForEachModel() const {
    return true;
}

void BloomEffect::initDraw() const {
    MR::resetDrawState();

    Mtx44 projectionMtx;
    NebulaMtxOrtho(projectionMtx, 0.0f, MR::getScreenHeight(), 0.0f, MR::getScreenWidth(), -10000.0f, 10000.0f);
    MR::useOrthographic(projectionMtx);

    MR::loadViewMtxFor2DModel();
}
