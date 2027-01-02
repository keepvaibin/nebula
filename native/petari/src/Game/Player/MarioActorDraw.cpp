#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Animation/XanimeCore.hpp"
#include "Game/Screen/ScreenLens.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/LiveActor/MaterialUpdater.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/LiveActor/ModelManager.hpp"
#include "Game/MapObj/CollectCounter.hpp"
#include "Game/MapObj/IceStep.hpp"
#include "Game/Player/DrawAdaptor.hpp"
#include "Game/Player/JetTurtleShadow.hpp"
#include "Game/Player/PlayerModel.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Player/DarkMask.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include <nebula_module.h>
#include "Game/Player/MarioAnimator.hpp"
#include "Game/Player/MarioParts.hpp"
#include "Game/Player/MarioState.hpp"
#include "Game/Player/ModelHolder.hpp"
#include "Game/Player/TornadoMario.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/System/LumaDrawInst.hpp"
#include <initializer_list>
#include "Game/Util/ActorShadowUtil.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Render/LookChoices.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/FixedPosition.hpp"
#include "Game/Util/FootPrint.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/Material.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Util/StringUtil.hpp"

namespace MR {
    void showMaterial(Model*, const char*);
};  // namespace MR

void MarioActor::initDrawAndModel() {
    mNumModPowerUps = NebulaMods::powerUpCount();
    mModels = new PlayerModel*[6 + mNumModPowerUps]();
    if (mNumModPowerUps > 0) {
        mModPowerUpModels = new ModelHolder*[mNumModPowerUps]();
    }

    mShadowDrawer = new DrawAdaptor(MR::Functor(this, &MarioActor::drawShadow), MR::DrawType_AlphaShadow);
    // The scene holds each drawer (a NameObj). The screen's own (wipe, blur, the indirect pass) are the scene's
    // player's.
    new DrawAdaptor(MR::Functor(this, &MarioActor::drawSilhouette), MR::DrawType_PlayerSilhouette);
    if (!mExtra) {
        new DrawAdaptor(MR::Functor(this, &MarioActor::drawPreWipe), MR::DrawType_CometScreenFilter);
        new DrawAdaptor(MR::Functor(this, &MarioActor::drawScreenBlend), MR::DrawType_CenterScreenBlur);
        new DrawAdaptor(MR::Functor(this, &MarioActor::drawIndirect), MR::DrawType_PlayerIndirect);

        // MarioAnime's material animations are bound to this player's model, also when a ghost's model used the
        // archive first or the other player's did before a restart of the same stage. An extra player is the same
        // brother: the scene's player bound them.
        ResourceHolder* const pPlayerHolder = MR::createAndAddResourceHolder(gIsLuigi ? "Luigi" : "Mario");
        MR::createAndAddResourceHolder("MarioAnime")
            ->bindMaterialAnimations(static_cast< ModelData* >(pPlayerHolder->mModelResTable->getRes(gIsLuigi ? "luigi" : "mario")));
    }

    if (gIsLuigi) {
        initModelManagerWithAnm("Luigi", "MarioAnime", true);
    } else {
        initModelManagerWithAnm("Mario", "MarioAnime", true);
    }

    PlayerModel* baseModel = static_cast< PlayerModel* >(MR::getModel(this));
    baseModel->initExtraPoses(2 * PlayerModel::cPoseViews);

    MR::initMaterialFog(this, true);
    MR::prepareMaterials(this);

    mModels[0] = baseModel;
    mBeeModel = nullptr;
    mIceModel = nullptr;
    mIceSteps = nullptr;
    mInvincibleModel = nullptr;
    mHopperModel = nullptr;
    mBoneModel = nullptr;
    mTornadoMario = nullptr;
    initFireBall();

    initBeeMario();
    initIceMario();
    initInvincibleMario();
    initHopperMario();
    initTeresaMario();
    initBoneMario();
    initTornadoMario();
    initModPowerUpModels();
    initBlur();

    mCurrModel = 0;
    mDisplayModel = 0;
    initShadow();
    initHand();

    initFace();

    mFogRate = 0.0f;

    swapTextureInit();
    createRainbowMesh();

    {
        NebulaArena::CurrentScope restorer(Arenas::scene());
        mBlurTexture = GameTexture::createTarget(0.2f, 0.14f);

        for (u32 i = 0; i < 2; i++) {
            mMaskTextures[i] = new GameTexture(8, 8, NEBULA_TEXTURE_LINEAR_LA8);
            mMaskTextures[i]->setSampling(1, 1, 0, 0);
        }
        mWallShadeTexture = new GameTexture(8, 8, NEBULA_TEXTURE_LINEAR_LA8);
        mWallShadeTexture->setSampling(1, 1, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
        // The dark mask's tile, point-sampled and repeated over the mask's box.
        mDarkMaskTexture = new GameTexture(DarkMask::cSize, DarkMask::cSize, NEBULA_TEXTURE_LINEAR_LA8);
        mDarkMaskTexture->setSampling(1, 1, NEBULA_FILTER_NEAREST, NEBULA_FILTER_NEAREST);
        makeDarkMaskTexture();

        mMaskIndex = 0;
        updateRandomTexture(1000.0f);
        updateRandomTexture(1000.0f);
    }

    initScreenBox();
    MR::startBtp(this, "ElementEnd");
}

void MarioActor::initBeeMario() {
    PlayerModel* model;
    const char* modelName;
    const char* archiveName;
    if (gIsLuigi) {
        modelName = "BeeLuigi";
        archiveName = "BeeLuigi";
    } else {
        modelName = "BeeMario";
        archiveName = "BeeMario";
    }

    MR::createAndAddResourceHolder(archiveName);

    mBeeModel = new ModelHolder(modelName, true);
    mBeeModel->initWithoutIter();

    model = static_cast< PlayerModel* >(MR::getModel(mBeeModel));
    model->copyExtraPoses(mModels[0]);

    MR::initMaterialFog(mBeeModel, true);
    MR::prepareMaterials(mBeeModel);

    mModels[2] = model;
    mBeeModel->kill();
    MR::hideModel(mBeeModel);
    mBeeFur = MR::initFurPlayer(mBeeModel);
    MR::hideJoint(mBeeModel, "Face0");

    mBeeWing = new MarioParts(this, "B-WING", "BeeMarioWing", false, nullptr, nullptr);
    mBeeWing->initWithoutIter();

    mBeeWing->initFixedPosition(mSpine2Mtx.toMtxPtr(), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 0.0f));
    mBeeWing->makeActorDead();

    mBeeWingAnim = 0;
}

