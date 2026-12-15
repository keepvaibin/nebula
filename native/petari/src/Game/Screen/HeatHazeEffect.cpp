#include "Game/Screen/HeatHazeEffect.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/LiveActor/ModelManager.hpp"
#include "Game/Render/Model.hpp"
#include "Game/AreaObj/HazeCube.hpp"
#include "Game/Util/AreaObjUtil.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"

HeatHazeEffect::HeatHazeEffect(const char* pName) : LiveActor(pName), mHazeDistance(1500.0f) {
    lumacore::setClass(this, lumacore::kClassId< HeatHazeEffect >);
}

void HeatHazeEffect::appear() {
    LiveActor::appear();
    MR::startBtk(this, "ShimmerBoard");
}

// The board in the eye's space, mHazeDistance in front of the camera, facing it: its model takes no view
// (ModelFlag_NoView), so each picture draws it at that picture's camera, a mirror's or one between two steps included.
// mPosition stays the board's place in the world, for the game's reads.
void HeatHazeEffect::calcAndSetBaseMtx() {
    Mtx base;
    NebulaMtxIdentity(base);
    base[2][3] = -mHazeDistance;
    MR::setBaseTRMtx(this, base);
}

// The enhanced and traced pictures shimmer their own light behind the board (ScreenLens.hpp): the board is not entered
// into the indirect list, which would copy the frame for it.
void HeatHazeEffect::calcViewAndEntry() {
    if (!ScreenLens::heatHazeBoard(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        if (!MR::isDead(this)) {
            ScreenLens::haze(ScreenLens::record(), mHazeDistance);
        }
        return;
    }
    LiveActor::calcViewAndEntry();
}

void HeatHazeEffect::control() {
    const Pos3f& rCameraMtx = MR::getCameraInvViewMtx();
    Vec3f direction;
    rCameraMtx.getZDir(direction);
    direction.negate();
    direction.mult(mHazeDistance);
    rCameraMtx.getTrans(mPosition);
    mPosition.add(direction);
    rCameraMtx.getEuler(mRotation);
    mRotation.mult(180.0f / PI);
    mScale.setAll< f32 >(mHazeDistance / 1000.0f);
}

HeatHazeDirector::HeatHazeDirector(const char* pName) : NameObj(pName) {
    lumacore::setClass(this, lumacore::kClassId< HeatHazeDirector >);
}

void HeatHazeEffect::init(const TableIter& /*rIter*/) {
    initModelManagerWithAnm("ShimmerBoard", nullptr, false);
    mModelManager->getModel()->onFlag(ModelFlag_NoView);
    MR::connectToSceneIndirectMapObj(this);
    MR::invalidateClipping(this);
    makeActorDead();
}

void HeatHazeDirector::init(const TableIter& /*rIter*/) {
    mEffect = new HeatHazeEffect("陽炎");
    mEffect->initWithoutIter();

    MR::connectToSceneMapObjMovement(this);
}

void HeatHazeDirector::movement() {
    HazeCube* pHazeCube = static_cast< HazeCube* >(MR::getAreaObj("HazeCube", *MR::getPlayerPos()));

    if (pHazeCube != nullptr) {
        if (MR::isDead(mEffect)) {
            mEffect->mHazeDistance = pHazeCube->mDistance;
            mEffect->appear();
        }
    } else if (!MR::isDead(mEffect)) {
        mEffect->kill();
    }
}
