#include "Game/Mii/MiiHead.hpp"
#include "Game/Mii/MiiParts.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Render/GameTexture.hpp"
#include <ModelFileNumbers.h>
#include <string.h>

namespace {
    Mii::Parts sParts;

    // The part forms (mii_face.hlsl params.x).
    enum {
        FormColor = 0,     // the constant colour: beard, nose, forehead, hair
        FormCap = 1,       // the cap: (K + K tex) / 2
        FormFace = 2,      // the face texture over the skin colour
        FormMask = 3,      // the face texture of the expression
        FormNoseLine = 4,  // black at the texture's alpha
        FormGlasses = 5    // the glasses colour at the texture's alpha
    };

    const NebulaColor8 cHairColors[8] = {
        {30, 26, 24, 255},   {56, 32, 21, 255},  {85, 38, 23, 255},  {112, 64, 36, 255},
        {114, 114, 120, 255}, {73, 54, 26, 255}, {122, 89, 40, 255}, {193, 159, 100, 255},
    };

    const NebulaColor8 cGlassColors[6] = {
        {16, 16, 16, 255}, {96, 56, 16, 255}, {152, 24, 16, 255}, {32, 48, 96, 255}, {144, 88, 0, 255}, {96, 88, 80, 255},
    };

    const NebulaColor8 cBlack = {0, 0, 0, 255};

    // What a part is made of (mii_face.hlsl params.w): how it takes light under enhanced lighting and ray tracing.
    enum {
        SubstanceSkin = 0,
        SubstanceHair = 1,
        SubstanceCloth = 2,
        SubstanceDrawn = 3,
        SubstanceGlasses = 4
    };

    // A shape placed for one Mii: scaled, mirrored across x when `flip`, then moved to `place`; `standing`: kept by the tracer.
    SiteMesh< VertexPNT >* placeShape(const Mii::Shape* pShape, f32 scale, const f32* place, bool flip, bool standing) {
        if (pShape == nullptr) {
            return nullptr;
        }
        SiteMesh< VertexPNT >* pMesh = new SiteMesh< VertexPNT >();
        VertexPNT* pVertices;
        u32* pIndices;
        pMesh->initIndexed(pShape->vertexCount, pShape->indexCount, &pVertices, &pIndices);
        const Mii::PartVertex* pFrom = pShape->vertices();
        const f32 side = flip ? -1.0f : 1.0f;
        for (u32 i = 0; i < pShape->vertexCount; i++) {
            const Mii::PartVertex& v = pFrom[i];
            pVertices[i] = {place[0] + scale * side * v.x, place[1] + scale * v.y, place[2] + scale * v.z,
                            side * v.nx, v.ny, v.nz, v.s, v.t};
        }
        memcpy(pIndices, pShape->indices(), pShape->indexCount * sizeof(u32));
        if (standing) {
            pMesh->sendStanding();
        } else {
            pMesh->send();
        }
        return pMesh;
    }

}  // namespace

namespace Mii {
    bool setParts(const void* pFile, u32 size) {
        return sParts.init(pFile, size);
    }

    void clearParts() {
        sParts.release();
    }

    const Parts* parts() {
        return sParts.isReady() ? &sParts : nullptr;
    }

    Head::Head() : mExpressions(0), mExpression(ExpressionNormal), mBuilt(false) {
        memset(mParts, 0, sizeof(mParts));
        memset(mFaceTextures, 0, sizeof(mFaceTextures));
        NebulaMtxIdentity(mPosMtx);
    }

    Head::~Head() {
        release();
    }

    void Head::release() {
        for (u32 i = 0; i < PartCount; i++) {
            delete mParts[i].mesh;
            mParts[i].mesh = nullptr;
            mParts[i].present = false;
            freeFaceTexture(mFinished[i]);
            mFinished[i] = nullptr;
        }
        for (u32 e = 0; e < ExpressionCount; e++) {
            freeFaceTexture(mFaceTextures[e]);
            mFaceTextures[e] = nullptr;
        }
        mBuilt = false;
    }