void MarioActor::initHopperMario() {
    PlayerModel* model;
    const char* modelName;
    const char* archiveName;
    if (gIsLuigi) {
        modelName = "HopperLuigi";
        archiveName = "HopperLuigi";
    } else {
        modelName = "HopperMario";
        archiveName = "HopperMario";
    }

    MR::createAndAddResourceHolder(archiveName);

    mHopperModel = new ModelHolder(modelName, true);
    mHopperModel->initWithoutIter();

    model = static_cast< PlayerModel* >(MR::getModel(mHopperModel));
    model->copyExtraPoses(mModels[0]);

    MR::initMaterialFog(mHopperModel, true);
    MR::prepareMaterials(mHopperModel);

    mModels[5] = model;
    mHopperModel->kill();
    MR::hideModel(mHopperModel);
    MR::hideJoint(mHopperModel, "Face0");
}

void MarioActor::initIceMario() {
    PlayerModel* model;
    const char* modelName;
    const char* archiveName;
    if (gIsLuigi) {
        modelName = "IceLuigi";
        archiveName = "IceLuigi";
    } else {
        modelName = "IceMario";
        archiveName = "IceMario";
    }

    MR::createAndAddResourceHolder(archiveName);

    mIceModel = new ModelHolder(modelName, true);
    mIceModel->initWithoutIter();

    model = static_cast< PlayerModel* >(MR::getModel(mIceModel));
    model->copyExtraPoses(mModels[0]);
    model->copyAnmMtxBuffer(mModels[0]);

    MR::initMaterialFog(mIceModel, true);
    MR::prepareMaterials(mIceModel);

    mModels[3] = model;
    mIceModel->kill();
    MR::hideModel(mIceModel);

    mIceSteps = new IceStep*[cIceStepNum];
    for (u32 i = 0; i < cIceStepNum; i++) {
        mIceSteps[i] = new IceStep("アイス床");
        mIceSteps[i]->initWithoutIter();
        mIceSteps[i]->kill();
    }

    mIceStepIndex = 0;
}

void MarioActor::initInvincibleMario() {
    PlayerModel* model;
    const char* modelName;
    const char* archiveName;
    if (gIsLuigi) {
        modelName = "InvincibleLuigi";
        archiveName = "InvincibleLuigi";
    } else {
        modelName = "InvincibleMario";
        archiveName = "InvincibleMario";
    }

    MR::createAndAddResourceHolder(archiveName);

    mInvincibleModel = new ModelHolder(modelName, true);
    mInvincibleModel->initWithoutIter();

    model = static_cast< PlayerModel* >(MR::getModel(mInvincibleModel));
    model->copyExtraPoses(mModels[0]);
    model->copyAnmMtxBuffer(mModels[0]);

    MR::initMaterialFog(mInvincibleModel, true);
    MR::prepareMaterials(mInvincibleModel);

    mModels[4] = model;
    mInvincibleModel->kill();
    MR::hideModel(mInvincibleModel);
    MR::startBrk(mInvincibleModel, "InvincibleMario");
}

void MarioActor::initTeresaMario() {
    const char* modelName = gIsLuigi ? "TeresaLuigi" : "TeresaMario";
    mTeresaModel = new MarioParts(this, "テレサの皮", modelName, nullptr);
    if (gIsLuigi) {
        mTeresaModel->mEffectName = "TeresaMario";
    }

    mTeresaModel->initWithoutIter();
    mTeresaModel->kill();

    mTeresaModel->initFixedPosition(Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 0.0f), nullptr);

    mTeresaAlpha = 0.0f;
    mTeresaTilt = 0.0f;
    mTeresaBlinkTimer = 0;

    MR::initShadowVolumeSphere(mTeresaModel, 90.0f);
    initTeresaMarioAnimation();
}

