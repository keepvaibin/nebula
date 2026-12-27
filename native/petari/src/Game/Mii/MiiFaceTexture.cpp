// A Mii's face texture (eyes, eyebrows, mouth, mustache, mole: textured quads into a target pass, through
// runtime/src/render/materials/mii_texture.hlsl) and its icon (the head drawn into a target pass).
#include "Game/Mii/MiiFaceLevels.hpp"
#include "Game/Mii/MiiHead.hpp"
#include "Game/Mii/MiiParts.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include <ModelFileNumbers.h>

namespace {
    Frame::LightRecord sIconLight;  // the icon's light, in the face camera's eye

    // The icon's camera: 600 units in front of the head, level with its middle.
    void iconView(Mtx view) {
        Point3d camera = {0.0f, 34.5f, 600.0f};
        Point3d target = {0.0f, 34.5f, 0.0f};
        Vec up = {0.0f, 1.0f, 0.0f};
        NebulaMtxLookAt(view, &camera, &up, &target);
    }
}  // namespace

namespace {
    // The layout's units: a 64-unit face, its parts' sizes and offsets in those units.
    const f32 cScaleX = 0.88961464f;
    const f32 cScaleY = 0.9276675f;
    const f32 cStepY = 1.16f * cScaleY;

    f32 unit(f32 x) {
        return x / 64.0f;
    }

    f32 dimension(u32 scale) {
        return 1.0f + 0.4f * static_cast< f32 >(scale);
    }

    f32 angle(u32 rotate) {
        return (360.0f / 32.0f) * static_cast< f32 >(rotate % 32);
    }

    // Each eye and eyebrow type's own tilt, added to the Mii's.
    const u8 cEyeTilt[50] = {29, 28, 28, 28, 29, 28, 28, 28, 29, 28, 28, 28, 28, 29, 29, 28, 28, 28, 29, 29, 28, 29, 28, 29, 29,
                             28, 29, 28, 28, 29, 28, 28, 28, 29, 29, 29, 28, 28, 29, 29, 29, 28, 28, 29, 29, 29, 29, 29, 28, 28};
    const u8 cEyebrowTilt[24] = {26, 26, 27, 25, 26, 25, 26, 25, 28, 25, 26, 24, 27, 27, 26, 26, 25, 25, 26, 26, 27, 26, 25, 27};

    const NebulaColor8 cMoleColor = {18, 15, 15, 255};
    const NebulaColor8 cEyeColors[6] = {{0, 0, 0, 255},     {124, 128, 128, 255}, {112, 80, 64, 255},
                                        {112, 110, 64, 255}, {88, 104, 184, 255},  {72, 128, 104, 255}};
    const NebulaColor8 cHairColors[8] = {{30, 26, 24, 255},   {56, 32, 21, 255}, {85, 38, 23, 255},  {112, 64, 36, 255},
                                         {114, 114, 120, 255}, {73, 54, 26, 255}, {122, 89, 40, 255}, {193, 159, 100, 255}};
    const NebulaColor8 cLipColors[3] = {{190, 78, 38, 255}, {216, 48, 40, 255}, {207, 68, 71, 255}};
    const NebulaColor8 cLipEdges[3] = {{113, 42, 4, 255}, {120, 21, 16, 255}, {126, 37, 40, 255}};

    // The texture shader's forms: a solid colour, a mouth (lips and edge), an eye (white and iris).
    enum { TextureFormSolid = 0, TextureFormMouth = 1, TextureFormEye = 2 };

    // Where a quad hangs from its point: its middle, its right edge, its left edge.
    enum Origin { OriginCenter, OriginRight, OriginLeft };

    struct Quad {
        f32 x, y, width, height, angle;
        Origin origin;
        const GameTexture* pTexture;
    };

    struct FaceLayout {
        Quad mustacheR, mustacheL, mouth, eyebrowR, eyebrowL, eyeR, eyeL, mole;
    };

    u32 clampedTilt(s32 value, s32 most) {
        return static_cast< u32 >(value < 0 ? 0 : value > most ? most : value);
    }

