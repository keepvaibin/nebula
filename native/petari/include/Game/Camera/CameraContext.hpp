#pragma once

#include "Game/NameObj/NameObj.hpp"
#include <nebula_geometry.hpp>

class CameraContext : public NameObj {
public:
    CameraContext();

    void initParams();
    const Pos3f& getViewMtx() const;
    const Pos3f& getInvViewMtx() const;
    f32 getAspect() const;
    f32 getRenderFovy() const;
    void setViewMtx(const Pos3f& rMtx);
    void setNearZ(f32);
    void setFovy(f32);
    void setShakeOffset(f32, f32);
    void updateProjectionMtx();
    // svc.viewport and svc.xr: the shape of the view being drawn (width / height) in the screen's place, its field of view
    // the camera's own; 0: the screen's. The projection is made again by the next updateProjectionMtx.
    static f32 sViewAspect;
    // svc.xr: an eye's off-centre projection, a shift in clip space beside the shake's; 0 outside an eye's drawing.
    static f32 sViewShiftX;
    static f32 sViewShiftY;
    // svc.viewport and svc.xr: one of their views is being drawn, under a camera or a shape that need not be the step's.
    static bool sViewDraws;

    f32 getNearZ() const {
        return mNearZ;
    }

    f32 getFarZ() const {
        return mFarZ;
    }

    f32 getFovy() const {
        return mFovy;
    }

    Pos3f mView;
    Pos3f mViewInv;
    Proj3f mProjection;
    f32 mNearZ;
    f32 mFarZ;
    f32 mFovy;
    Vec2f mShakeOffset;
};
