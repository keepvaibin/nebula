#include "Game/System/PlayerInputs.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/NebulaCutsceneSkip.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/LumaPlayer.hpp"
#include "Game/System/PlayerInput.hpp"
#include "Game/System/InputPointer.hpp"
#include "Game/Util/MemoryUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <math.h>
#include "Game/System/NebulaHost.hpp"
#include "Game/System/NebulaInput.hpp"

namespace {
    // PlayerInputs::mPad's players.
    const u32 cGamePlayers = 2;
    static_assert(sizeof(PlayerInputs::mPad) / sizeof(PlayerInput*) == cGamePlayers, "the game's pads");
    // NebulaInputPlayers::count once asked (0: not yet).
    u32 sPlayers;
}  // namespace

u32 NebulaInputPlayers::count() {
    if (sPlayers == 0) {
        const u32 host = NebulaHost::inputPlayers();
        sPlayers = host > cGamePlayers ? host : cGamePlayers;
    }
    return sPlayers;
}

PlayerInputReader::PlayerInputReader() : mDevice(), mState(), mValid(false), mResetRequested(true) {
    mSpinPresses[0] = mSpinPresses[1] = 0;
    resetState();
}

PlayerInputSample* PlayerInputReader::getSample() {
    return mValid ? &mState : nullptr;
}

void PlayerInputReader::requestReset() {
    mResetRequested = true;
}

u32 PlayerInputReader::takeSpinPresses(s32 hand) {
    const u32 presses = mSpinPresses[hand];
    mSpinPresses[hand] = 0;
    return presses;
}

void PlayerInputReader::inject(u32 hold, f32 stickX, f32 stickY, u32 spins) {
    const u32 change = hold ^ mState.mHold;
    mState.mHold = hold;
    mState.mTrigger = change & hold;
    mState.mRelease = change & ~hold;
    mState.mHasMoveStick = true;
    mState.mStick.set(stickX, stickY);
    mSpinPresses[0] += spins;
    mDevice.connected = 1;
    mDevice.nunchuk = 1;
    mDevice.battery = 4;
    mValid = true;
    mResetRequested = false;
}

// The state a reset leaves (a scene change): nothing held, the controller at rest, the pointer off.
void PlayerInputReader::resetState() {
    mState.mHold = mState.mTrigger = mState.mRelease = 0;
    mState.mIsPointerOn = false;
    mState.mPointerPos.set(0.0f, 0.0f);
    mState.mHorizon.set(1.0f, 0.0f);
    mState.mDistance = PlayerInputSample::cDefaultDistance;
    mState.mLean.set(0.0f, 0.0f, 1.0f);
    mState.mSubLean.set(0.0f, 0.0f, 1.0f);
    mState.mStick.set(0.0f, 0.0f);
}

void PlayerInputReader::read(s32 chan) {
    const NebulaHostServices* host = nebula_host();
    NebulaInputDevice device = {};
    NebulaInputSample sample;
    const bool has = host->input_read(host->user, static_cast< u32 >(chan), &device, &sample) != 0;
    // The device as it is now: PlayerInput reads its connection, move stick and battery from it (no callbacks).
    mDevice = device;
    if (has) {
        mSpinPresses[0] += sample.spin_presses;
        mSpinPresses[1] += sample.sub_spin_presses;
    }

    if (mResetRequested) {
        mResetRequested = false;
        host->input_control(host->user, static_cast< u32 >(chan), NEBULA_INPUT_RESET, 0);
        resetState();
        mValid = false;
        return;
    }

    mValid = has;
    if (!has) {
        return;
    }

    const bool subPad = device.nunchuk != 0;
    const u32 buttonMask = subPad ? 0xFFFFFFFFu : ~(NEBULA_BUTTON_C | NEBULA_BUTTON_Z);
    const u32 previous = mState.mHold;
    u32 hold = sample.buttons & buttonMask;
    if (chan == PLAYER_1) {
        const bool filteredA = NebulaCutsceneSkip::filterButtonA((hold & NEBULA_BUTTON_A) != 0);
        if (filteredA) {
            hold |= NEBULA_BUTTON_A;
        } else {
            hold &= ~NEBULA_BUTTON_A;
        }
    }
    const u32 change = hold ^ previous;
    mState.mHold = hold;
    mState.mTrigger = change & hold;
    mState.mRelease = change & previous;
    mState.mHasMoveStick = subPad;
    mState.mStick.set(subPad ? sample.stick[0] : 0.0f, subPad ? sample.stick[1] : 0.0f);
    mState.mLean.set(sample.lean[0], sample.lean[1], sample.lean[2]);
    if (subPad) {
        mState.mSubLean.set(sample.sub_lean[0], sample.sub_lean[1], sample.sub_lean[2]);
    }
    mState.mIsPointerOn = sample.pointer_on != 0;
    if (mState.mIsPointerOn) {
        mState.takePointer(sample);
    }
}

