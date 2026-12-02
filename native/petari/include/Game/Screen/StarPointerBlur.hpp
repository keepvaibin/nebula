#pragma once

#include "Game/Render/TypedDraw.hpp"
#include "Game/NameObj/NameObj.hpp"
#include "Game/Util/Color.hpp"
#include <nebula_geometry.hpp>

class GameTexture;

class StarPointerBlur : public NameObj {
public:
    class BlurPoint {
    public:
        BlurPoint();

        Vec2f mPos;
        Vec2f mDir;
        bool mIsHidden;
    };

    StarPointerBlur(GameTexture* pTexture);

    virtual ~StarPointerBlur() override;

    virtual void movement() override;
    virtual void draw() const override;

    void show();
    void hide();
    void hideAll();
    void updatePoint(const Vec2f&, bool, Vec2f*);
    u16 findDrawPointRange(u16*, u16*) const;
    void draw2(TypedDraw& rDraw) const;
    SiteMaterial loadMaterial() const;

    void setPortAndColor(s32 padChannel, const NebulaColor8* pMainColor, const NebulaColor8* /*pSubColor*/) {
        mPadChannel = padChannel;
        mMainColor = pMainColor;
    }

    GameTexture* mTexture;
    s32 mPadChannel;
    const NebulaColor8* mMainColor;
    BlurPoint* mBlurPoints;
    f32* mBlurThicks;
    f32* mBlurTexCoords;
    s32 mNumHiddenPoints;
    // The trail's runs (R4.6, kind 3): written whole at each draw, handed to the renderer when they changed.
    mutable SiteStateMesh< VertexPT > mTrail;
};
