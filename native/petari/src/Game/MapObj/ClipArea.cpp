#include "Game/MapObj/ClipArea.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/MapObj/ClipAreaHolder.hpp"
#include "Game/MapObj/ClipAreaShape.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"

namespace {
    static const Color8 sShapeColor(0, 0, 0, 4);
};  // namespace

ClipArea::ClipArea(const char* pName) : LiveActor(pName), mShape() {
    lumacore::setClass(this, lumacore::kClassId< ClipArea >);
    mBaseMtx.identity();
    MR::createClipAreaHolder();
    MR::addClipArea(this);
}

void ClipArea::init(const TableIter& rIter) {
    initBaseMatrix(rIter);
    MR::connectToScene(this, MR::MovementType_None, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_ClipArea);
}

void ClipArea::initBaseMatrix(const TableIter& rIter) {
    MR::initDefaultPos(this, rIter);
    MR::makeMtxTR(mBaseMtx, this);
}

void ClipArea::draw() const {
    if (!MR::isActiveClipArea()) {
        return;
    }
    // The enhanced and traced pictures take the volume as a distance function at each pixel's place (ScreenLens.hpp,
    // hdr_lens.hlsli): no stencil volume, no mask.
    if (!ScreenLens::fallOutFieldMask(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        u32 kind = 0;
        f32 radius = 0.0f, height = 0.0f;
        if (mShape->lensShape(&kind, &radius, &height)) {
            Pos3f toPlace;
            toPlace.identity();
            toPlace.invert(mBaseMtx);
            const f32 scale[3] = {mScale.x, mScale.y, mScale.z};
            ScreenLens::addShape(ScreenLens::record(), kind, MR::getCameraInvViewMtx().mMtx, toPlace.mMtx, scale, radius, height);
        }
        return;
    }

    // One draw of the closed shape, no face culled (NEBULA_STENCIL_VOLUME_CLAMPED): back faces add and front faces take,
    // wrapping, where the depth passes, behind the surface under the volume material's GEQUAL (Carmack's reverse), the
    // shape's depth clamped, never clipped. The console's two saturating passes counted the same faces but lost an area
    // reaching past the far plane (its back faces clipped) and a take clamped at zero before its add.
    SiteMaterial material;
    MR::initShadowVolumeMaterial(material, ::sShapeColor);
    material.setStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_VOLUME_CLAMPED);
    material.mState.cull = NEBULA_CULL_NONE;
    TypedDraw site(material, nullptr, TypedDraw::cGameCamera);
    mShape->drawVolumeShape(site, mBaseMtx, mScale);
}

void ClipArea::setShape(ClipAreaShape* pShape) {
    mShape = pShape;
}

bool ClipArea::isInArea(const Vec3f& rPos, f32 radius) const {
    return mShape->isInArea(rPos, radius, mBaseMtx, mScale);
}

namespace MR {
    void setClipSphereArea(ClipArea* pClipArea) {
        pClipArea->setShape(new ClipAreaShapeSphere());
    }

    void setClipCenterBoxArea(ClipArea* pClipArea) {
        pClipArea->setShape(new ClipAreaShapeBox(0));
    }

    void setClipBottomBoxArea(ClipArea* pClipArea) {
        pClipArea->setShape(new ClipAreaShapeBox(1));
    }

    void setClipTopConeArea(ClipArea* pClipArea) {
        pClipArea->setShape(new ClipAreaShapeCone(0));
    }

    void setClipBottomConeArea(ClipArea* pClipArea) {
        pClipArea->setShape(new ClipAreaShapeCone(1));
    }
};  // namespace MR