PlayerInputs::PlayerInputs() : mReadDataInfoArray(), mMode(INPUT_MODE_GAME) {
    mReadDataInfoArray = new PlayerInputReader[NebulaInputPlayers::count() + 1];  // the last one never read: mNone's

    for (u32 i = 0; i < ARRAY_SIZE(mPad); i++) {
        mPad[i] = new PlayerInput(i, &mReadDataInfoArray[i]);
    }
    mNone = new PlayerInput(-1, &mReadDataInfoArray[NebulaInputPlayers::count()]);
}

void PlayerInputs::updateReadDataOnly() {
    for (s32 chan = PLAYER_1; chan < static_cast< s32 >(NebulaInputPlayers::count()); chan++) {
        mReadDataInfoArray[chan].read(chan);
    }
}

void PlayerInputs::updateProjectPadData() {
    for (u32 i = 0; i < ARRAY_SIZE(mPad); i++) {
        mPad[i]->update();
    }
}

// In play, a controller past the game's two is let go.
void PlayerInputs::updateInGame() {
    const NebulaHostServices* const host = nebula_host();
    for (s32 chan = PLAYER_3; chan < static_cast< s32 >(NebulaInputPlayers::count()); chan++) {
        if (mReadDataInfoArray[chan].getSample() != nullptr) {
            host->input_control(host->user, static_cast< u32 >(chan), NEBULA_INPUT_RELEASE, 0);
        }
    }
}

void PlayerInputs::update() {
    updateReadDataOnly();
    updateProjectPadData();

    luma::player::updateInputs();

    switch (mMode) {
    case INPUT_MODE_GAME:
        updateInGame();
        break;
    case INPUT_MODE_HOME:
        break;
    }
}

// A scene change: each controller's motor stops, and its next read starts from rest.
void PlayerInputs::resetPad() {
    for (s32 chan = static_cast< s32 >(NebulaInputPlayers::count()) - 1; chan >= 0; chan--) {
        MR::setInputRumble(chan, 0);
        mReadDataInfoArray[chan].requestReset();
    }

    for (u32 i = 0; i < ARRAY_SIZE(mPad); i++) {
        mPad[i]->resetPad();
    }
}

PlayerInput* PlayerInputs::getPlayerInput(s32 channel) {
    // A negative channel is out of range too.
    return static_cast< u32 >(channel) < ARRAY_SIZE(mPad) ? mPad[channel] : nullptr;
}

namespace {
    PlayerInputs* getPlayerInputs() {
        return SingletonHolder< GameSystem >::get()->mObjHolder->mPlayerInputs;
    }
};  // namespace

namespace MR {
    PlayerInput* getPlayerInput(s32 channel) {
        if (channel == PLAYER_1) {
            if (const MarioActor* const pExtra = MarioAccess::getActingExtra(); pExtra != nullptr) {
                channel = pExtra->mInputChannel;
                if (channel < 0) {
                    return ::getPlayerInputs()->mNone;
                }
            }
        }
        if (channel >= luma::player::cVirtualChannel) {
            PlayerInput* const pVirtual = luma::player::virtualInput(channel);
            return pVirtual != nullptr ? pVirtual : ::getPlayerInputs()->mNone;
        }
        return ::getPlayerInputs()->getPlayerInput(channel);
    }

    void resetPlayerInput() {
        ::getPlayerInputs()->resetPad();
    }

    void setPlayerInputsModeHome() {
        ::getPlayerInputs()->mMode = INPUT_MODE_HOME;
    }

    void setPlayerInputsModeGame() {
        ::getPlayerInputs()->mMode = INPUT_MODE_GAME;
    }

    void setInputRumble(s32 channel, u8 strength) {
        const NebulaHostServices* host = nebula_host();
        host->input_control(host->user, static_cast< u32 >(channel), NEBULA_INPUT_RUMBLE, strength);
    }
};  // namespace MR