    FaceLayout layout(const Mii::Character& m, const Mii::Parts& rParts, u32 size) {
        const f32 eyeX = cScaleX * m.eye_x;
        const f32 eyeY = 18.451525f + cStepY * m.eye_y;
        const f32 eyeW = unit(342) * dimension(m.eye_scale);
        const f32 eyeH = unit(288) * dimension(m.eye_scale);
        const f32 eyeA = angle(m.eye_rotate + cEyeTilt[m.eye_type]);

        const f32 eyebrowX = cScaleX * m.eyebrow_x;
        const f32 eyebrowY = 16.549807f + cStepY * m.eyebrow_y;
        const f32 eyebrowW = unit(324) * dimension(m.eyebrow_scale);
        const f32 eyebrowH = unit(288) * dimension(m.eyebrow_scale);
        const f32 eyebrowA = angle(m.eyebrow_rotate + cEyebrowTilt[m.eyebrow_type]);

        const f32 mouthY = 29.25885f + cStepY * m.mouth_y;
        const f32 mouthW = unit(396) * dimension(m.mouth_scale);
        const f32 mouthH = unit(288) * dimension(m.mouth_scale);

        const f32 mustacheY = 31.763554f + cStepY * m.beard_y;
        const f32 mustacheW = unit(288) * dimension(m.beard_scale);
        const f32 mustacheH = unit(576) * dimension(m.beard_scale);

        const f32 moleX = 17.766165f + 2.0f * cScaleX * m.mole_x;
        const f32 moleY = 17.95986f + cStepY * m.mole_y;
        const f32 moleSize = dimension(m.mole_scale);

        const f32 r = unit(static_cast< f32 >(size));
        const GameTexture* pEye = rParts.texture(Mii::TextureEye, m.eye_type);
        const GameTexture* pEyebrow = rParts.texture(Mii::TextureEyebrow, m.eyebrow_type);
        const GameTexture* pMouth = rParts.texture(Mii::TextureMouth, m.mouth_type);
        const GameTexture* pMustache = rParts.texture(Mii::TextureMustache, m.mustache);
        const GameTexture* pMole = rParts.texture(Mii::TextureMole, m.mole_type);

        FaceLayout f;
        f.eyeR = {r * (32.0f - eyeX), r * eyeY, r * eyeW, r * eyeH, eyeA, OriginRight, pEye};
        f.eyeL = {r * (32.0f + eyeX), r * eyeY, r * eyeW, r * eyeH, 360.0f - eyeA, OriginLeft, pEye};
        f.eyebrowR = {r * (32.0f - eyebrowX), r * eyebrowY, r * eyebrowW, r * eyebrowH, eyebrowA, OriginRight, pEyebrow};
        f.eyebrowL = {r * (32.0f + eyebrowX), r * eyebrowY, r * eyebrowW, r * eyebrowH, 360.0f - eyebrowA, OriginLeft, pEyebrow};
        f.mouth = {r * 32.0f, r * mouthY, r * mouthW, r * mouthH, 0.0f, OriginCenter, pMouth};
        f.mustacheR = {r * 32.0f, r * mustacheY, r * mustacheW, r * mustacheH, 0.0f, OriginRight, pMustache};
        f.mustacheL = {r * 32.0f, r * mustacheY, r * mustacheW, r * mustacheH, 0.0f, OriginLeft, pMustache};
        f.mole = {r * moleX, r * moleY, r * moleSize, r * moleSize, 0.0f, OriginCenter, pMole};
        return f;
    }

    struct Ink {
        u32 form;
        NebulaColor8 c0, c1;
    };

