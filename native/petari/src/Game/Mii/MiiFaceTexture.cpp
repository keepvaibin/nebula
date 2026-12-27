// A Mii's face texture (eyes, eyebrows, mouth, mustache, mole: textured quads into a target pass, through
// runtime/src/render/materials/mii_texture.hlsl) and its icon (the head drawn into a target pass).
#include "Game/Mii/MiiFaceLevels.hpp"
#include "Game/Mii/MiiHead.hpp"
#include "Game/Mii/MiiParts.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/RenderTexture.hpp"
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
    const NebulaColor8 cMoleColor = {18, 15, 15, 255};
    const NebulaColor8 cEyeColors[6] = {{0, 0, 0, 255},     {124, 128, 128, 255}, {112, 80, 64, 255},
                                        {112, 110, 64, 255}, {88, 104, 184, 255},  {72, 128, 104, 255}};
    const NebulaColor8 cHairColors[8] = {{30, 26, 24, 255},   {56, 32, 21, 255}, {85, 38, 23, 255},  {112, 64, 36, 255},
                                         {114, 114, 120, 255}, {73, 54, 26, 255}, {122, 89, 40, 255}, {193, 159, 100, 255}};
    const NebulaColor8 cLipColors[3] = {{190, 78, 38, 255}, {216, 48, 40, 255}, {207, 68, 71, 255}};
    const NebulaColor8 cLipEdges[3] = {{113, 42, 4, 255}, {120, 21, 16, 255}, {126, 37, 40, 255}};

    // The texture shader's forms: a solid colour, a mouth (lips and edge), an eye (white and iris).
    enum { TextureFormSolid = 0, TextureFormMouth = 1, TextureFormEye = 2 };

    using namespace Mii::FaceMath;

    struct Quad : Box {
        const GameTexture* pTexture;
    };

    struct FaceLayout {
        Quad mustacheR, mustacheL, mouth, eyebrowR, eyebrowL, eyeR, eyeL, mole;
    };

    FaceLayout layout(const Mii::Character& m, const Mii::Parts& rParts, u32 size) {
        const Boxes b = boxes(m, size);
        const GameTexture* const pEye = rParts.texture(Mii::TextureEye, m.eye_type);
        const GameTexture* const pEyebrow = rParts.texture(Mii::TextureEyebrow, m.eyebrow_type);
        const GameTexture* const pMouth = rParts.texture(Mii::TextureMouth, m.mouth_type);
        const GameTexture* const pMustache = rParts.texture(Mii::TextureMustache, m.mustache);
        const GameTexture* const pMole = rParts.texture(Mii::TextureMole, m.mole_type);
        return {{b.mustacheR, pMustache}, {b.mustacheL, pMustache}, {b.mouth, pMouth}, {b.eyebrowR, pEyebrow},
                {b.eyebrowL, pEyebrow}, {b.eyeR, pEye}, {b.eyeL, pEye}, {b.mole, pMole}};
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

    const u32 cFormLevel = 3, cFormPart = 4;  // mii_texture.hlsl params.x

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

    namespace {
        // The face pictures alive (game thread), for the check that none is left behind.
        GameTexture* sMade[2048];
        u32 sAlive = 0;

        void made(GameTexture* pTexture) {
            if (sAlive < sizeof(sMade) / sizeof(sMade[0])) {
                sMade[sAlive++] = pTexture;
            }
        }
    }

namespace Mii {
    GameTexture* makeFaceTexture(const Character& rMii, u32 face, u32 size, const Parts* pParts) {
        if (pParts == nullptr) {
            pParts = parts();
        }
        if (pParts == nullptr) {
            return nullptr;
        }
        const u32 side = FaceLevels::side(size);
        GameTexture* const pLevels = GameTexture::createPixelTarget(FaceLevels::width(side), FaceLevels::height(side));
        made(pLevels);
        pLevels->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        redrawFaceTexture(*pLevels, rMii, face, size, pParts);
        return pLevels;
    }

    void redrawFaceTexture(const GameTexture& rTexture, const Character& rMii, u32 face, u32 size, const Parts* pParts) {
        const Character m = faceOf(rMii, face, FaceChange());
        const FaceLayout places = layout(m, *pParts, size);
        const u32 side = FaceLevels::side(size);
        const u32 before = Frame::viewId();

        // The face at its full size, which its levels are then made of: this frame's alone.
        GameTexture* const pDrawn = GameTexture::createPixelTarget(side, side);
        made(pDrawn);
        pDrawn->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_NEAREST, NEBULA_FILTER_NEAREST);
        beginLayout(pDrawn->image(), side, side, static_cast< f32 >(size), static_cast< f32 >(size));
        // The parts' colours over each other, then their alpha again on an alpha channel set to none.
        drawFace(m, places, PassStates::use(NEBULA_FACTOR_INV_DST_ALPHA, NEBULA_FACTOR_DST_ALPHA, 0, NEBULA_COMPARE_LEQUAL, 0, NEBULA_CULL_BACK, 1, 1));
        clearAlpha(size);
        drawFace(m, places, PassStates::use(NEBULA_FACTOR_INV_DST_ALPHA, NEBULA_FACTOR_ONE, 0, NEBULA_COMPARE_LEQUAL, 0, NEBULA_CULL_BACK, 0, 1));
        Frame::targetEnd(pDrawn->image());

        const u32 width = FaceLevels::width(side), height = FaceLevels::height(side);
        beginLayout(rTexture.image(), width, height, static_cast< f32 >(width), static_cast< f32 >(height));
        drawLevels(pDrawn, side);
        Frame::targetEnd(rTexture.image());
        freeFaceTexture(pDrawn);

        Frame::useViewId(before);
    }

    GameTexture* makePartPicture(const GameTexture& rTexture, u32 form, const NebulaColor8& rColor) {
        // Two texels for one of the texture's, which is read between its texels: the picture's edges stay round.
        GameTexture* const pPicture = GameTexture::createPixelTarget(rTexture.getWidth() * 4u, rTexture.getHeight() * 4u);
        made(pPicture);
        // How a ray goes on past it: over and over, or its edge, as the texture goes on.
        const SiteTexture& rSite = rTexture.site();
        pPicture->setSampling(rSite.mWrapS == NEBULA_WRAP_CLAMP ? NEBULA_WRAP_CLAMP : NEBULA_WRAP_REPEAT,
                              rSite.mWrapT == NEBULA_WRAP_CLAMP ? NEBULA_WRAP_CLAMP : NEBULA_WRAP_REPEAT, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        redrawPartPicture(*pPicture, rTexture, form, rColor);
        return pPicture;
    }

    void redrawPartPicture(const GameTexture& rPicture, const GameTexture& rTexture, u32 form, const NebulaColor8& rColor) {
        const u32 before = Frame::viewId();
        beginLayout(rPicture.image(), rTexture.getWidth() * 4u, rTexture.getHeight() * 4u, 1.0f, 1.0f);
        SiteMaterial material;
        material.init(NEBULA_SHADER_MII_TEXTURE, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        material.takeState(PassStates::use(NEBULA_FACTOR_ONE, NEBULA_FACTOR_ZERO, 0, NEBULA_COMPARE_ALWAYS, 0, NEBULA_CULL_NONE, 1, 1));
        material.setColor(0, rColor.r, rColor.g, rColor.b, rColor.a);
        material.constants[8] = static_cast< f32 >(cFormPart);
        material.constants[9] = static_cast< f32 >(form);
        material.setTexture(0, &rTexture);
        Mtx place;
        ScreenQuads::place(place, nullptr, 0.0f, 0.0f, 1.0f, 1.0f);
        TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);
        ScreenQuads::drawPCT(site, 0xFFFFFFFFu, false, place);
        Frame::targetEnd(rPicture.image());
        Frame::useViewId(before);
    }

    u32 faceTexturesAlive() {
        return sAlive;
    }

    void faceTexturesReleased(const void* pStart, const void* pEnd) {
        u32 kept = 0;
        for (u32 i = 0; i < sAlive; i++) {
            const void* const pAt = sMade[i];
            if (pAt < pStart || pAt >= pEnd) {
                sMade[kept++] = sMade[i];
            }
        }
        sAlive = kept;
    }

    void freeFaceTexture(GameTexture* pTexture) {
        if (pTexture == nullptr) {
            return;
        }
        const uintptr_t start = reinterpret_cast< uintptr_t >(pTexture->image());
        RenderTexture::forget(start, start + RenderTexture::linearSize(NEBULA_TEXTURE_LINEAR_L8, 4, 4, 1));
        delete pTexture;
        for (u32 i = 0; i < sAlive; i++) {
            if (sMade[i] == pTexture) {
                sMade[i] = sMade[--sAlive];
                break;
            }
        }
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
                  const Parts* pParts, u32 face, bool ownHair) {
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
        style.ownHair = ownHair;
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
        freeFaceTexture(pOwnFace);
    }
}  // namespace Mii
