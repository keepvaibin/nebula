#include "Game/Render/SnowField.hpp"

#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/NebulaHost.hpp"

namespace SnowFields {
    void Field::init() {
        // Filtered where the layers read them: the height's two channels sum to the height, a sum a filter keeps
        // (snow_core.hlsli snow_pack); the passes read them texel by texel.
        for (u32 i = 0; i < 2; i++) {
            mTargets[i] = GameTexture::createPixelTarget(cSide, cSide);
            mTargets[i]->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        }
    }

    void Field::press(const GameTexture* pCoarse) const {
        if (mTargets[0] == nullptr || mTargets[1] == nullptr || pCoarse == nullptr) {
            return;
        }
        // Each pass a quad over the whole target, a pixel a texel (runtime/src/render/materials/snow_field.hlsl).
        const Frame::View before = Frame::view();
        Mtx44 projection;
        NebulaMtxOrtho(projection, 0.0f, static_cast< f32 >(cSide), 0.0f, static_cast< f32 >(cSide), 0.0f, 1.0f);
        Frame::View whole = Frame::View::whole();
        whole.orthographic(projection);
        // The field went with the graphics device: it starts from the floor's again, which holds every dig.
        if (const u8 device = static_cast< u8 >(NebulaHost::option(NEBULA_OPTION_DEVICES_REMADE)); device != mWaiting.mDevice) {
            mWaiting.mDevice = device;
            mWaiting.mStarted = false;
        }
        const u32 passes = mWaiting.passes();
        for (u32 pass = 0; pass < passes; pass++) {
            const bool starts = pass == 0 && !mWaiting.mStarted;
            const GameTexture* pLast = mTargets[mWaiting.mCurrent];
            const GameTexture* pNext = mTargets[mWaiting.mCurrent ^ 1u];
            Frame::targetBeginPixels(pNext->image(), cSide, cSide, 0x00000000u);
            Frame::useView(whole);
            SiteMaterial material;
            material.init(NEBULA_SHADER_SNOW_FIELD, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
            material.takeState(PassStates::use(NEBULA_FACTOR_ONE, NEBULA_FACTOR_ZERO, 0, NEBULA_COMPARE_ALWAYS, 0, NEBULA_CULL_NONE, 1, 1));
            // A field that starts reads no last one: the floor's own in its place (never sampled, as params.x says).
            material.setTexture(0, starts ? pCoarse : pLast);
            material.setTexture(1, pCoarse);
            f32 constants[4 + 8 * cStampsAPass];
            passConstants(constants, mWaiting, pass);
            for (u32 i = 0; i < 4 + 8 * cStampsAPass; i++) {
                material.constants[i] = constants[i];
            }
            TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);
            VertexPT* pVertex = site.vertices< VertexPT >(NEBULA_PRIMITIVE_QUADS, 4);
            const f32 side = static_cast< f32 >(cSide);
            *pVertex++ = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
            *pVertex++ = {side, 0.0f, 0.0f, 1.0f, 0.0f};
            *pVertex++ = {side, side, 0.0f, 1.0f, 1.0f};
            *pVertex++ = {0.0f, side, 0.0f, 0.0f, 1.0f};
            Frame::targetEnd(pNext->image(), NEBULA_TARGET_RGBA);
            mWaiting.mCurrent ^= 1u;
            mWaiting.mStarted = true;
        }
        mWaiting.mCount = 0;
        Frame::useView(before);
    }
}  // namespace SnowFields