    bool Head::build(const Character& rMii, u32 expressions, u32 faceSize, const Parts* pParts) {
        if (pParts == nullptr) {
            pParts = parts();
        }

        release();
        if (pParts == nullptr) {
            return false;
        }

        const Shape* pFace = pParts->shape(ShapeFaceLine, rMii.face_type);
        const f32 cZero[3] = {0.0f, 0.0f, 0.0f};
        const f32* pNose = pFace != nullptr ? pFace->nosePlace : cZero;
        const f32* pBeard = pFace != nullptr ? pFace->beardPlace : cZero;
        const f32* pHair = pFace != nullptr ? pFace->hairPlace : cZero;
        const bool flip = rMii.hair_flip != 0;
        const NebulaColor8 skin = skinColor(rMii);

        const f32 noseScale = 0.4f + 0.175f * rMii.nose_scale;
        const f32 nosePlace[3] = {pNose[0], pNose[1] - 1.5f * (static_cast< f32 >(rMii.nose_y) - 8.0f), pNose[2]};
        const f32 glassScale = 0.4f + 0.15f * rMii.glass_scale;
        const f32 glassPlace[3] = {pNose[0], 5.0f + pNose[1] - 1.5f * (static_cast< f32 >(rMii.glass_y) - 11.0f), 2.0f + pNose[2]};

        // A flipped hairstyle draws its forehead, hair and cap with the other side culled.
        const u8 front = MODEL_FILE_CULL_BACK;
        const u8 hairCull = flip ? MODEL_FILE_CULL_FRONT : MODEL_FILE_CULL_BACK;

        struct Plan {
            ShapeKind kind;
            u32 file;
            f32 scale;
            const f32* place;
            bool flip;
            u8 form;
            u8 cull;
            u8 substance;
            NebulaColor8 color;
        };
        const Plan plans[PartCount] = {
            {ShapeBeard, rMii.beard_type, 1.0f, pBeard, false, FormColor, front, SubstanceHair, cHairColors[rMii.beard_color & 7]},
            {ShapeNose, rMii.nose_type, noseScale, nosePlace, false, FormColor, front, SubstanceSkin, skin},
            {ShapeForehead, rMii.hair_type, 1.0f, pHair, flip, FormColor, hairCull, SubstanceSkin, skin},
            {ShapeHair, rMii.hair_type, 1.0f, pHair, flip, FormColor, hairCull, SubstanceHair, cHairColors[rMii.hair_color & 7]},
            {ShapeCap, rMii.hair_type, 1.0f, pHair, flip, FormCap, hairCull, SubstanceCloth, favoriteColor(rMii.favorite_color)},
            {ShapeFaceLine, rMii.face_type, 1.0f, cZero, false, FormFace, front, SubstanceSkin, skin},
            {ShapeMask, rMii.face_type, 1.0f, cZero, false, FormMask, front, SubstanceDrawn, cBlack},
            {ShapeNoseLine, rMii.nose_type, noseScale, nosePlace, false, FormNoseLine, front, SubstanceDrawn, cBlack},
            {ShapeGlasses, 0, glassScale, glassPlace, false, FormGlasses, MODEL_FILE_CULL_NONE, SubstanceGlasses,
             cGlassColors[rMii.glass_color < 6 ? rMii.glass_color : 0]},
        };
        for (u32 i = 0; i < PartCount; i++) {
            Part& rPart = mParts[i];
            const Plan& rPlan = plans[i];
            rPart.mesh = placeShape(pParts->shape(rPlan.kind, rPlan.file), rPlan.scale, rPlan.place, rPlan.flip, mInWorld);
            rPart.present = rPart.mesh != nullptr;
            rPart.form = rPlan.form;
            rPart.cull = rPlan.cull;
            rPart.substance = rPlan.substance;
            rPart.color = rPlan.color;
            rPart.texture = nullptr;
        }

        struct Skin {
            PartName part;
            TextureKind kind;
            u32 file;
        };
        const Skin skins[4] = {
            {PartFace, TextureFace, rMii.face_texture},
            {PartCap, TextureCap, rMii.hair_type},
            {PartNoseLine, TextureNoseLine, rMii.nose_type},
            {PartGlasses, TextureGlasses, rMii.glass_type},
        };
        for (u32 i = 0; i < 4; i++) {
            Part& rPart = mParts[skins[i].part];
            const GameTexture* pTexture = pParts->texture(skins[i].kind, skins[i].file);
            if (rPart.present && pTexture != nullptr) {
                rPart.texture = pTexture;
            } else if (skins[i].part == PartCap || skins[i].part == PartNoseLine) {
                rPart.present = rPart.present && pTexture != nullptr;
            }
            if (mInWorld && rPart.present && pTexture != nullptr && skins[i].part != PartCap) {
                mFinished[skins[i].part] = makePartPicture(*pTexture, rPart.form, rPart.color);
            }
        }

        mExpressions = 0;
        for (u32 e = 0; e < ExpressionCount; e++) {
            if ((expressions & (1u << e)) == 0) {
                continue;
            }
            mFaceTextures[e] = makeFaceTexture(rMii, static_cast< Expression >(e), faceSize, pParts);
            if (mExpressions == 0) {
                mExpression = static_cast< Expression >(e);
            }
            mExpressions |= 1u << e;
        }
        mMii = rMii;
        mPartsFile = pParts;
        mFaceSize = faceSize;
        mDevice = NebulaHost::option(NEBULA_OPTION_DEVICES_REMADE);
        mBuilt = true;
        return true;
    }

