#include "Game/System/LumaDisplay.hpp"
#include "Game/Screen/FullScreenBlur.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"

namespace {
    // The frame whose blur the blur texture holds.
    u32 sBlurFrame;
    u32 sDisplayBlurFrame[3];  // svc.display: the same for each display's own

    // A layer over the picture (runtime/src/render/materials/tex_const_alpha.hlsl): a texture at a constant alpha, blended by
    // it over the 2D view (TDDraw's draw mode 1, blend 1). `viewMode` 2 sets that view, 0 none.
    void layerMaterial(SiteMaterial* pMaterial, u8 viewMode) {
        TDDraw::setupNative(pMaterial, 1, 1, viewMode);
        pMaterial->setShader(NEBULA_SHADER_TEX_CONST_ALPHA);
    }

    // The shrunk screen takes the place of what its target held (draw mode 1, blend 0), whatever alpha the screen has.
    void shrinkMaterial(SiteMaterial* pMaterial, u8 viewMode) {
        TDDraw::setupNative(pMaterial, 1, 0, viewMode);
    }

    void drawLayer(TypedDraw& rSite, SiteMaterial& rMaterial, const GameTexture* pTexture, u8 alpha, f32 grow, f32 screenWidth) {
        rMaterial.setColor(0, 0, 0, 0, alpha);
        rMaterial.setTexture(0, pTexture);
        rSite.setMaterial(rMaterial);  // the site draws with the constants and textures it took, not with the material's own
        const MR::FullScreenBlurLayer layer = MR::fullScreenBlurLayer(grow, screenWidth);
        TDDraw::drawTexture(rSite, Vec2f(layer.mX, layer.mY), pTexture, Vec2f(layer.mWidth, layer.mHeight));
    }
};  // namespace

namespace MR {
    void prepareFullScreenBlur() {
        // Registered while the scene loads, so both are made before a blur starts: at a draw in play they were left out of
        // the first blur's pictures until a worker had made them.
        SiteMaterial layer;
        layerMaterial(&layer, 0);
        Frame::shapePipeline(layer.mShader, layer.mState.word());
        SiteMaterial shrink;
        shrinkMaterial(&shrink, 0);
        Frame::shapePipeline(shrink.mShader, shrink.mState.word());
    }

    void drawFullScreenBlur(f32 param1) {
        drawFullScreenBlur(param1, param1, (s32)(param1 / 30.0f), (s32)((param1 / 30.0f) / 2.0f));
    }

    void drawFullScreenBlur(f32 param1, f32 param2, u8 param3, u8 param4) {
        // A picture that takes the screen effects' record sweeps its own light toward the middle (ScreenLens.hpp): no copy of
        // the screen, no blur texture kept from frame to frame. No look's picture takes it now (RenderCore::picture_takes),
        // so the layers below are the blur of every look.
        if (!ScreenLens::fullScreenBlurCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
            ScreenLens::sweep(ScreenLens::record(), param1, param2, param3, param4, NebulaFrameClock::cLayoutWidth);
            return;
        }

        f32 screenWidth = MR::getScreenWidth();

        const GameTexture& texture = MR::getScreenTexture();
        GameTexture* pBlur = MR::getFullScreenBlurTexture();

        // The two layers: the screen and last frame's blur, each at its constant alpha and grown by its amount on every
        // screen alike (fullScreenBlurLayer). A blur's first frame has none before it: the texture still holds the end of
        // an earlier blur, another place's picture, or nothing, and the screen stands for it.
        const u32 frame = Frame::number();
        // svc.display: each display's blur texture is its own (the renderer keeps a picture of its own for it), and so
        // is the frame its blur last had.
        const s32 display = luma::display::current();
        u32& rBlurFrame = display < 0 ? sBlurFrame : sDisplayBlurFrame[display];
        const GameTexture* const pBefore = frame - rBlurFrame <= (display < 0 ? 1u : 2u) ? pBlur : &texture;
        rBlurFrame = frame;
        SiteMaterial layer;
        layerMaterial(&layer, 2);
        TypedDraw site = TDDraw::site(layer, 2);
        drawLayer(site, layer, &texture, param3, param1, screenWidth);
        drawLayer(site, layer, pBefore, param4, param2, screenWidth);

        // The next frame's blur: the screen shrunk into the blur texture, a pass into its own target.
        Frame::targetBegin(pBlur->image(), pBlur->shareAcross(), pBlur->shareDown(), 0);
        SiteMaterial shrink;
        shrinkMaterial(&shrink, 2);
        shrink.setTexture(0, &texture);
        TypedDraw site2 = TDDraw::site(shrink, 2);
        TDDraw::drawTexture(site2, Vec2f(0.0f, 0.0f), &texture, Vec2f(screenWidth, static_cast< f32 >(MR::getScreenHeight())));
        Frame::targetEnd(pBlur->image(), NEBULA_TARGET_RGB);
        MR::loadProjectionMtx();
        MR::loadViewMtx();
    }
};  // namespace MR
