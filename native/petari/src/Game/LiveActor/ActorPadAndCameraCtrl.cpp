#include "Game/LiveActor/ActorPadAndCameraCtrl.hpp"
#include "Game/LiveActor/ModelManager.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/Util/Table.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Render/Clip.hpp"

namespace {
    const char* sFileName = "PadAndCameraCtrl";
    const f32 sDefaultDistanceInvalid = 3000.0f;

    // The table's camera shake names, strongest first, and the shake each one starts.
    const char* const cCameraShakeNames[] = {"最強", "強", "中強", "中", "中弱", "弱", "最弱"};
    void (*const cCameraShakes[])() = {MR::shakeCameraVeryStrong, MR::shakeCameraStrong, MR::shakeCameraNormalStrong,
                                       MR::shakeCameraNormal,     MR::shakeCameraNormalWeak, MR::shakeCameraWeak,
                                       MR::shakeCameraVeryWeak};
    static_assert(sizeof(cCameraShakeNames) / sizeof(cCameraShakeNames[0]) ==
                  sizeof(cCameraShakes) / sizeof(cCameraShakes[0]));

    // The shake row `pColumn` names, -1 for none (an empty cell or a name the game has no shake for).
    s8 readCameraShake(Table* pParser, const char* pColumn, s32 row) {
        const char* name = nullptr;
        MR::getCsvDataStrOrNULL(&name, pParser, pColumn, row);
        if (name == nullptr) {
            return -1;
        }
        for (s32 i = 0; i < static_cast< s32 >(sizeof(cCameraShakeNames) / sizeof(cCameraShakeNames[0])); i++) {
            if (MR::isEqualStringCase(name, cCameraShakeNames[i])) {
                return static_cast< s8 >(i);
            }
        }
        return -1;
    }
};  // namespace

ActorPadAndCameraCtrl::ActorPadAndCameraCtrl(const ModelManager* pModelManager, const Vec3f* pPosition)
    : mModelManager(pModelManager), mPosition(pPosition), mResourceHolder(pModelManager->getResourceHolder()), mPlayingBckName(), mInfoNum(), mInfo() {
    Table* parser = MR::tryCreateCsvParser(mResourceHolder, "%s.bcsv", ::sFileName);
    if (!parser) {
        return;
    }

    s32 count = 0;
    if (parser) {
        count = MR::getCsvDataElementNum(parser);
    }

    mInfoNum = count;
    ActorPadAndCameraCtrlInfo* infoArray = new ActorPadAndCameraCtrlInfo[mInfoNum];
    mInfo = infoArray;
    for (s32 i = 0; i < mInfoNum; i++) {
        ActorPadAndCameraCtrlInfo* info = &infoArray[i];
        MR::getCsvDataStr(&info->mBckName, parser, "BckName", i);
        MR::getCsvDataF32(&info->mStartFrame, parser, "StartFrame", i);
        MR::getCsvDataF32(&info->mEndFrame, parser, "EndFrame", i);
        MR::getCsvDataStrOrNULL(&info->mPadRumbleName, parser, "PadRumbleName", i);
        info->mCameraShake = ::readCameraShake(parser, "CameraShakeName", i);
        MR::getCsvDataF32(&info->mDistanceNear, parser, "DistanceNear", i);
        MR::getCsvDataF32(&info->mDistanceFar, parser, "DistanceFar", i);
        info->mDistanceInvalid = ::sDefaultDistanceInvalid;
        parser->getValue(i, "DistanceInvalid", &info->mDistanceInvalid);
        MR::getCsvDataStrOrNULL(&info->mPadRumbleNameMiddle, parser, "PadRumbleNameMiddle", i);
        MR::getCsvDataStrOrNULL(&info->mPadRumbleNameFar, parser, "PadRumbleNameFar", i);
        info->mCameraShakeMiddle = ::readCameraShake(parser, "CameraShakeNameMiddle", i);
        info->mCameraShakeFar = ::readCameraShake(parser, "CameraShakeNameFar", i);
        info->mIsBckPlaying = false;
        info->mIsActive = false;
    }
}

ActorPadAndCameraCtrl* ActorPadAndCameraCtrl::tryCreate(const ModelManager* pModelManager, const Vec3f* pPosition) {
    const ResourceHolder* resourceHolder = pModelManager->getResourceHolder();
    if (!MR::isExistFileInArc(resourceHolder, "%s.bcsv", ::sFileName)) {
        return nullptr;
    }

    if (resourceHolder->mMotionResTable->mCount == 0) {
        return nullptr;
    }

    return new ActorPadAndCameraCtrl(pModelManager, pPosition);
}

void ActorPadAndCameraCtrl::update() {
    ActorPadAndCameraCtrlInfo* info;
    if (mPlayingBckName != mModelManager->getPlayingBckName()) {
        mPlayingBckName = mModelManager->getPlayingBckName();
        updateInfoBck();
    }

    FrameCtrl* frameCtrl = mModelManager->getBckCtrl();
    for (s32 i = 0; i < mInfoNum; i++) {
        info = &mInfo[i];
        if (info->mIsBckPlaying) {
            if (frameCtrl->checkPass(info->mStartFrame)) {
                info->mIsActive = true;
            }

            if (info->mIsActive) {
                updatePadAndCamera(info);
                if (info->mEndFrame < 0.0f || frameCtrl->mRate <= 0.0f || frameCtrl->checkPass(info->mEndFrame)) {
                    info->mIsActive = false;
                }
            }
        }
    }
}

void ActorPadAndCameraCtrl::updateInfoBck() {
    ActorPadAndCameraCtrlInfo* info;
    if (!mPlayingBckName) {
        return;
    }

    for (s32 i = 0; i < mInfoNum; i++) {
        info = &mInfo[i];
        if (info->mBckName) {
            if (MR::isEqualStringCase(mPlayingBckName, info->mBckName)) {
                info->mIsBckPlaying = true;
            } else {
                info->mIsBckPlaying = false;
            }
        }
    }
}

namespace {
    void tryUpdateCameraShake(s8 shake) {
        if (shake >= 0) {
            cCameraShakes[shake]();
        }
    }

    bool isDistanceExistAndFar(f32 distance, f32 threshold) {
        if (threshold < 0.0f) {
            return false;
        }

        return distance > threshold;
    }
};  // namespace

void ActorPadAndCameraCtrl::updatePadAndCamera(const ActorPadAndCameraCtrlInfo* pInfo) {
    f32 distance = MR::getPlayerPos()->distance(*mPosition);
    if (::isDistanceExistAndFar(distance, pInfo->mDistanceInvalid)) {
        return;
    }

    if (::isDistanceExistAndFar(distance, pInfo->mDistanceFar)) {
        if (pInfo->mPadRumbleNameFar) {
            MR::tryRumblePad(this, pInfo->mPadRumbleNameFar, 0);
        }

        ::tryUpdateCameraShake(pInfo->mCameraShakeFar);
    } else if (::isDistanceExistAndFar(distance, pInfo->mDistanceNear)) {
        if (pInfo->mPadRumbleNameMiddle) {
            MR::tryRumblePad(this, pInfo->mPadRumbleNameMiddle, 0);
        }

        ::tryUpdateCameraShake(pInfo->mCameraShakeMiddle);
    } else {
        if (pInfo->mPadRumbleName) {
            MR::tryRumblePad(this, pInfo->mPadRumbleName, 0);
        }

        ::tryUpdateCameraShake(pInfo->mCameraShake);
    }
}
