#include "Game/Util/CameraUtil.hpp"
#include "Game/LiveActor/ShadowSurfaceDrawer.hpp"
#include "Game/LiveActor/ShadowController.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/IndexPatterns.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/LumaCore.hpp"

ShadowSurfaceDrawInit::ShadowSurfaceDrawInit(const char* pName) : NameObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< ShadowSurfaceDrawInit >);
    MR::registerPreDrawFunction(MR::Functor(&ShadowSurfaceDrawInit::initDraw), MR::DrawType_ShadowSurface);

    // The vertices and triangles the old path writes at every draw, the same numbers (P-181).
    VertexPC* pVertices;
    u32* pIndices;
    const u32 rim = cCircleSegments + 2;
    mCircle.initIndexed(rim, IndexPatterns::indexCount(IndexPatterns::Kind_Fan, rim), &pVertices, &pIndices);
    const f32 step = 6.2831855f / static_cast< f32 >(cCircleSegments);
    *pVertices++ = {0.0f, 0.0f, 0.0f, Rgba8(0x80)};
    for (u32 i = 0; i <= cCircleSegments; i++) {
        const f32 angle = step * static_cast< f32 >(i);
        *pVertices++ = {MR::cos(angle), MR::sin(angle), 0.0f, Rgba8(0x80)};
    }
    IndexPatterns::write(IndexPatterns::Kind_Fan, rim, pIndices);
    mCircle.send();

    for (u32 arrangement = 0; arrangement < 8; arrangement++) {
        const f32 sideDot = (arrangement & 1) != 0 ? 1.0f : -1.0f;
        const f32 upDot = (arrangement & 2) != 0 ? 1.0f : -1.0f;
        const f32 frontDot = (arrangement & 4) != 0 ? 1.0f : -1.0f;
        mBoxes[arrangement].initIndexed(12, IndexPatterns::indexCount(IndexPatterns::Kind_Quads, 12), &pVertices, &pIndices);
        const VertexPC faces[12] = {
            {sideDot, -sideDot, -1.0f, Rgba8(0x80)},   {sideDot, -sideDot, 1.0f, Rgba8(0x80)},
            {sideDot, sideDot, 1.0f, Rgba8(0x80)},     {sideDot, sideDot, -1.0f, Rgba8(0x80)},
            {-1.0f, upDot, -upDot, Rgba8(0x80)},       {1.0f, upDot, -upDot, Rgba8(0x80)},
            {1.0f, upDot, upDot, Rgba8(0x80)},         {-1.0f, upDot, upDot, Rgba8(0x80)},
            {-frontDot, -1.0f, frontDot, Rgba8(0x80)}, {-frontDot, 1.0f, frontDot, Rgba8(0x80)},
            {frontDot, 1.0f, frontDot, Rgba8(0x80)},   {frontDot, -1.0f, frontDot, Rgba8(0x80)},
        };
        for (u32 v = 0; v < 12; v++) {
            pVertices[v] = faces[v];
        }
        IndexPatterns::write(IndexPatterns::Kind_Quads, 12, pIndices);
        mBoxes[arrangement].send();
    }
}

const SiteMesh< VertexPC >& ShadowSurfaceDrawInit::circle() {
    return MR::getSceneObj< ShadowSurfaceDrawInit >(SceneObj_ShadowSurfaceDrawInit)->mCircle;
}

const SiteMesh< VertexPC >& ShadowSurfaceDrawInit::box(u32 arrangement) {
    return MR::getSceneObj< ShadowSurfaceDrawInit >(SceneObj_ShadowSurfaceDrawInit)->mBoxes[arrangement & 7];
}

namespace {
    // The shadow surface's material of a writer of lists (G3.6: each its own, Frame::local).
    struct SurfaceState {
        SiteMaterial mSurface;
    };

    SurfaceState& drawerState() {
        return Frame::local< SurfaceState >(Frame::Local_ShadowSurface);
    }
}

void ShadowSurfaceDrawInit::sendColor(const Color8& rColor) {
    SurfaceState& rLocal = drawerState();
    rLocal.mSurface.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_LEQUAL, false, NEBULA_CULL_BACK);
    rLocal.mSurface.mState.color_write = 1;
    rLocal.mSurface.mState.alpha_write = 1;
    rLocal.mSurface.setColor(0, rColor.r, rColor.g, rColor.b, rColor.a);
}

const SiteMaterial& ShadowSurfaceDrawInit::material() {
    SurfaceState& rLocal = drawerState();
    return rLocal.mSurface;
}

void ShadowSurfaceDrawInit::initDraw() {
    MR::loadProjectionMtx();
    sendColor(Color8(0x80u));
}

ShadowSurfaceDrawer::ShadowSurfaceDrawer(const char* pName) : ShadowDrawer(pName) {
    lumacore::setClass(this, lumacore::kClassId< ShadowSurfaceDrawer >);
    MR::createSceneObj(SceneObj_ShadowSurfaceDrawInit);
    MR::connectToScene(this, MR::MovementType_None, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_ShadowSurface);
}

void ShadowSurfaceDrawer::calcDrawAnchor(Vec3f* pOut) const {
    getController()->getProjectionPos(pOut);
}

ShadowSurfaceDrawInit::~ShadowSurfaceDrawInit() {
}
