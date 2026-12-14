#include "Game/Screen/NebulaPadBattery.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Screen/HudFrame.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"

namespace NebulaPadBattery {
    void draw() {
        const PlayOptions& rOptions = PlayOptionsOf::now();
        if (rOptions.mBattery < 0) {
            return;
        }
        const f32 width = MR::getScreenWidth();
        const f32 height = static_cast< f32 >(MR::getScreenHeight());
        Piece pieces[cMostPieces];
        const u32 count = NebulaPadBattery::pieces(pieces, rOptions.mBattery, rOptions.mCharging, width * 0.5f,
                                                   (rOptions.mSafeTop + rOptions.mHudMargin) * height + 8.0f, rOptions.mHudScale);
        MR::setupScreen2D();
        SiteMaterial material;
        material.init(NEBULA_SHADER_VERTEX_COLOR, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        material.constants[0] = 0.0f;
        for (u32 i = 0; i < count; i++) {
            const Piece& rPiece = pieces[i];
            TypedDraw site = TypedDraw::eyeSpace(material, ::cIdentityMtx);
            const Vec3f corners[4] = {Vec3f(rPiece.mLeft, rPiece.mTop, 0.0f), Vec3f(rPiece.mRight, rPiece.mTop, 0.0f),
                                      Vec3f(rPiece.mRight, rPiece.mBottom, 0.0f), Vec3f(rPiece.mLeft, rPiece.mBottom, 0.0f)};
            TDDraw::drawQuad(site, corners, 0.0f, 0.0f, 1.0f, 1.0f, rPiece.mColor);
        }
    }
}  // namespace NebulaPadBattery