    void drawQuad(const Quad& rQuad, const Ink& rInk, const PassState& rPass) {
        if (rQuad.pTexture == nullptr) {
            return;
        }
        SiteMaterial material;
        material.init(NEBULA_SHADER_MII_TEXTURE, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        material.takeState(rPass);
        material.setColor(0, rInk.c0.r, rInk.c0.g, rInk.c0.b, rInk.c0.a);
        material.setColor(4, rInk.c1.r, rInk.c1.g, rInk.c1.b, rInk.c1.a);
        material.constants[8] = static_cast< f32 >(rInk.form);
        material.setTexture(0, rQuad.pTexture);

        Mtx rot;
        Mtx pos;
        NebulaMtxIdentity(pos);
        NebulaMtxScaleApply(pos, pos, rQuad.width, rQuad.height, 1.0f);
        NebulaMtxRotRad(rot, 'z', (3.141592653589793f / 180.0f) * rQuad.angle);
        NebulaMtxConcat(rot, pos, pos);
        NebulaMtxScaleApply(pos, pos, cScaleX, cScaleY, 1.0f);
        NebulaMtxTransApply(pos, pos, rQuad.x, rQuad.y, 0.0f);

        // The quad's left edge and its texture's side: a left part is the right one mirrored.
        const f32 left = rQuad.origin == OriginCenter ? -0.5f : rQuad.origin == OriginRight ? -1.0f : 0.0f;
        const f32 s0 = rQuad.origin == OriginLeft ? 0.0f : 1.0f;

        TypedDraw site = TypedDraw::eyeSpace(material, pos);
        // The kept black square (R4.6, kind 1) from the left edge, about the middle; a left part's s mirrored.
        Mtx place;
        ScreenQuads::place(place, nullptr, left, -0.5f, 1.0f + left, 0.5f);
        ScreenQuads::drawPCT(site, 0x000000FFu, s0 == 0.0f, place);
    }

    void drawFace(const Mii::Character& m, const FaceLayout& rFace, const PassState& rPass) {
        const NebulaColor8 mustache = cHairColors[m.beard_color & 7];
        const NebulaColor8 eyebrow = cHairColors[m.eyebrow_color & 7];
        const u32 lips = m.mouth_color < 3 ? m.mouth_color : 0;
        const NebulaColor8 eyeWhite = m.eye_type == 9 ? NebulaColor8{255, 130, 0, 255} : m.eye_type == 20 ? NebulaColor8{0, 255, 255, 255} : NebulaColor8{0, 0, 0, 255};
        const Ink mustacheInk = {TextureFormSolid, mustache, mustache};
        const Ink mouthInk = {TextureFormMouth, cLipColors[lips], cLipEdges[lips]};
        const Ink eyebrowInk = {TextureFormSolid, eyebrow, eyebrow};
        const Ink eyeInk = {TextureFormEye, eyeWhite, cEyeColors[m.eye_color < 6 ? m.eye_color : 0]};
        const Ink moleInk = {TextureFormSolid, cMoleColor, cMoleColor};

        drawQuad(rFace.mustacheR, mustacheInk, rPass);
        drawQuad(rFace.mustacheL, mustacheInk, rPass);
        drawQuad(rFace.mouth, mouthInk, rPass);
        drawQuad(rFace.eyebrowR, eyebrowInk, rPass);
        drawQuad(rFace.eyebrowL, eyebrowInk, rPass);
        drawQuad(rFace.eyeR, eyeInk, rPass);
        drawQuad(rFace.eyeL, eyeInk, rPass);
        drawQuad(rFace.mole, moleInk, rPass);
    }

    // The picture's alpha set to none, its colour kept: a fill over the whole layout writing alpha alone.
    void clearAlpha(u32 size) {
        SiteMaterial material;
        material.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        material.takeState(PassStates::use(NEBULA_FACTOR_ONE, NEBULA_FACTOR_ZERO, 0, NEBULA_COMPARE_ALWAYS, 0, NEBULA_CULL_NONE, 0, 1));
        material.setColor(0, 0, 0, 0, 0);
        TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);
        MR::fillScreenArea(site, Vec2f(0.0f, 0.0f), Vec2f(static_cast< f32 >(size), static_cast< f32 >(size)));
    }

    // Opens the target pass `pKey` of `width` by `height` pixels, empty, its layout `across` by `down` units.
    void beginLayout(const void* pKey, u32 width, u32 height, f32 across, f32 down) {
        Mtx44 proj;
        Frame::targetBeginPixels(pKey, width, height, 0x00000000u);
        NebulaMtxOrtho(proj, 0.0f, down, 0.0f, across, 0.0f, 1.0f);
        Frame::View layoutView = Frame::View::whole();
        layoutView.orthographic(proj);
        Frame::useView(layoutView);
    }

    const u32 cFormLevel = 3;  // mii_texture.hlsl params.x

    // The face drawn into `pFace` as its levels into the open target (mii_levels.hlsli).
    void drawLevels(const GameTexture* pFace, u32 side) {
        for (u32 n = 0; n < Mii::FaceLevels::count(side); n++) {
            const Mii::FaceLevels::Level level = Mii::FaceLevels::level(side, n);
            SiteMaterial material;
            material.init(NEBULA_SHADER_MII_TEXTURE, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
            material.takeState(PassStates::use(NEBULA_FACTOR_ONE, NEBULA_FACTOR_ZERO, 0, NEBULA_COMPARE_ALWAYS, 0, NEBULA_CULL_NONE, 1, 1));
            material.constants[8] = static_cast< f32 >(cFormLevel);
            material.constants[9] = static_cast< f32 >(n);
            material.constants[10] = static_cast< f32 >(level.x);
            material.constants[11] = static_cast< f32 >(level.y);
            material.setTexture(0, pFace);
            Mtx place;
            ScreenQuads::place(place, nullptr, static_cast< f32 >(level.x), static_cast< f32 >(level.y),
                               static_cast< f32 >(level.x + level.side), static_cast< f32 >(level.y + level.side));
            TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);
            ScreenQuads::drawPCT(site, 0xFFFFFFFFu, false, place);
        }
    }
}  // namespace

