#pragma once

// A Mii's head: its parts' meshes, placed for this Mii once when it is built and handed to the renderer, and its face
// textures, one target pass per expression (MiiFaceTexture.cpp). It draws on the normal path: each part a site mesh with
// the Mii face material (runtime/src/render/materials/mii_face.hlsl).

#include "Game/Mii/Mii.hpp"
#include "Game/Mii/MiiFaceMath.hpp"
#include "Game/Mii/MiiPartLook.hpp"
#include "Game/Render/TypedDraw.hpp"
#include <NebulaGpuTypes.h>
#include <nebula_math.h>

class GameTexture;

namespace Mii {
    class Parts;

    // The parts every head is built from: MiiFacePartsHolder sets them at scene start. False when they cannot be read.
    bool setParts(const void* pFile, u32 size);
    void clearParts();
    const Parts* parts();

    // The lit chain after each part's own colour (mii_face.hlsl params.y).
    enum Chain {
        ChainUnlit = 0,   // the part's colour as it is
        ChainLight = 1,   // the colour times the lit channel (icons)
        ChainNpcOpa = 2,  // the game's Mii NPC stages, opaque pass
        ChainNpcXlu = 3   // the game's Mii NPC stages, translucent pass
    };

    // How a head's parts draw: its pass state and lit chain.
    struct Style {
        PassState pass;
        Chain chain;
        u32 lightMask;
        u8 diffuse;    // MODEL_FILE_DIFFUSE_*
        u8 atten;      // MODEL_FILE_ATTEN_*
        NebulaColor8 ambient;
        NebulaColor8 material;
        u32 alphaTest;  // 0 above 0, 1 not 255
        bool reverseCulling;
        // A picture's: hair takes its light in its own colour, without the white highlight of the enhanced looks, which
        // a light from straight ahead lays over the whole fringe.
        bool ownHair;
    };

    // The state a faded part draws in: first depth alone (`depthOnly`), so nothing of the head shows through another part
    // of it, then blended with no depth written. `cull`: NEBULA_CULL_*.
    PassState fadedPass(bool depthOnly, u8 cull);
    // The faded forms' pipelines, registered at the game's start: no draw meets one that is not made.
    void registerFadedForms();

    class Head {
    public:
        // The parts, in the order of svc.mii's LumaMiiPart. MiiHead.cpp walks PartBeard to PartFace by number.
        enum PartName { PartBeard, PartNose, PartForehead, PartHair, PartCap, PartFace, PartMask, PartNoseLine, PartGlasses, PartCount };

        Head();
        ~Head();

        // Builds the head of `rMii` with the face textures of `expressions` (expressionBit), laid out `faceSize` units
        // square (FaceLevels::side texels).
        // False when the parts are not set. The first expression built is the one shown. `pParts`: kept parts for a head
        // that is not a scene's (NebulaMiiIcons::parts).
        bool build(const Character& rMii, u32 expressions, u32 faceSize, const Parts* pParts = nullptr);
        bool isBuilt() const { return mBuilt; }
        bool hasExpression(Expression expression) const { return (mExpressions & expressionBit(expression)) != 0; }
        void setExpression(Expression expression);
        // A face texture of the caller's shown in place of the expression's (null: the expression's). The caller keeps
        // it while the head draws it.
        void setFaceTexture(const GameTexture* pFace) { mOwnFace = pFace; }
        // Its pictures drawn again when the graphics device they were on is gone (draw time: target passes).
        void refreshPictures();

        // The head's place in eye space; of a head placed in the world, in the world.
        void setMatrix(const Mtx viewMtx);
        // A head that stands in the game's world (svc.mii's), told before it is built: drawn from the scene's camera, its
        // parts kept as the tracer's meshes, each with its finished picture, so rays meet it as they meet a model.
        void placeInWorld() { mInWorld = true; }
        void drawOpa(const Style& rStyle) const;
        void drawXlu(const Style& rStyle) const;
        // How its parts are shown (svc.mii): `pLooks` PartCount of them, kept by the caller while the head draws; null:
        // as built.
        void setLooks(const PartLook* pLooks, f32 opacity) { mLooks = pLooks; mOpacity = opacity; }
        // Some part is faded: drawOpa leaves the faded parts out and drawXlu draws nothing; drawFaded draws them all.
        bool isFaded() const;
        // The faded solid parts and, over them, the drawn face, nose line and glasses, at the scene's translucent stage:
        // `rSolid` and `rDrawn` give each its light, the pass is fadedPass.
        void drawFaded(const Style& rSolid, const Style& rDrawn) const;