    void Head::refreshPictures() {
        const u32 device = NebulaHost::option(NEBULA_OPTION_DEVICES_REMADE);
        if (!mBuilt || device == mDevice) {
            return;
        }
        mDevice = device;
        for (u32 i = 0; i < PartCount; i++) {
            if (mFinished[i] != nullptr) {
                redrawPartPicture(*mFinished[i], *mParts[i].texture, mParts[i].form, mParts[i].color);
            }
        }
        for (u32 e = 0; e < ExpressionCount; e++) {
            if (mFaceTextures[e] != nullptr) {
                redrawFaceTexture(*mFaceTextures[e], mMii, e, mFaceSize, mPartsFile);
            }
        }
    }

    void Head::setExpression(Expression expression) {
        if (hasExpression(expression)) {
            mExpression = expression;
        }
    }

    void Head::setMatrix(const Mtx viewMtx) {
        NebulaMtxCopy(viewMtx, mPosMtx);
    }

    PartShown Head::shown(u32 part) const {
        return mLooks == nullptr ? partShown(mOpacity) : partShown(partAlpha(mLooks[part], mOpacity));
    }

    const GameTexture* Head::expressionFace() const {
        return mOwnFace != nullptr ? mOwnFace : hasExpression(mExpression) ? mFaceTextures[mExpression] : nullptr;
    }