void MarioActor::initTornadoMario() {
    const char* modelName = gIsLuigi ? "LuigiTornado" : "MarioTornado";
    mTornadoMario = new TornadoMario(modelName);
    mTornadoMario->initWithoutIter();
    mTornadoEnd = 0;
}

void MarioActor::initBoneMario() {
    const char* modelName = gIsLuigi ? "BoneLuigi" : "BoneMario";

    mBoneModel = new ModelHolder(modelName, true);
    mBoneModel->initWithoutIter();

    PlayerModel* model = static_cast< PlayerModel* >(MR::getModel(mBoneModel));
    model->copyExtraPoses(mModels[0]);

    MR::initMaterialFog(mBoneModel, true);
    MR::prepareMaterials(mBoneModel);

    mModels[1] = model;
    mBoneModel->kill();
    MR::hideModel(mBoneModel);
}

namespace {
    void showWholeModel(ModelHolder* pHolder, bool show) {
        if (pHolder != nullptr) {
            Model* pModel = MR::getModel(pHolder);
            MR::showJointAndChildrenOn(pModel, pModel->mModelData->getJointAt(0), show);
        }
    }
}  // namespace

// show_joint on the player: each of his body models with the joint, and the face and hand models with the joint
// they hang from.
void MarioActor::showJointByPlugin(const char* pName, bool show) {
    for (s32 i = 0; i < 6 + mNumModPowerUps; i++) {
        PlayerModel* model = mModels[i];
        if (model == nullptr) {
            continue;
        }
        const s32 idx = model->mModelData->findJoint(pName);
        if (idx < 0) {
            continue;
        }
        Joint* pTop = model->mModelData->getJointAt(static_cast< u32 >(idx));
        MR::showJointAndChildrenOn(model, pTop, show);
        if (i != 0) {
            continue;
        }
        if (MR::isJointUnder(pTop, MR::getJoint(model, "Face0"))) {
            showWholeModel(mFaceModel, show);
        }
        if (MR::isJointUnder(pTop, MR::getJoint(model, "HandL0"))) {
            showWholeModel(mHandL, show);
            showWholeModel(mInvincibleHandL, show);
            showWholeModel(mIceHandL, show);
        }
        if (MR::isJointUnder(pTop, MR::getJoint(model, "HandR0"))) {
            showWholeModel(mHandR, show);
            showWholeModel(mInvincibleHandR, show);
            showWholeModel(mIceHandR, show);
        }
    }
}

void MarioActor::initModPowerUpModels() {
    for (s32 i = 0; i < mNumModPowerUps; i++) {
        const char* pName = NebulaMods::powerUpModel(i);
        if (pName == nullptr) {
            continue;
        }
        if (!MR::isExistObjectOrLayoutArchive(pName)) {
            continue;
        }
        MR::createAndAddResourceHolder(pName);
        ModelHolder* pHolder = new ModelHolder(pName, true);
        pHolder->initWithoutIter();
        PlayerModel* pModel = static_cast< PlayerModel* >(MR::getModel(pHolder));
        pModel->copyExtraPoses(mModels[0]);
        pModel->copyAnmMtxBuffer(mModels[0]);
        MR::initMaterialFog(pHolder, true);
        MR::prepareMaterials(pHolder);
        mModels[6 + i] = pModel;
        mModPowerUpModels[i] = pHolder;
        pHolder->kill();
        MR::hideModel(pHolder);
    }
}

void MarioActor::changeDisplayMode(u8 mode) {
    mCurrModel = mode;
    mMarioAnim->mXanimePlayer->setModel(mModels[mCurrModel]);
    mMarioAnim->mXanimePlayerUpper->setModel(mModels[mCurrModel]);

    mModelManager->mMaterialUpdater->mModel = mModels[mCurrModel];

    if (mTakingFixedPos != nullptr) {
        MtxPtr handMtx = MR::getJointMtx(this, "HandR");
        mTakingFixedPos->setBaseMtx(handMtx);
    }

    MtxPtr handMtx = MR::getJointMtx(this, "HandR");
    mSearchLightThrowPos->setBaseMtx(handMtx);
}