namespace Mii {
    Character faceOf(const Character& rMii, u32 face, const FaceChange& rChange) {
        Character m = rMii;
        // Other eyes and eyebrows keep the angle the face had: each type has a tilt of its own.
        const auto eyes = [&m](u8 type) {
            m.eye_rotate = static_cast< u8 >(clampedTilt(cEyeTilt[m.eye_type] - cEyeTilt[type] + m.eye_rotate, 7));
            m.eye_type = type;
        };
        const auto brows = [&m](u8 type) {
            m.eyebrow_rotate = static_cast< u8 >(clampedTilt(cEyebrowTilt[m.eyebrow_type] - cEyebrowTilt[type] + m.eyebrow_rotate, 11));
            m.eyebrow_type = type;
        };
        const auto tiltEyes = [&m](s32 by) { m.eye_rotate = static_cast< u8 >(clampedTilt(m.eye_rotate + by, 7)); };
        const auto tiltBrows = [&m](s32 by) { m.eyebrow_rotate = static_cast< u8 >(clampedTilt(m.eyebrow_rotate + by, 11)); };
        const auto moveBrows = [&m](s32 by) {
            const s32 y = m.eyebrow_y + by;
            m.eyebrow_y = static_cast< u8 >(y < 3 ? 3 : y > 18 ? 18 : y);
        };
        // The part numbers are those of the game's own parts (docs/modding/reference/services/mii.md).
        switch (face) {
        case ExpressionSmile:
            eyes(48);
            break;
        case ExpressionAnger:
            tiltBrows(2);
            tiltEyes(2);
            m.mouth_type = 10;
            break;
        case ExpressionSorrow:
            tiltBrows(-2);
            tiltEyes(-2);
            m.mouth_type = 12;
            break;
        case ExpressionSurprise:
            m.eyebrow_y = static_cast< u8 >(m.eyebrow_y - 2);
            eyes(49);
            break;
        case ExpressionBlink:
            eyes(26);
            break;
        case ExpressionOpenMouth:
            m.mouth_type = 24;
            break;
        case FaceExcited:
            eyes(48);
            m.mouth_type = 14;
            break;
        case FaceShocked:
            moveBrows(-3);
            eyes(49);
            m.mouth_type = 24;
            break;
        case FaceHurt:
            tiltBrows(-2);
            eyes(47);
            m.mouth_type = 16;
            break;
        case FaceSleep:
            eyes(26);
            m.mouth_type = 19;
            break;
        case FaceDetermined:
            tiltBrows(3);
            moveBrows(1);
            m.mouth_type = 15;
            break;
        default:
            break;
        }
        if (rChange.eyeType >= 0) {
            eyes(static_cast< u8 >(rChange.eyeType));
        }
        tiltEyes(rChange.eyeRotate);
        if (rChange.eyebrowType >= 0) {
            brows(static_cast< u8 >(rChange.eyebrowType));
        }
        if (rChange.eyebrowY != 0) {
            moveBrows(rChange.eyebrowY);
        }
        tiltBrows(rChange.eyebrowRotate);
        if (rChange.mouthType >= 0) {
            m.mouth_type = static_cast< u8 >(rChange.mouthType);
        }
        if (rChange.mouthScale != 0) {
            const s32 scale = m.mouth_scale + rChange.mouthScale;
            m.mouth_scale = static_cast< u8 >(scale < 0 ? 0 : scale > 8 ? 8 : scale);
        }
        return m;
    }

    GameTexture* makeFaceTexture(const Character& rMii, u32 face, u32 size, const Parts* pParts) {
        if (pParts == nullptr) {
            pParts = parts();
        }
        if (pParts == nullptr) {
            return nullptr;
        }
        const Character m = faceOf(rMii, face, FaceChange());
        const FaceLayout places = layout(m, *pParts, size);
        const u32 side = FaceLevels::side(size);
        const u32 before = Frame::viewId();

        // The face at its full size, which its levels are then made of: this frame's alone.
        GameTexture* const pDrawn = GameTexture::createPixelTarget(side, side);
        pDrawn->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_NEAREST, NEBULA_FILTER_NEAREST);
        beginLayout(pDrawn->image(), side, side, static_cast< f32 >(size), static_cast< f32 >(size));
        // The parts' colours over each other, then their alpha again on an alpha channel set to none.
        drawFace(m, places, PassStates::use(NEBULA_FACTOR_INV_DST_ALPHA, NEBULA_FACTOR_DST_ALPHA, 0, NEBULA_COMPARE_LEQUAL, 0, NEBULA_CULL_BACK, 1, 1));
        clearAlpha(size);
        drawFace(m, places, PassStates::use(NEBULA_FACTOR_INV_DST_ALPHA, NEBULA_FACTOR_ONE, 0, NEBULA_COMPARE_LEQUAL, 0, NEBULA_CULL_BACK, 0, 1));
        Frame::targetEnd(pDrawn->image());

