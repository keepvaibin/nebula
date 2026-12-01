#include "Game/AudioLib/AudSceneMgr.hpp"
#include "Game/AudioLib/AudEffector.hpp"
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/Sound/SoundArchive.hpp"

namespace {
    // The voice bank's groups of each player's voice.
    const u32 cMarioVoices = 1;
    const u32 cLuigiVoices = 2;
}  // namespace

AudSceneMgr::AudSceneMgr(SoundArchive* pAudioData) : mAudioData(pAudioData), mPlayerMode(), mIsCubeBgmChangeInvalid() {
}

void AudSceneMgr::startScene() {
    AudWrap::getSystem()->mIsTrigSeBlocked = false;
    AudWrap::getSystem()->mIsLevelSeBlocked = false;
    AudWrap::getSystem()->initSceneVolume();
    AudEffector* effector = AudWrap::getSystem()->mAudEffector;
    if (effector != nullptr) {
        effector->initParams();
    }

    mIsCubeBgmChangeInvalid = false;
}

void AudSceneMgr::setPlayerLuigi(bool isLuigi) {
    const s32 mode = isLuigi ? PlayerMode_Luigi : PlayerMode_Mario;
    if (mode == mPlayerMode) {
        return;
    }
    mAudioData->setWaveGroup(cPlayerVoiceBank, cMarioVoices, false);
    mAudioData->setWaveGroup(cPlayerVoiceBank, cLuigiVoices, false);
    mAudioData->setWaveGroup(cPlayerVoiceBank, isLuigi ? cLuigiVoices : cMarioVoices, true);
    mPlayerMode = mode;
}