void MarioActor::calcViewAndEntry() {
    decideShadowMode();

    PlayerModel* model = getModel();
    model->mDrawPasses &= ~PlayerModel::Pass_BehindMark;
    model->swapDrawBuffer(PlayerModel::cPoseViews);
    getSimpleModel()->swapDrawBuffer(PlayerModel::cPoseViews);

    calcViewMainModel();
    calcViewSilhouetteModel();
    calcViewWallShadowModel();
    model->setDrawView(PlayerModel::View_Body);
    calcViewBlurModel();

    if (mFootPrint != nullptr) {
        calcViewFootPrint();
    }

    if (mMario->isStatusActive(MarioStatus_FpView)) {
        calc1stPersonView();
    } else {
        mLightTint.fade = NEBULA_ITEM_FADE_STEPS;
        calcFogLighting();
    }

    // A mod's hidden body (player.set_drawn): his attachments hidden each frame (the game shows new ones as they come:
    // a morph's wings, a taken shell), what leaves his hand shown at once, the rest when the body is drawn again.
    if ((mModHidden & kModHiddenBody) != 0) {
        const HitSensor* const pCarry = getCarrySensor();
        hideModAttached(pCarry != nullptr ? pCarry->mHost : nullptr);
        mModHidden |= kModHiddenAttached;
    } else if ((mModHidden & kModHiddenAttached) != 0) {
        mModHidden &= static_cast< u8 >(~kModHiddenAttached);
        showModAttached();
    }

    switch (mCurrModel) {
    case 0:
        swapTexture("EyeLid_v", static_cast< u8 >(mEyeLidFrame));
        break;
    case 2:
        swapTexture("EyeLid_v", static_cast< u8 >(mEyeLidFrame + 4));
        break;
    case 5:
        swapTexture("EyeLid_v", static_cast< u8 >(mEyeLidFrame + 8));
        break;
    default:
        break;
    }

    if (mShadowMode > 1) {
        calcViewReflectionModel();
    } else {
        mReflectSimpleAlpha = 0;
        mWaterReflectAlpha = 0;
    }

    calcViewSearchLight();

    if (mIceHandL != nullptr) {
        mIceHandL->updateMtx(mHandLMtx.toMtxPtr());
    }

    if (mIceHandR != nullptr) {
        mIceHandR->updateMtx(mHandRMtx.toMtxPtr());
    }

    mHandL->updateMtx(mHandLMtx.toMtxPtr());

    mHandR->updateMtx(mHandRMtx.toMtxPtr());

    if (mInvincibleHandL != nullptr) {
        mInvincibleHandL->updateMtx(mHandLMtx.toMtxPtr());
    }

    if (mInvincibleHandR != nullptr) {
        mInvincibleHandR->updateMtx(mHandRMtx.toMtxPtr());
    }

    mFaceModel->updateMtx(mFaceMtx.toMtxPtr());

    // A mod's drawn scale of him (draw.inst): on his body's poses and on what hangs from it, about his base, once all
    // are made. The body's own are the view's and the one behind a wall.
    if (!mFlag.mIsNoCalcView) {
        ModelPose* const pBody = model->mExtraPoses[model->mPoseBuffer];
        luma::draw::inst::playerScale(this, pBody, pBody->mBase);
        luma::draw::inst::playerScale(this, model->mExtraPoses[model->mPoseBuffer + 1], pBody->mBase);
        for (ModelHolder* const pPart : {mHandL, mHandR, mIceHandL, mIceHandR, mInvincibleHandL, mInvincibleHandR, mFaceModel}) {
            if (pPart != nullptr) {
                luma::draw::inst::playerScale(this, MR::getModel(pPart)->getDrawPose(), pBody->mBase);
            }
        }
    }

    updateDarkMask(0x96);
    updateDarkMask(0x96);

    if (MR::isDemoActive()) {
        mTrampleCounter->kill();
    }
}

void MarioActor::drawMarioModel() const {
    if (isAllHidden()) {
        return;
    }

    if (mTornadoMario != nullptr) {
        if (mMario->mMovementStates.tornado) {
            if (mMario->mTornadoTimer > 2) {
                return;
            }
        }

        if (!MR::isDead(mTornadoMario) &&
            (MR::isBckPlaying(mTornadoMario, "MarioTornadoEnd") || MR::isBckPlaying(mTornadoMario, "MarioTornadoLoop"))) {
            return;
        }
    }

    switch (mCurrModel) {
    case 3:
        return;
    default:
        break;
    }

    drawSpinInhibit();
    drawSphereMask();
    bool res = drawDarkMask();

    PlayerModel* model = mModels[mCurrModel];

    if (res) {
        model->mDrawPasses |= PlayerModel::Pass_OutsideDarkMask;
    }

    // A mod's colour of him (draw.inst) on the lights, while his body, hands and face are drawn.
    const luma::draw::inst::PlayerLight light(this);

    if (!mFlag.mIsHiddenModel) {
        model->mDrawPasses &= ~PlayerModel::Pass_BehindMark;
        if (mMario->isStatusActive(MarioStatus_FpView)) {
            if (mFpViewHidden) {
                return;
            }

            model->setDynamicList(LookChoices::fadesPlayerSolid(NebulaHost::option(NEBULA_OPTION_LOOK)) ? &mLightTint : &mAlphaTint);

            MR::showJoint(model, "HandR0");
            MR::showJoint(model, "HandL0");
            MR::showJoint(model, "Face0");
        } else {
            if (mCurrModel == 4) {
                model->setDynamicList(nullptr);
            } else {
                model->setDynamicList(&mLightTint);
            }
        }

        // Mario is in front of the wall's shadow: his pixels lose its mark.
        if (mBeeWallWalk != 0) {
            Frame::setPassStencil(NEBULA_STENCIL_ALWAYS, NEBULA_STENCIL_ZERO);
        }

        model->setDrawView(PlayerModel::View_Body);
        model->directDraw();
        model->mDrawPasses = 0;
    }

    if (mMario->isStatusActive(MarioStatus_FpView)) {
        MR::hideJoint(model, "HandR0");
        MR::hideJoint(model, "HandL0");
        MR::hideJoint(model, "Face0");
    }

    drawHand();

    if (!MR::isHiddenModel(mFaceModel) && !luma::draw::inst::playerPartHidden(this, "Face0")) {
        PlayerModel* cool = static_cast< PlayerModel* >(MR::getModel(mFaceModel));
        cool->setDynamicList(&mLightTint);
        cool->directDraw();
    }

    if (mBeeWallWalk != 0) {
        Frame::setPassStencil(NEBULA_STENCIL_OFF, NEBULA_STENCIL_KEEP);
    }

    // The dark mask has done its work.
    if (res) {
        MR::clearStencil();
        MR::loadViewMtx();
        MR::loadProjectionMtx();
    }
}