    void Head::drawPart(const Part& rPart, const Style& rStyle, const GameTexture* pTexture) const {
        if (!rPart.present) {
            return;
        }
        const u32 index = static_cast< u32 >(&rPart - mParts);
        if (shown(index) == PartHidden) {
            return;
        }
        // A faded part is no part of the tracer's scene: it is blended over the traced picture (rt_mii.h).
        const bool faded = shown(index) == PartFaded;
        // The light function's forms as the material shaders take them (channel_light: attenuation 1 specular, 2 none
        // (directional), 3 spot; diffuse 0 under specular attenuation).
        const u32 atten = rStyle.atten == MODEL_FILE_ATTEN_SPECULAR ? 1 : rStyle.atten == MODEL_FILE_ATTEN_SPOT ? 3 : 2;
        const u32 diffuse = rStyle.atten == MODEL_FILE_ATTEN_SPECULAR ? 0 : static_cast< u32 >(rStyle.diffuse);
        u8 cull = rPart.cull;
        if (rStyle.reverseCulling && cull != MODEL_FILE_CULL_NONE) {
            cull = cull == MODEL_FILE_CULL_FRONT ? MODEL_FILE_CULL_BACK : MODEL_FILE_CULL_FRONT;
        }

        SiteMaterial material;
        material.init(NEBULA_SHADER_MII_FACE, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
        material.takeState(rStyle.pass);
        material.mState.cull = cull == MODEL_FILE_CULL_FRONT ? NEBULA_CULL_FRONT : cull == MODEL_FILE_CULL_BACK ? NEBULA_CULL_BACK : NEBULA_CULL_NONE;
        material.setColor(0, rPart.color.r, rPart.color.g, rPart.color.b, rPart.color.a);
        material.constants[4] = static_cast< f32 >(rPart.form);
        material.constants[5] = static_cast< f32 >(rStyle.chain);
        material.constants[6] = static_cast< f32 >(rStyle.alphaTest);
        material.constants[7] = static_cast< f32 >(rStyle.ownHair && rPart.substance == SubstanceHair ? SubstanceCloth : rPart.substance);
        material.setColor(8, rStyle.material.r, rStyle.material.g, rStyle.material.b, rStyle.material.a);
        material.setColor(12, rStyle.ambient.r, rStyle.ambient.g, rStyle.ambient.b, rStyle.ambient.a);
        material.constants[16] = static_cast< f32 >(rStyle.lightMask);
        material.constants[17] = static_cast< f32 >(diffuse);
        material.constants[18] = static_cast< f32 >(atten);
        material.constants[19] = mInWorld && !faded ? 1.0f : 0.0f;  // the tracer's scene has it
        lookConstants(mLooks != nullptr ? mLooks[index] : PartLook(), mOpacity, &material.constants[20]);
        if (pTexture != nullptr) {
            material.setTexture(0, pTexture);
        }
        if (const GameTexture* const pFinished = mFinished[&rPart - mParts]) {
            material.setTexture(1, pFinished);
        }

        TypedDraw site = mInWorld ? TypedDraw(material, mPosMtx) : TypedDraw::eyeSpace(material, mPosMtx);
        site.setNormalsScaled();
        rPart.mesh->draw(site);
    }

    void Head::drawOpa(const Style& rStyle) const {
        if (!mBuilt) {
            return;
        }
        // A part that is not there (drawPart returns) does not renumber the parts after it.
        const u32 first = Frame::nextPart();
        for (u32 i = PartBeard; i <= PartFace; i++) {
            if (shown(i) == PartFaded) {
                continue;
            }
            Frame::setPart(first + i);
            drawPart(mParts[i], rStyle, mParts[i].texture);
        }
    }

    void Head::drawXlu(const Style& rStyle) const {
        if (!mBuilt || isFaded()) {
            return;
        }
        const u32 first = Frame::nextPart();
        Frame::setPart(first + PartMask);
        drawPart(mParts[PartMask], rStyle, expressionFace());
        Frame::setPart(first + PartNoseLine);
        drawPart(mParts[PartNoseLine], rStyle, mParts[PartNoseLine].texture);
        Frame::setPart(first + PartGlasses);
        drawPart(mParts[PartGlasses], rStyle, mParts[PartGlasses].texture);
    }

    bool Head::isFaded() const {
        for (u32 i = 0; mBuilt && i < PartCount; i++) {
            if (mParts[i].present && shown(i) == PartFaded) {
                return true;
            }
        }
        return false;
    }

    void Head::drawFaded(const Style& rSolid, const Style& rDrawn) const {
        if (!isFaded()) {
            return;
        }
        // Numbers of their own for the depth draws (from `first`) and the blended ones (from `first` + PartCount).
        const u32 first = Frame::nextPart();
        for (u32 pass = 0; pass < 2; pass++) {
            Style style = rSolid;
            for (u32 i = PartBeard; i <= PartFace; i++) {
                if (shown(i) != PartFaded) {
                    continue;
                }
                style.pass = fadedPass(pass == 0, NEBULA_CULL_NONE);
                Frame::setPart(first + pass * PartCount + i);
                drawPart(mParts[i], style, mParts[i].texture);
            }
        }
        Style style = rDrawn;
        style.pass = fadedPass(false, NEBULA_CULL_NONE);
        for (u32 i = PartMask; i <= PartGlasses; i++) {
            Frame::setPart(first + PartCount + i);
            drawPart(mParts[i], style, i == PartMask ? expressionFace() : mParts[i].texture);
        }
    }

    PassState fadedPass(bool depthOnly, u8 cull) {
        return PassStates::use(depthOnly ? NEBULA_FACTOR_ONE : NEBULA_FACTOR_SRC_ALPHA,
                               depthOnly ? NEBULA_FACTOR_ZERO : NEBULA_FACTOR_INV_SRC_ALPHA, true, NEBULA_COMPARE_LEQUAL, depthOnly, cull,
                               !depthOnly, 0);
    }

    void registerFadedForms() {
        // The blended form a solid head's glasses and drawn parts take, which was compiled at its first draw.
        const PassState blended = PassStates::use(NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, true, NEBULA_COMPARE_LEQUAL, true,
                                                  NEBULA_CULL_NONE, true, 0);
        (void)Frame::sitePipeline(NEBULA_SHADER_MII_FACE, blended.word(), VertexLayout< VertexPNT >::inputs(), VertexLayout< VertexPNT >::count,
                                  sizeof(VertexPNT));
        // Depth alone for the solid parts (culled back, or front for a flipped hairstyle), then blended for those and
        // for the glasses, which are not culled.
        const u8 culls[3] = {NEBULA_CULL_BACK, NEBULA_CULL_FRONT, NEBULA_CULL_NONE};
        for (u32 pass = 0; pass < 2; pass++) {
            for (u32 c = 0; c < (pass == 0 ? 2u : 3u); c++) {
                (void)Frame::sitePipeline(NEBULA_SHADER_MII_FACE, fadedPass(pass == 0, culls[c]).word(), VertexLayout< VertexPNT >::inputs(),
                                          VertexLayout< VertexPNT >::count, sizeof(VertexPNT));
            }
        }
    }
}  // namespace Mii
