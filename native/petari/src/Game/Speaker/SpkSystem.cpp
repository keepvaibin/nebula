#include "Game/Speaker/SpkSystem.hpp"
#include "Game/Speaker/SpkSpeakerCtrl.hpp"
#include "Game/System/NebulaArena.hpp"

SpkSystem::SpkSystem(NebulaArena* pArena) : SoundGlobal(true), mData() {
    if (pArena == nullptr) {
        pArena = NebulaArena::current();
    }

    mArena = pArena;
    mSoundHolder = new (pArena, 0) SpkSoundHolder(pArena);
    SpkSpeakerCtrl::setup();
}

void SpkSystem::setResource(AssetFolder* pArchive, u16 tableIndex, u16 waveIndex) {
    mData = new (mArena, 0) SpkData(pArchive);
    mData->loadTable(tableIndex);
    mData->loadWave(waveIndex);
}

void SpkSystem::framework() {
    mSoundHolder->framework();
}

void SpkSystem::startSound(s32 padChannel, s32 waveID, SpkSoundHandle* pHandle) {
    mSoundHolder->startSound(padChannel, waveID, pHandle);
}

void SpkSystem::connect(s32 padChannel) {
    SpkSpeakerCtrl::connect(padChannel);
}

void SpkSystem::disconnect(s32 padChannel) {
    SpkSpeakerCtrl::disconnect(padChannel);
    // RC10: the controller's sounds end with it. The audio side mixes no block for a controller not connected, so a
    // sound playing on it never reached its end: it waited, held, and played on from partway when the controller came
    // back. Killed now, each is freed by the next frame's freeDeadSound and its voice let go on the audio side.
    SpkSystem* const system = SoundGlobal< SpkSystem >::getInstance();
    if (system != nullptr && system->mSoundHolder != nullptr) {
        system->mSoundHolder->killSounds(padChannel);
    }
}

f32 SpkSystem::getDeviceVolume(s32 padChannel) {
    return SpkSpeakerCtrl::getDeviceVolume(padChannel);
}