        const u32 width = FaceLevels::width(side), height = FaceLevels::height(side);
        GameTexture* const pLevels = GameTexture::createPixelTarget(width, height);
        pLevels->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        beginLayout(pLevels->image(), width, height, static_cast< f32 >(width), static_cast< f32 >(height));
        drawLevels(pDrawn, side);
        Frame::targetEnd(pLevels->image());
        delete pDrawn;

        Frame::useViewId(before);
        return pLevels;
    }

    void initIconLight() {
        Mtx view;
        ::iconView(view);
        NebulaLight light = {};
        LightValues::color(&light, NebulaColor8{255, 255, 255, 255});
        Vec lightPos = {1600.0f, 1500.0f, 6000.0f};
        NebulaMtxMultVec(view, &lightPos, &lightPos);
        LightValues::pos(&light, lightPos.x, lightPos.y, lightPos.z);
        // Fixed to the face's own camera, which never moves: a light in its eye.
        Frame::setLightRecord(&::sIconLight, light, true);
    }

    void makeIcon(const void* pKey, const Character& rMii, u32 width, u32 height, const NebulaColor8* pBackground,
                  const Parts* pParts, u32 face) {
        const u32 faceSize = width > 128 || height > 128 ? 256 : width > 64 || height > 64 ? 128 : 64;
        Head head;
        if (!head.build(rMii, face < ExpressionCount ? expressionBit(static_cast< Expression >(face)) : 0u, faceSize, pParts)) {
            return;
        }
        // A face past the seven is a texture of its own, kept until this frame's draws are recorded.
        GameTexture* const pOwnFace = face < ExpressionCount ? nullptr : makeFaceTexture(rMii, face, faceSize, pParts);
        head.setFaceTexture(pOwnFace);

        NebulaColor8 back = pBackground != nullptr ? *pBackground : favoriteColor(rMii.favorite_color);
        back.a = 0;
        const u32 before = Frame::viewId();
        Frame::targetBeginPixels(pKey, width * 2u, height * 2u,
                                 (u32(back.r) << 24) | (u32(back.g) << 16) | (u32(back.b) << 8) | back.a);

        // The head 600 units in front, its face filling the picture's height (43.2 units above and below its middle).
        const f32 aspect = static_cast< f32 >(width) / static_cast< f32 >(height);
        const f32 half = width < height ? 43.2f / aspect : 43.2f;
        const f32 fovy = 2.0f * 57.29578f * NebulaAtan2(half, 500.0f);
        Mtx44 proj;
        NebulaMtxPerspective(proj, fovy, aspect, 500.0f, 700.0f);
        Frame::View icon = Frame::View::whole();
        icon.perspective(proj, 500.0f, 700.0f, fovy);
        Frame::useView(icon);

        Mtx view;
        ::iconView(view);
        Frame::useLight(0, ::sIconLight);
        head.setMatrix(view);

        Style style = {};
        style.chain = ChainLight;
        style.lightMask = MODEL_FILE_LIGHT0;
        style.diffuse = MODEL_FILE_DIFFUSE_CLAMP;
        style.atten = MODEL_FILE_ATTEN_NONE;
        style.ambient = NebulaColor8{160, 160, 160, 255};
        style.material = NebulaColor8{255, 255, 255, 255};
        style.pass = PassStates::use(NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, 1, NEBULA_COMPARE_LEQUAL, 1, NEBULA_CULL_NONE, 1, 1);
        head.drawOpa(style);
        // The face's colour over the head, then its alpha.
        style.pass = PassStates::use(NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, 1, NEBULA_COMPARE_LEQUAL, 0, NEBULA_CULL_NONE, 1, 0);
        head.drawXlu(style);
        style.pass = PassStates::use(NEBULA_FACTOR_ONE, NEBULA_FACTOR_INV_SRC_ALPHA, 1, NEBULA_COMPARE_LEQUAL, 0, NEBULA_CULL_NONE, 0, 1);
        head.drawXlu(style);

        Frame::targetEnd(pKey);
        Frame::useViewId(before);
        delete pOwnFace;
    }
}  // namespace Mii
