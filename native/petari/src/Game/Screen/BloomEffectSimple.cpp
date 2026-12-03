#include "Game/Screen/BloomEffectSimple.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/Screen/ImageEffectSystemHolder.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include <nebula_game_api.h>
#include "Game/System/NebulaHost.hpp"
#include "Game/System/LumaCore.hpp"

BloomEffectSimple::BloomEffectSimple()
    : ImageEffectBase("簡易ブルーム"), mMaskFilter(), mThreshold(205), mIntensity(0.3f) {
    lumacore::setClass(this, lumacore::kClassId< BloomEffectSimple >);
    MR::connectToSceneImageEffect(this);
    MR::createImageEffectSystemHolder();
}

void BloomEffectSimple::draw() const {
    if (!isSomething() || NebulaHost::option(NEBULA_OPTION_BLOOM) == 0) {
        return;
    }

    // Drawn by the renderer at the frame's own size: the threshold, the channel, the ring's tap weight, the intensity
    // and the ring's vertical radius per unit: the frame's aspect over 4:3 (the one the camera uses), so the ring
    // keeps its shape on every screen (1.333 at 16:9).
    const f32 values[4] = {static_cast< f32 >(mThreshold), 1.0f / 8.0f, 0.0f, mIntensity * getFadeLevel()};
    Frame::bloom(NEBULA_PASS_BLOOM_SIMPLE, values, static_cast< u32 >(mMaskFilter & 0xFF), MR::getScreenAspect() * 0.75f);
    MR::resetDrawState();
    ImageEffectLocalUtil::setupDrawTexture();
}
