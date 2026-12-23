#include "Game/LiveActor/VolumeModelDrawer.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/PlayerUtil.hpp"

VolumeModelDrawInit::VolumeModelDrawInit() : NameObj("ボリュームモデル描画初期化") {
    lumacore::setClass(this, lumacore::kClassId< VolumeModelDrawInit >);
}

VolumeModelDrawer::VolumeModelDrawer(const char* pName, const char* pFileName, MtxPtr mtx)
    : NameObj(pName), mMtx(), mModelData(), mColor(0xFF, 0xA9, 0, 0xFF) {
    lumacore::setClass(this, lumacore::kClassId< VolumeModelDrawer >);
    MR::createSceneObj(SceneObj_VolumeModelDrawInit);
    mMtx = mtx;
    mModelData = (ModelData*)MR::createAndAddResourceHolder(pFileName)->mModelResTable->getRes(pFileName);
    mBeamKnown = false;
    mReach = false;
    f32 least[3] = {1e30f, 1e30f, 1e30f}, most[3] = {-1e30f, -1e30f, -1e30f};
    for (u32 i = 0; i < mModelData->getMeshCount(); i++) {
        const NebulaModelMesh* pMesh = mModelData->getMeshAt(i)->mFile;
        for (u32 c = 0; c < 3u; c++) {
            least[c] = pMesh->min[c] < least[c] ? pMesh->min[c] : least[c];
            most[c] = pMesh->max[c] > most[c] ? pMesh->max[c] : most[c];
        }
    }
    if (mModelData->getMeshCount() != 0 && ScreenLens::beamFrame(least, most, mBeam)) {
        for (u32 i = 0; i < mModelData->getMeshCount(); i++) {
            const NebulaModelMesh* pMesh = mModelData->getMeshAt(i)->mFile;
            ScreenLens::beamRadii(reinterpret_cast< const f32* >(mModelData->at(pMesh->positions_at)), pMesh->vertex_count, mBeam);
        }
        mBeamKnown = mBeam.radiusFrom > 0.0f || mBeam.radiusTo > 0.0f;
    }
}

// A glow on whatever stands inside the model's shape: its back faces behind a surface mark the pixel, its front faces
// behind one unmark it, so what stays marked has the surface between them. The colour goes on at its alpha squared, each
// pixel once.
void VolumeModelDrawer::draw() const {
    // An enhanced picture that takes the lens lights the beam in the air and on what stands in it (ScreenLens.hpp,
    // hdr_lens.hlsli), with no stencil volume. The traced picture traces a lamp's beam that shines down itself, its draws
    // giving way to it (rt_glue.cpp rt_light_volumes): those it draws as the console did, for the tracer to find; one that
    // runs across the ground goes to the lens too. A picture that takes no lens gets the console's volumes (beamStencil).
    const u32 look = NebulaHost::option(NEBULA_OPTION_LOOK);
    if (look != 0u && mBeamKnown && !mReach) {
        const Vec3f* pGravity = MR::getPlayerGravity();
        const f32 up[3] = {pGravity != nullptr ? -pGravity->x : 0.0f, pGravity != nullptr ? -pGravity->y : 0.0f, pGravity != nullptr ? -pGravity->z : 0.0f};
        const bool across = ScreenLens::beamAcross(mBeam, mMtx, up);
        if (!ScreenLens::beamStencil(look, across, GameLightSignal::pictureTakes())) {
            const u32 strength = mColor.a;
            ScreenLens::addBeam(ScreenLens::record(), MR::getCameraInvViewMtx().mMtx, mMtx, mBeam, mColor.r, mColor.g, mColor.b,
                                static_cast< u8 >(strength * strength / 255));
            return;
        }
    }

    MR::loadProjectionMtx();

    const u32 strength = mColor.a;
    NebulaColor8 color = mColor;
    color.a = static_cast< u8 >(strength * strength / 255);
    SiteMaterial material;
    MR::initShadowVolumeMaterial(material, color);

    material.mState.cull = NEBULA_CULL_NONE;
    material.setDepth(false, NEBULA_COMPARE_ALWAYS, false);
    material.setStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_ZERO);
    TypedDraw site(material, mMtx, TypedDraw::cGameCamera);
    if (mReach) {
        site.setReach();
    }
    site.drawModelFile(mModelData);

    material.setDepth(true, NEBULA_COMPARE_GEQUAL, false);
    material.mState.cull = NEBULA_CULL_FRONT;
    material.setStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_ADD);
    site.setMaterial(material);
    site.drawModelFile(mModelData);
    material.mState.cull = NEBULA_CULL_BACK;
    material.setStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_ZERO);
    site.setMaterial(material);
    site.drawModelFile(mModelData);

    material.mState.cull = NEBULA_CULL_NONE;
    material.setDepth(false, NEBULA_COMPARE_ALWAYS, false);
    material.mState.color_write = 1;
    material.setBlend(NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_ONE);
    material.setStencil(NEBULA_STENCIL_IF_SET, NEBULA_STENCIL_ZERO);
    site.setMaterial(material);
    site.drawModelFile(mModelData);
}
