#pragma once

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Util/Color.hpp"

class Material;
class Model;
class Mesh;
class Joint;
class GameTexture;

class NormalMapBase : public LiveActor {
public:
    NormalMapBase(const char*);

    virtual void draw() const override;
    virtual void calcAnim() override;
    virtual void control() override;
    virtual void drawSetting(MtxPtr) const;
    virtual void drawMaterialSetting(Material*) const;
    virtual void setStageForObject() const;

    void setup(const char*);
    void initNormalMap();
    void setupLighting();
    void setupTexture();

    void updateLightMtx(MtxPtr) const;
    void findMaterials();
    void standardDraw(Model*) const;
    void shapeAnalyzeDraw(Model*) const;

    void drawShape(Model*, Mesh*) const;
    void loadTexture1(Material*) const;
    void loadData(const char*, u32);

    void loadNormalTex(const GameTexture*, u32 slot) const;

    // A normal-mapped shape: the first joint whose materials hold a normal-mapped one on it, and that material.
    struct NormalMapShape {
        Mesh* mShape;
        Joint* mJoint;
        Material* mMaterial;
    };

    GameTexture* mNormalTex;
    GameTexture** mTextures;  // one for each texture of the model
    // Found once when the model is set up (findMaterials): the normal-mapped shapes in the model's order, and the other
    // materials, drawn as they are.
    NormalMapShape* mShapes;
    u32 mShapeCount;
    Material** mPlainMaterials;
    u32 mPlainCount;
    s32 mGradTexMode;
    mutable Mtx mDrawMtx;  // the model-view matrix of the draw (const)
    u8 mBackLightMode;
    Color10 mStageColor0;
    Color10 mStageColor1;
    u16 mDrawFlags;
    u16 mTexFlags;
    u8 mLightAMode;
    u8 mLightBMode;
    u16 mHardLightColorMask;
    u16 mHardLightAlphaMask;
    u8 mAmbColor;
    u8 mMatColor;
    u8 mAmbAlpha;
    u8 mMatAlpha;
    u16 mUseModelLightReg;
    u16 mUseModelStageColor;
    u8 mLightingHighLevel;
    u8 mLightingLowLevel;
};
