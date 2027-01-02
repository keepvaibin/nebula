#include "Game/Sound/OstStreamPlayer.hpp"
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/Sound/SoundChild.hpp"
#include "Game/Sound/SoundID.hpp"
#include "Game/Sound/StreamManager.hpp"
#include "Game/Sound/StreamSound.hpp"
#include "Game/System/GameAssets.hpp"

namespace {
    StreamSound* sActiveStream = nullptr;
    StreamSound* sFadingStream = nullptr;
    f32 sTargetVolume = 1.0f;
    s32 sFadeInFrame = 0;
    s32 sFadeInTotal = 0;

    bool isLiveInManager(StreamManager& rMgr, const StreamSound* pTarget) {
        if (pTarget == nullptr) {
            return false;
        }
        NebulaList< StreamSound >* pList = rMgr.getStreamList();
        if (pList == nullptr) {
            return false;
        }
        for (NebulaList< StreamSound >::Link* pLink = pList->getFirst(); pLink != nullptr; pLink = pLink->getNext()) {
            if (pLink->getObject() == pTarget) {
                return true;
            }
        }
        return false;
    }

    void applyStereoAndVolume(StreamSound* pStream, f32 volume) {
        if (pStream == nullptr) {
            return;
        }
        pStream->mParams.mProperty.mVolume = volume;
        if (SoundChild* pLeft = pStream->getChild(0)) {
            pLeft->mMove.mParams.mPan = 0.0f;
        }
        if (SoundChild* pRight = pStream->getChild(1)) {
            pRight->mMove.mParams.mPan = 1.0f;
        }
    }
}  // namespace

namespace OstStreamPlayer {
    bool startStream(const char* pVirtualPath, f32 volume, s32 fadeFrames) {
        if (pVirtualPath == nullptr) {
            return false;
        }
        s32 entry = GameAssets::find(pVirtualPath);
        if (entry < 0) {
            return false;
        }
        AudSystem* pAud = AudSystem::get();
        if (pAud == nullptr) {
            return false;
        }
        StreamManager& rMgr = pAud->getStreamMgr();

        if (isLiveInManager(rMgr, sActiveStream)) {
            sActiveStream->stop(0);
        }
        sActiveStream = nullptr;

        if (isLiveInManager(rMgr, sFadingStream)) {
            sFadingStream->stop(0);
        }
        sFadingStream = nullptr;

        StreamSound* pStream = rMgr.newStream_();
        if (pStream == nullptr) {
            return false;
        }
        pStream->startID_(SoundID(SoundID::SOUND_STREAM, 0, 0x7FFF0000u), entry, nullptr, nullptr, 0);
        if (pStream->isDead()) {
            pStream->stop(0);
            return false;
        }

        sActiveStream = pStream;
        sTargetVolume = volume;
        sFadeInFrame = 0;
        sFadeInTotal = fadeFrames > 0 ? fadeFrames : 0;

        const f32 initialVolume = sFadeInTotal > 0 ? 0.0f : sTargetVolume;
        applyStereoAndVolume(sActiveStream, initialVolume);
        return true;
    }

    void stopStream(s32 fadeFrames) {
        AudSystem* pAud = AudSystem::get();
        if (pAud == nullptr) {
            sActiveStream = nullptr;
            sFadingStream = nullptr;
            sFadeInFrame = 0;
            sFadeInTotal = 0;
            return;
        }
        StreamManager& rMgr = pAud->getStreamMgr();
        if (isLiveInManager(rMgr, sActiveStream)) {
            const u32 frames = fadeFrames > 0 ? static_cast< u32 >(fadeFrames) : 0u;
            sActiveStream->stop(frames);
            if (frames > 0u) {
                if (isLiveInManager(rMgr, sFadingStream)) {
                    sFadingStream->stop(0);
                }
                sFadingStream = sActiveStream;
            }
        }
        sActiveStream = nullptr;
        sFadeInFrame = 0;
        sFadeInTotal = 0;
    }

    bool isPlaying() {
        AudSystem* pAud = AudSystem::get();
        if (pAud == nullptr || sActiveStream == nullptr) {
            return false;
        }
        StreamManager& rMgr = pAud->getStreamMgr();
        if (!isLiveInManager(rMgr, sActiveStream)) {
            sActiveStream = nullptr;
            return false;
        }
        if (sActiveStream->isDead() || sActiveStream->isStopping()) {
            return false;
        }
        return true;
    }

    void updateFade() {
        AudSystem* pAud = AudSystem::get();
        if (pAud == nullptr) {
            sActiveStream = nullptr;
            sFadingStream = nullptr;
            return;
        }
        StreamManager& rMgr = pAud->getStreamMgr();
        if (!isLiveInManager(rMgr, sFadingStream)) {
            sFadingStream = nullptr;
        }
        if (!isLiveInManager(rMgr, sActiveStream)) {
            sActiveStream = nullptr;
            sFadeInFrame = 0;
            sFadeInTotal = 0;
            return;
        }
        f32 volume = sTargetVolume;
        if (sFadeInTotal > 0 && sFadeInFrame < sFadeInTotal) {
            ++sFadeInFrame;
            volume = sTargetVolume * (static_cast< f32 >(sFadeInFrame) / static_cast< f32 >(sFadeInTotal));
        }
        applyStereoAndVolume(sActiveStream, volume);
    }
}  // namespace OstStreamPlayer