    private:
        struct Part {
            SiteMesh< VertexPNT >* mesh;
            bool present;
            u8 form;   // mii_face.hlsl params.x
            u8 cull;   // MODEL_FILE_CULL_*, before the style's reverse
            u8 substance;  // mii_face.hlsl params.w
            NebulaColor8 color;
            const GameTexture* texture;  // the parts file's (Parts::texture), or null
        };

        void release();
        void drawPart(const Part& rPart, const Style& rStyle, const GameTexture* pTexture) const;
        PartShown shown(u32 part) const;
        const GameTexture* expressionFace() const;

        Part mParts[PartCount];
        // The face texture of each expression built, with its levels: a target of its own, with its id and sampler (P-155).
        GameTexture* mFaceTextures[ExpressionCount];
        Mtx mPosMtx;
        u32 mExpressions;
        Expression mExpression;
        bool mBuilt;
        bool mInWorld = false;
        const GameTexture* mOwnFace = nullptr;
        const PartLook* mLooks = nullptr;
        f32 mOpacity = 1.0f;
        // Of a head in the world: the pictures of the face, the nose line and the glasses in their finished colours, by
        // PartFace, PartNoseLine and PartGlasses.
        GameTexture* mFinished[PartCount] = {};
        // What the pictures were made of, and the graphics device they are on (NEBULA_OPTION_DEVICES_REMADE).
        Character mMii = {};
        const Parts* mPartsFile = nullptr;
        u32 mFaceSize = 0;
        u32 mDevice = 0;
    };

    // `rMii`'s face of `expression`, laid out `size` units square, with its levels in one picture (MiiFaceLevels.hpp): the
    // caller's. Null when the parts are not set.
    GameTexture* makeFaceTexture(const Character& rMii, u32 face, u32 size, const Parts* pParts = nullptr);

    // The same face drawn again into the texture made for it, when its picture went with the graphics device.
    void redrawFaceTexture(const GameTexture& rTexture, const Character& rMii, u32 face, u32 size, const Parts* pParts);

    // The finished picture of a part whose colour is mixed from its texture and `color` (mii_face.hlsl's `form` 2, 4 or 5),
    // over two whole coordinates each way: what a ray reads. Freed as a face's texture is.
    GameTexture* makePartPicture(const GameTexture& rTexture, u32 form, const NebulaColor8& rColor);
    void redrawPartPicture(const GameTexture& rPicture, const GameTexture& rTexture, u32 form, const NebulaColor8& rColor);
    // Frees a face's texture and forgets its target: the next image at the same address is not taken for it. The
    // renderer keeps the target until the list after the next is walked, so a list that names it may still be in flight.
    void freeFaceTexture(GameTexture* pTexture);
    // Face pictures and their working targets made and neither freed nor gone with their scene's arena.
    u32 faceTexturesAlive();
    // Those in the memory from `pStart` up to `pEnd` go with it (an arena's end).
    void faceTexturesReleased(const void* pStart, const void* pEnd);

    // An icon of `rMii` drawn into the target pass named by `pKey`: the head lit from the front over `background`
    // (alpha 0), or over its favourite colour when `pBackground` is null. `face`: an Expression or one of the faces past them.
    void makeIcon(const void* pKey, const Character& rMii, u32 width, u32 height, const NebulaColor8* pBackground,
                  const Parts* pParts = nullptr, u32 face = ExpressionNormal, bool ownHair = false);
    // The icon's light record, made once at the game's start (GameSystem::init): an icon's draw only takes it.
    void initIconLight();
}  // namespace Mii
