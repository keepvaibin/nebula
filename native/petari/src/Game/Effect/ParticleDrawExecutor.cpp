#include "Game/Effect/ParticleDrawExecutor.hpp"
#include "Game/System/DisplayShape.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Effect/EffectSystem.hpp"
#include "Game/NameObj/NameObjAdaptor.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Particle/EmitterManager.hpp"
#include "Game/Particle/ParticleDraw.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Camera/CameraContext.hpp"
#include "Game/System/LumaViewport.hpp"

namespace {
    // The scene owns the adaptor.
    void connectPass(const char* pName, const MR::FunctorBase& rDraw, int drawType) {
        NameObjAdaptor* pAdaptor = new NameObjAdaptor(pName);
        pAdaptor->connectToDraw(rDraw);
        MR::connectToScene(pAdaptor, -1, -1, -1, drawType);
    }
};  // namespace

ParticleDrawExecutor::ParticleDrawExecutor(const EffectSystem* pSystem, bool connect) : mHost(pSystem), mSceneDepth(nullptr), mSceneDepthFrame(0xFFFFFFFFu) {
    if (connect) {
        mSceneDepth = ImageEffectLocalUtil::createFrameKey();
        mSceneDepth->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_NEAREST, NEBULA_FILTER_NEAREST);
        connectToScene();
    }
}

// The depth of the scene as it stands before its effects, for their soft edges: copied where an effect is there to read
// it and the effects' light is on.
void ParticleDrawExecutor::copySceneDepth() const {
    if (mSceneDepth == nullptr || !Frame::effectLight()) {
        return;
    }
    for (u32 group = 0; group < 6; group++) {
        if (mHost->mEmitterManager->pEmtrUseList[group].mpFirst != nullptr) {
            Frame::copyDepth(mSceneDepth->image());
            mSceneDepthFrame = NebulaFrameClock::count();
            return;
        }
    }
}

void ParticleDrawExecutor::drawInScene(const Pos3f& rViewMtx, u32 group) const {
    ParticleCamera drawInfo(rViewMtx);
    ParticleMaterial::sceneDepth(mSceneDepthFrame == NebulaFrameClock::count() ? mSceneDepth : nullptr);
    mHost->mEmitterManager->draw(&drawInfo, group);
    ParticleMaterial::sceneDepth(nullptr);
}

void ParticleDrawExecutor::draw3D() const {
    copySceneDepth();
    drawWithViewMtx3D(MR::getCameraViewMtx());
}

void ParticleDrawExecutor::draw2D() const {
    Pos3f cameraMtx;
    cameraMtx.identity();
    ParticleCamera drawInfo(cameraMtx.toMtxPtr());

    // The pane effects' space: the screen's units, grown with the layouts' canvas on a picture narrower than 16:9, so an
    // effect is as large against its pane as at 16:9 (LayoutManager::copyPaneMtxRef places them).
    const f32 width = DisplayShape::effectHalfWidth(MR::getDisplay());
    const f32 height = DisplayShape::effectHalfHeight(MR::getDisplay());

    Mtx44 projection;
    NebulaMtxOrtho(projection, height, -height, -width, width, -1000.0f, 1000.0f);
    MR::useOrthographic(projection);
    NebulaMtxLightOrtho(drawInfo.mPrjMtx, height, -height, -width, width, 0.5f, 0.5f, 0.5f, 0.5f);
    mHost->mEmitterManager->draw(&drawInfo, 6);
    mHost->mEmitterManager->draw(&drawInfo, 7);
}

void ParticleDrawExecutor::drawIndirect() const {
    ParticleCamera drawInfo(ModelSys::getViewMtx(), MR::getRenderFovy(), MR::getAspect());
    if (luma::viewport::lensShifted()) {
        // Where a world place lies on the screen, under a view's lens shift.
        drawInfo.mPrjMtx[0][2] -= 0.5f * CameraContext::sViewShiftX;
        drawInfo.mPrjMtx[1][2] += 0.5f * CameraContext::sViewShiftY;
    }
    mHost->mEmitterManager->draw(&drawInfo, 2);
}

void ParticleDrawExecutor::drawAfterIndirect() const {
    drawWithViewMtxAfterIndirect(MR::getCameraViewMtx());
}

void ParticleDrawExecutor::drawFor2DModel() const {
    ParticleCamera drawInfo(ModelSys::getViewMtx());
    mHost->mEmitterManager->draw(&drawInfo, 8);
}

void ParticleDrawExecutor::drawForBloomEffect() const {
    drawWithViewMtxForBloomEffect(MR::getCameraViewMtx());
}

void ParticleDrawExecutor::drawAfterImageEffect() const {
    drawWithViewMtxAfterImageEffect(MR::getCameraViewMtx());
}

void ParticleDrawExecutor::drawWithViewMtx3D(const Pos3f& rViewMtx) const {
    drawInScene(rViewMtx, 0);
    drawInScene(rViewMtx, 1);
}

void ParticleDrawExecutor::drawWithViewMtxAfterIndirect(const Pos3f& rViewMtx) const {
    drawInScene(rViewMtx, 3);
}

void ParticleDrawExecutor::drawWithViewMtxForBloomEffect(const Pos3f& rViewMtx) const {
    drawInScene(rViewMtx, 4);
}

void ParticleDrawExecutor::drawWithViewMtxAfterImageEffect(const Pos3f& rViewMtx) const {
    drawInScene(rViewMtx, 5);
}

void ParticleDrawExecutor::connectToScene() {
    ::connectPass("3Dパーティクル", MR::Functor(this, &ParticleDrawExecutor::draw3D), MR::DrawType_EffectDraw3D);
    ::connectPass("2Dパーティクル", MR::Functor(this, &ParticleDrawExecutor::draw2D), MR::DrawType_EffectDraw2D);
    ::connectPass("インダイレクトパーティクル", MR::Functor(this, &ParticleDrawExecutor::drawIndirect), MR::DrawType_EffectDrawIndirect);
    ::connectPass("インダイレクト後パーティクル", MR::Functor(this, &ParticleDrawExecutor::drawAfterIndirect),
                  MR::DrawType_EffectDrawAfterIndirect);
    ::connectPass("2Dモデル用パーティクル", MR::Functor(this, &ParticleDrawExecutor::drawFor2DModel), MR::DrawType_EffectDrawFor2DModel);
    ::connectPass("ブルーム用パーティクル", MR::Functor(this, &ParticleDrawExecutor::drawForBloomEffect), MR::DrawType_EffectDrawForBloomEffect);
    ::connectPass("イメージエフェクト後パーティクル", MR::Functor(this, &ParticleDrawExecutor::drawAfterImageEffect),
                  MR::DrawType_EffectDrawAfterImageEffect);
}