bool MarioActor::isAllHidden() const {
    bool hidden = false;
    if (mHidden || mMorphHidden || mHiddenByDemo || (mModHidden & kModHiddenBody) != 0) {
        hidden = true;
    }

    return hidden;
}

// The first of a model's four eyelid textures; texNo when it has none.
static u32 findEyeLidTexture(ModelData* pModelData, u32 textureNum, u32 texNo) {
    for (u32 i = 0; i < textureNum; i++) {
        if (MR::isEqualString(pModelData->getTextureName(i), "mario_eyeLid.0")) {
            return i;
        }
    }
    return texNo;
}

// The model's texture `texNo` + `k`'s image, or none (the eyelid stays as drawn) where the model has no texture there: a
// model without its eyelid texture takes the index the one before found, which can lie past its own textures (as Luigi).
static const void* eyeLidImage(ModelData* pModelData, u32 texNo, u32 k) {
    return texNo + k < pModelData->getTextureCount() ? MR::getModelTexture(pModelData, static_cast< int >(texNo + k))->mImage : nullptr;
}

// Each model's four eyelid pictures, read from that model's own textures (P-250: the bee's and the hopper's were written
// into a table sized for Mario's model). A model without its eyelid texture uses the index the one before found.
void MarioActor::swapTextureInit() {
    mEyeLidFrame = 0;
    mSwapImages = new const void*[12]();

    ModelData* actorData = MR::getModelData(this);
    u32 texNo = findEyeLidTexture(actorData, actorData->getTextureCount(), 0);
    mEyeLidTexBase = texNo;
    for (u32 k = 0; k < 4; k++) {
        mSwapImages[k] = eyeLidImage(actorData, texNo, k);
    }

    if (mBeeModel != nullptr) {
        ModelData* beeData = MR::getModelData(mBeeModel);
        texNo = findEyeLidTexture(beeData, beeData->getTextureCount(), texNo);
        for (u32 k = 0; k < 4; k++) {
            mSwapImages[4 + k] = eyeLidImage(beeData, texNo, k);
        }
    }

    if (mHopperModel != nullptr) {
        ModelData* hopperData = MR::getModelData(mHopperModel);
        texNo = findEyeLidTexture(hopperData, hopperData->getTextureCount(), texNo);
        for (u32 k = 0; k < 4; k++) {
            mSwapImages[8 + k] = eyeLidImage(hopperData, texNo, k);
        }
    }

    initBlink();
}

void MarioActor::initFace() {
    mFacePoseCount = 8;
    MR::hideJoint(mModels[0], "Face0");
    mFacePose = 0;

    if (gIsLuigi) {
        mFaceModel = new ModelHolder("LuigiFace", true);
    } else {
        mFaceModel = new ModelHolder("MarioFace", true);
    }

    MR::initMaterialFog(mFaceModel, true);
    MR::prepareMaterials(mFaceModel);

    MR::getModelData(mFaceModel)->useTexturesOf(MR::getModelData(this));

    for (u32 i = 0; i < mFacePoseCount; i++) {
        copyMaterial(MR::getModel(mFaceModel), MR::getJointIndex(this, "Face0"), i);
    }
}

void MarioActor::updateFace() {
    switch (mCurrModel) {
    case 1:
    case 3:
    case 4:
        MR::hideModel(mFaceModel);
        return;
    }

    if (mMario->isStatusActive(MarioStatus_FpView)) {
        MR::hideModel(mFaceModel);
        return;
    }

    if (MR::isHiddenModel(this) || isHidden() || mMario->mMovementStates.tornado || mDarkMaskOn) {
        MR::hideModel(mFaceModel);
        return;
    }

    MR::showModel(mFaceModel);

    Vec3f partsControl;
    if (mMarioAnim->mUpperRunning) {
        XanimePlayer* player = mMarioAnim->mXanimePlayerUpper;
        const s32 partsControlJoint = MR::getJointIndex(this, "PartsControl");
        player->getMainAnimationTrans(static_cast< u32 >(partsControlJoint), &partsControl);
    } else {
        XanimePlayer* player = mMarioAnim->mXanimePlayer;
        const s32 partsControlJoint = MR::getJointIndex(this, "PartsControl");
        player->getMainAnimationTrans(static_cast< u32 >(partsControlJoint), &partsControl);
    }

    mFacePose = MR::clamp(static_cast< s32 >(0.49f + partsControl.x / 10.0f), 0, mFacePoseCount - 1);

    for (u32 i = 0; i < mFacePoseCount; i++) {
        Joint* eyeJoint = MR::getJoint(mFaceModel, i + 1);
        if (mFacePose == i) {
            MR::showJoint(eyeJoint);
        } else {
            MR::hideJoint(eyeJoint);
        }
    }
}

