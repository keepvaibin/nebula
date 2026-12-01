#pragma once

#include "Game/Sound/SoundID.hpp"


class AudBgm;
class AudBgmMgr;
class AudMeObject;
class AudRemixMgr;
class AudRemixSequencer;
class AudRhythmMeSystem;
class AudSceneMgr;
class AudSoundInfo;
class AudSoundNameConverter;
class AudSoundObjHolder;
class AudSoundObject;
class AudSystem;
class SoundHandle;

namespace AudWrap {
    AudSystem* getSystem();
    AudSoundInfo* getSoundInfo();
    AudSceneMgr* getSceneMgr();
    AudBgmMgr* getBgmMgr();
    AudBgm* getStageBgm();
    AudBgm* getSubBgm();
    SoundHandle* startStageBgm(SoundID, bool);
    SoundHandle* startSubBgm(SoundID, bool);
    void setNextIdStageBgm(SoundID);
    SoundHandle* startLastStageBgm();
    AudSoundObject* getSystemSeObject();
    AudSoundObject* getAtmosphereSeObject();
    AudSoundObjHolder* getSoundObjHolder();
    AudRhythmMeSystem* getRhythmMeSystem();
    AudMeObject* getSystemMeObject();
    AudRemixMgr* getRemixMgr();
    AudRemixSequencer* getRemixSequencer();
    AudSoundObject* getRemixSeqObject();
};  // namespace AudWrap
