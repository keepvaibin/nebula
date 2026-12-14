#pragma once

#include "Game/Render/TypedDraw.hpp"

#include <nebula_geometry.hpp>

#include "Game/Screen/ScreenLens.hpp"

class ModelData;

class ClipAreaShape {
public:
    ClipAreaShape(const char*);

    virtual bool isInArea(const Vec3f&) const;
    virtual void calcVolumeMatrix(Pos3f*, const Pos3f&, const Vec3f&) const;
    // The shape as the lens's distance function takes it (NEBULA_LENS_SHAPE_*, nebula_screen_lens_record.h); false: none.
    virtual bool lensShape(u32* pKind, f32* pRadius, f32* pHeight) const {
        (void)pKind, (void)pRadius, (void)pHeight;
        return false;
    }

    bool isInArea(const Vec3f&, f32, const Pos3f&, const Vec3f&) const;
    void drawVolumeShape(TypedDraw& rDraw, const Pos3f&, const Vec3f&) const;

    ModelData* mModelData;
};

class ClipAreaShapeSphere : public ClipAreaShape {
public:
    ClipAreaShapeSphere();

    virtual bool isInArea(const Vec3f&) const override;
    virtual void calcVolumeMatrix(Pos3f*, const Pos3f&, const Vec3f&) const override;
    virtual bool lensShape(u32* pKind, f32* pRadius, f32* pHeight) const override {
        *pKind = NEBULA_LENS_SHAPE_SPHERE, *pRadius = mRadius, *pHeight = 0.0f;
        return true;
    }

    f32 mRadius;
};

class ClipAreaShapeBox : public ClipAreaShape {
public:
    ClipAreaShapeBox(s32);

    virtual bool isInArea(const Vec3f&) const override;
    virtual void calcVolumeMatrix(Pos3f*, const Pos3f&, const Vec3f&) const override;
    virtual bool lensShape(u32* pKind, f32* pRadius, f32* pHeight) const override {
        *pKind = mOriginType == 1 ? NEBULA_LENS_SHAPE_BOX_BASE : NEBULA_LENS_SHAPE_BOX, *pRadius = mRadius, *pHeight = 0.0f;
        return mOriginType == 0 || mOriginType == 1;
    }

    f32 mRadius;
    s32 mOriginType;
};

class ClipAreaShapeCone : public ClipAreaShape {
public:
    ClipAreaShapeCone(s32);

    virtual bool isInArea(const Vec3f&) const override;
    virtual bool lensShape(u32* pKind, f32* pRadius, f32* pHeight) const override {
        *pKind = mOriginType == 1 ? NEBULA_LENS_SHAPE_CONE_DOWN : NEBULA_LENS_SHAPE_CONE, *pRadius = mRadius, *pHeight = mHeight;
        return mHeight > 0.0f;
    }

    f32 mRadius;
    f32 mHeight;
    s32 mOriginType;
};