void MarioActor::initBlur() {
    for (u32 i = 0; i < 2; i++) {
        for (u32 j = 0; j < cBlurPoseNum; j++) {
            Model::initPose(&mBlurPoses[i][j]);
        }
    }

    mBlurState = false;
    mBlurPoseIndex = 0;
    mBlurPoseSet = 0;
}

PlayerModel* MarioActor::getModel() const {
    return mModels[mCurrModel];
}

ModelData* MarioActor::getModelData() const {
    return getModel()->mModelData;
}

PlayerModel* MarioActor::getSimpleModel() const {
    return mSimpleModel;
}

void MarioActor::calcViewMainModel() {
    PlayerModel* model = mModels[mCurrModel];
    if (mFlag.mIsNoCalcView) {
        return;
    }

    model->viewCalc3(PlayerModel::View_Body, nullptr);

    Mtx invView;
    Mtx invBase;
    NebulaMtxInverse(mBaseScaleMtx, invView);
    NebulaMtxInverse(mModels[mCurrModel]->mBaseTransformMtx, invBase);
    MR::multMtx(mModelUnbaseMtx, invBase, invView);
}

void MarioActor::draw() const {
    if (mFootPrint != nullptr) {
        mFootPrint->draw();
    }

    if (!isHidden() && !mPreWipeOn && !mDarkMaskOn) {
        // The wall shade stands in for the light a wall loses beside him: the traced light darkens the wall itself, and so
        // does the enhanced look's ambient occlusion where the picture says it runs (NEBULA_PICTURE_TAKES_OCCLUSION). By
        // the look alone an enhanced picture without the occlusion (its default) lost it.
        if (mWallShadeOn && ScreenLens::drawsWallShade(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
            drawWallShade(mWallShadePos, mWallShadeNormal, mWallShadeDist);
        }

        drawMarioModel();
        mMario->draw();

        if (mAssistBubbleTimer > 0) {
            SiteMaterial bubbleMat;
            TDDraw::setupNative(&bubbleMat, 0, 1, 0);
            TypedDraw bubbleSite = TDDraw::site(bubbleMat, 0);
            const Vec3f bubbleCenter = mPosition + mAssistBubbleUp * 70.0f;
            TDDraw::drawSphere3D(bubbleSite, bubbleCenter, 115.0f, 0x70E8FF66u, 20);
            TDDraw::drawSphere3D(bubbleSite, bubbleCenter, 121.0f, 0xFFFFFF2Eu, 20);
        }
    }
}

void MarioActor::drawIndirect() const {
    drawModelBlur();
    drawIndirectModel();

    if (mMario->mHitStates.swimLifeDrain) {
        drawColdWaterDamage();
    }

    if (mRasterScrollAmp != 0.0f) {
        drawRasterScroll(mRasterScrollAmp, static_cast< s16 >(mRasterScrollPhase), mRasterScrollWave);
    }

    if (mPressTimer) {
        drawMosaic();
    }

    if (mMorphEndTimer) {
        drawLifeUp();
    }

    drawSpinEffect();
}

void MarioActor::drawIndirectModel() const {
    if (isAllHidden()) {
        return;
    }

    drawReflectModel();

    if (mTornadoMario != nullptr) {
        if (mMario->mMovementStates.tornado) {
            if (mMario->mTornadoTimer > 2) {
                return;
            }
        }

        if (!MR::isDead(mTornadoMario) &&
            (MR::isBckPlaying(mTornadoMario, "MarioTornadoEnd") || MR::isBckPlaying(mTornadoMario, "MarioTornadoLoop"))) {
            return;
        }
    }

    switch (mCurrModel) {
    case 3:
        break;
    default:
        return;
    }

    drawSpinInhibit();

    PlayerModel* model = getModel();
    if (!mFlag.mIsHiddenModel) {
        model->mDrawPasses &= ~PlayerModel::Pass_BehindMark;
        if (mMario->isStatusActive(MarioStatus_FpView)) {
            if (mFpViewHidden) {
                return;
            }

            model->setDynamicList(LookChoices::fadesPlayerSolid(NebulaHost::option(NEBULA_OPTION_LOOK)) ? &mLightTint : &mAlphaTint);
        } else {
            model->setDynamicList(&mLightTint);
        }

        MR::showJoint(model, "Face0");
        model->setDrawView(PlayerModel::View_Body);
        model->directDraw();
        model->mDrawPasses = 0;
    }

    drawIndirectHand();
}

void MarioActor::drawReflectModel() const {
    // A mod's hidden body still shows in mirrors and water (a first-person camera's player sees himself there).
    if (mHidden || mMorphHidden || mHiddenByDemo) {
        return;
    }

    if (mShadowMode >= 6 && mReflectSimpleAlpha < 2) {
        return;
    }

    if (mShadowMode == 3 && mWaterReflectAlpha < 2) {
        return;
    }

    if (!(mShadowMode & 2)) {
        return;
    }

    // The traced picture mirrors his traced body in the ice itself (LookChoices.hpp): no second body through the
    // screen box's copy of the frame.
    if (isUseScreenBox() && !LookChoices::reflectScreenBox(NebulaHost::option(NEBULA_OPTION_LOOK))) {
        return;
    }

    if (isUseScreenBox()) {
        captureScreenBox();
    }

    PlayerModel* model = getModel();

    MR::showJoint(model, "HandR0");
    MR::showJoint(model, "HandL0");
    MR::showJoint(model, "Face0");

    if (static_cast< s8 >(mCurrModel) != 1U) {
        MR::hideMaterial(model, "EyeLid_v");
    }

    if ((mTakeCount == 0 ? nullptr : mTakeSensors[0]) != nullptr) {
        if (isUseScreenBox()) {
            static_cast< PlayerModel* >(MR::getModel(mTurtleShadow))->setDynamicList(&mAlphaTint);
        }

        mTurtleShadow->drawType0();
    }

    model->mDrawPasses = 0;

    if (mShadowMode == 2) {
        // The depth a hair farther, so the pass after it draws over its own depth.
        const u32 plain = Frame::viewId();
        Frame::View farther = Frame::view();
        farther.depth(1.0f, 0.00001f);
        Frame::useView(farther);
        model->mDrawPasses |= PlayerModel::Pass_DepthOnly;
        model->setDrawView(PlayerModel::View_Mirror);
        model->directDraw();
        Frame::useViewId(plain);
        model->mDrawPasses &= ~PlayerModel::Pass_DepthOnly;
        model->mDrawPasses |= PlayerModel::Pass_AddTexture;
        model->setDynamicList(&mAlphaTint);
    } else {
        if (isUseScreenBox()) {
            model->setDynamicList(&mAlphaTint);
        }

        model->mDrawPasses |= PlayerModel::Pass_Reflection;
    }

    model->setDrawView(PlayerModel::View_Mirror);
    model->directDraw();
    model->mDrawPasses = 0;

    MR::hideJoint(model, "HandR0");
    MR::hideJoint(model, "HandL0");

    if (static_cast< s8 >(mCurrModel) != 4U) {
        MR::hideJoint(model, "Face0");
    }

    if (static_cast< s8 >(mCurrModel) != 1U) {
        MR::showMaterial(model, "EyeLid_v");
    }

    if (isUseScreenBox()) {
        writeBackScreenBox();
    }
}

void MarioActor::drawModelBlur() const {
    if (isAllHidden()) {
        return;
    }

    PlayerModel* model = getModel();
    if (!model->mBlurPoseFresh) {
        model->mBlurDrawMissed = true;
        return;
    }

    model->mBlurPoseFresh = false;
    if (!mBlurState) {
        return;
    }

    model->mDrawPasses |= PlayerModel::Pass_BlurGhost;

    Mtx inv;
    NebulaMtxInverse(const_cast< Mtx34f& >(mPrevViewMtx).toMtxPtr(), inv);
    MR::multMtx(inv, inv, MR::getCameraViewMtx());
    for (u32 i = 1; i < cBlurPoseNum; i++) {
        const u32 idx = static_cast< u32 >(i + mBlurPoseIndex) % cBlurPoseNum;
        ModelPose& rPose = const_cast< MarioActor* >(this)->mBlurPoses[mBlurPoseSet][idx];
        if (!mBaseMtxStale) {
            Model::copyPose(&rPose, mBlurPoses[1 - mBlurPoseSet][idx]);
            Model::movePoseView(&rPose, inv);
        }
        model->setDrawPose(&rPose);


        model->setDynamicList(&mGhostTints[(i - 1) * cBlurPoseNum + idx]);
        model->directDraw();
    }

    model->mDrawPasses &= ~PlayerModel::Pass_BlurGhost;
}

void MarioActor::swapTexture(const char* pMaterialName, u8 texNo) const {
    switch (mPlayerMode) {
    case 4:
        if (texNo > 7) {
            return;
        }

        break;
    case 5:
        if (texNo > 11) {
            return;
        }

        break;
    default:
        if (texNo > 3) {
            return;
        }
    }

    // The material of the model he wears, whose own order it is.
    PlayerModel* const pModel = mModels[mCurrModel];
    const s32 materialNo = pModel->getModelData()->findMaterial(pMaterialName);
    if (materialNo < 0) {
        return;
    }

    pModel->mNextImages[materialNo] = mSwapImages[texNo];
}

void MarioActor::copyMaterial(Model* pModel, u32 materialNo, s32 packetIndex) {
    ModelData* modelData = getModel()->getModelData();
    Material* material = modelData->getJointAt(materialNo)->getMesh();
    if (material == nullptr) {
        return;
    }

    u32 materialIndex = material->mIndex;

    u32 start;
    u32 end;

    if (packetIndex == -1) {
        start = 0;
        end = 7;
    } else {
        start = static_cast< u32 >(packetIndex);
        end = static_cast< u32 >(packetIndex);
    }

    // A part model a mod hid (no meshes or materials, models.md section 2) has no entries to take the body's material.
    const ModelData* part = pModel->getModelData();
    for (u32 i = start; i <= end && i < part->getMeshCount() && i < part->getMaterialCount(); i++) {
        MaterialEntry* matPacket = pModel->getMaterialEntry(i);
        matPacket->mMaterial = modelData->getMaterialAt(materialIndex);
        MeshEntry* shapePacket = pModel->getMeshEntry(i);
        matPacket->mInitMeshEntry = shapePacket;
        matPacket->addMeshEntry(shapePacket);
        shapePacket->mMaterial = matPacket->mMaterial;
    }
}

namespace MR {
    u32 checkModHiddenCarry() {
        MarioActor* const pMario = MR::isExistSceneObj(SceneObj_MarioHolder) ? MarioAccess::getPlayerActor() : nullptr;
        if (pMario == nullptr || pMario->mSpinTico == nullptr || pMario->mTurtleShadow == nullptr) {
            return 0xffffffffu;
        }
        LiveActor* const pFirst = pMario->mSpinTico;
        LiveActor* const pSecond = pMario->mTurtleShadow;
        const bool firstHidden = MR::isNoEntryDrawBuffer(pFirst);
        const bool secondHidden = MR::isNoEntryDrawBuffer(pSecond);
        LiveActor* const pBefore = pMario->mModHiddenCarry;
        MR::showModel(pFirst);
        MR::showModel(pSecond);
        u32 failed = 0;
        const auto expect = [&failed](bool good, const char* pWhat) {
            if (!good) {
                failed++;
                nebula_log("mod hidden carry: %s\n", pWhat);
            }
        };
        pMario->mModHiddenCarry = nullptr;
        pMario->hideModAttached(pFirst);
        pMario->hideModAttached(pFirst);
        expect(MR::isNoEntryDrawBuffer(pFirst), "the carried object is hidden");
        pMario->hideModAttached(pSecond);
        expect(!MR::isNoEntryDrawBuffer(pFirst), "the one that left his hand is shown again");
        expect(MR::isNoEntryDrawBuffer(pSecond), "the one taken next is hidden");
        pMario->hideModAttached(nullptr);
        expect(!MR::isNoEntryDrawBuffer(pSecond), "an empty hand: the last one is shown");
        pMario->hideModAttached(pFirst);
        pMario->showModAttached();
        expect(!MR::isNoEntryDrawBuffer(pFirst), "the body back: what he carries is shown");
        expect(pMario->mModHiddenCarry == nullptr, "and nothing is left remembered");
        pMario->mModHiddenCarry = pBefore;
        if (firstHidden) {
            MR::hideModel(pFirst);
        }
        if (secondHidden) {
            MR::hideModel(pSecond);
        }
        nebula_log("mod hidden carry: %u checks failed\n", failed);
        return failed;
    }

    u32 checkPlayerMirrorDraw() {
        MarioActor* const pMario = MR::isExistSceneObj(SceneObj_MarioHolder) ? MarioAccess::getPlayerActor() : nullptr;
        Model* const pModel = pMario != nullptr ? MR::getModel(pMario) : nullptr;
        if (pModel == nullptr) {
            return 0xffffffffu;
        }
        u32 failed = 0;
        const auto expect = [&failed](bool good, const char* pWhat) {
            if (!good) {
                failed++;
                nebula_log("player mirror draw: %s\n", pWhat);
            }
        };
        expect(pModel->checkFlag(ModelFlag_Mirrored), "the animation mirrors him");
        expect(pModel->getMtxCalcMode() == 0, "his model's joints stay in the world");
        const ModelPose* pPose = pModel->getDrawPose();
        expect(pPose != nullptr && pPose->mCalcMode == 0, "the pose drawn takes the camera");
        if (pPose != nullptr && pPose->mJointCount != 0) {
            const Vec3f root(pPose->mJoints[0][0][3], pPose->mJoints[0][1][3], pPose->mJoints[0][2][3]);
            const f32 away = (root - pMario->mPosition).length();
            nebula_log("player mirror draw: first joint %.1f from him\n", away);
            expect(away < 300.0f, "his first joint is where he is");
        } else {
            expect(false, "a pose with joints");
        }
        nebula_log("player mirror draw: %u checks failed\n", failed);
        return failed;
    }

    f32 getPlayerJointOffset(const char* pJoint) {
        MarioActor* const pMario = MR::isExistSceneObj(SceneObj_MarioHolder) ? MarioAccess::getPlayerActor() : nullptr;
        if (pMario == nullptr) {
            return -1.0f;
        }
        XanimeCore* const pCore = pMario->mMarioAnim->mXanimePlayer->getCore();
        return pCore->getJointTransform(MR::getJointIndex(pMario, pJoint))->mTranslateOffset.x;
    }
}  // namespace MR
