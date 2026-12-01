#include "Game/Util/CameraUtil.hpp"
#include "Game/LiveActor/ShadowSurfaceOval.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/ShadowController.hpp"
#include "Game/LiveActor/ShadowSurfaceDrawer.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/MtxUtil.hpp"
#include <nebula_geometry.hpp>
#include "Game/System/LumaCore.hpp"

ShadowSurfaceOval::~ShadowSurfaceOval() {
}

ShadowSurfaceOval::ShadowSurfaceOval() : ShadowSurfaceDrawer("影描画[水面楕円影]"), mModelData(), mSize(100.0f, 100.0f, 200.0f), mColor(0, 0, 0, 64) {
    lumacore::setClass(this, lumacore::kClassId< ShadowSurfaceOval >);
    mModelData = MR::getModelData("ShadowVolumeSphere");
}

void ShadowSurfaceOval::setColor(Color8 color) {
    mColor.set(color);
}

void ShadowSurfaceOval::setAlpha(u8 alpha) {
    mColor.a = alpha;
}

void ShadowSurfaceOval::setSize(const Vec3f& pSize) {
    mSize = pSize;
}

void ShadowSurfaceOval::draw() const {
    MtxPtr baseMtx;
    ShadowController* controller = getController();
    baseMtx = controller->mHostMtx;

    if (!controller->isProjected() || !controller->isDraw()) {
        return;
    }

    beginDrawObject();
    Vec3f size(mSize / 100.0f);
    if (controller->isFollowHostScale()) {
        size *= controller->getHost()->mScale;
    }

    Vec3f pos, normal;
    controller->getProjectionPos(&pos);
    controller->getProjectionNormal(&normal);
    ShadowSurfaceDrawInit::sendColor(mColor);
    Pos3f mtx;
    mtx.setInline(baseMtx);
    MR::preScaleMtx(mtx, size);
    if (Frame::paths().of(RenderPath::Group_SiteShadows) == RenderPath::Path_New) {
        // One draw, the edge's fade in the program (shadow_oval.hlsl): the direction the flattening collapses, in the
        // model's space, is the inverse of its turn and scale applied to the surface's normal.
        Pos3f inverse;
        NebulaMtxInverse(mtx.toMtxPtr(), inverse.toMtxPtr());
        Vec3f kernel(inverse[0][0] * normal.x + inverse[0][1] * normal.y + inverse[0][2] * normal.z,
                     inverse[1][0] * normal.x + inverse[1][1] * normal.y + inverse[1][2] * normal.z,
                     inverse[2][0] * normal.x + inverse[2][1] * normal.y + inverse[2][2] * normal.z);
        MR::normalizeOrZero(&kernel);
        MR::flattenMtx(mtx, normal);
        mtx.setTrans(pos);
        SiteMaterial material(ShadowSurfaceDrawInit::material());
        material.setShader(NEBULA_SHADER_SHADOW_OVAL);
        material.constants[4] = kernel.x;
        material.constants[5] = kernel.y;
        material.constants[6] = kernel.z;
        TypedDraw site(material, mtx.toMtxPtr(), TypedDraw::cGameCamera);
        site.drawModelFile(mModelData);
        ShadowSurfaceDrawInit::sendColor(Color8(128));
        return;
    }
    MR::flattenMtx(mtx, normal);
    mtx.setTrans(pos);
    TypedDraw site(ShadowSurfaceDrawInit::material(), mtx.toMtxPtr(), TypedDraw::cGameCamera);
    site.drawModelFile(mModelData);
    MR::preScaleMtx(mtx, 0.9f);
    site.setWorld(mtx.toMtxPtr());
    site.drawModelFile(mModelData);
    MR::preScaleMtx(mtx.toMtxPtr(), 0.9f);
    site.setWorld(mtx.toMtxPtr());
    site.drawModelFile(mModelData);
    ShadowSurfaceDrawInit::sendColor(Color8(128));
}
