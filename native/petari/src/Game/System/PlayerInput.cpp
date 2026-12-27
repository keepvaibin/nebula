#include "Game/System/PlayerInput.hpp"
#include "Game/Speaker/SpkSystem.hpp"
#include "Game/System/InputTilt.hpp"
#include "Game/System/InputButtons.hpp"
#include "Game/System/InputSwing.hpp"
#include "Game/System/PlayerInputs.hpp"
#include "Game/System/InputPointer.hpp"
#include "Game/System/InputRumble.hpp"
#include "Game/System/InputStick.hpp"

PlayerInput::PlayerInput(s32 channel, PlayerInputReader* pReadInfo)
    : mChannel(channel), mReadInfo(pReadInfo), mButton(), mPointer(), mMainTilt(), mMainSwing(), mRumble(), mMenuRumble(), mRumbleInUse(),
      mStick(), mSubTilt(), mSubSwing(), mIsConnected(), mHasMoveStick() {
    mButton = new InputButtons(this);
    mPointer = new InputPointer(this);
    mMainTilt = new InputTilt(this, INPUT_HAND_MAIN);
    mMainSwing = new InputSwing(this, INPUT_HAND_MAIN);
    mRumble = new InputRumble(this);
    mMenuRumble = new InputRumble(this);
    mRumble->use();
    mSubTilt = new InputTilt(this, INPUT_HAND_SUB);
    mSubSwing = new InputSwing(this, INPUT_HAND_SUB);
    mStick = new InputStick(this);
}

void PlayerInput::update() {
    if (mChannel == -1) {
        return;
    }

    updateConnection();
    mButton->update();
    mMainTilt->update();
    mPointer->update();
    mMainSwing->update();
    // Each rumble keeps its own stop; only the one in use plays its patterns, once a step.
    mRumble->update();
    mMenuRumble->update();
    mSubTilt->update();
    mSubSwing->update();
    mStick->update();
}

void PlayerInput::updateVirtual() {
    mIsConnected = mHasMoveStick = true;
    mButton->update();
    mMainTilt->update();
    mMainSwing->update();
    mSubTilt->update();
    mSubSwing->update();
    mStick->update();
}

// The device as the host reports it this step (PlayerInputReader::mDevice): connected or not, and whether it has a move
// stick. A change starts or ends what a connection does (the speaker).
void PlayerInput::updateConnection() {
    const NebulaInputDevice& rDevice = mReadInfo->mDevice;
    const bool isConnected = rDevice.connected != 0;
    if (isConnected != mIsConnected) {
        mIsConnected = isConnected;
        if (isConnected) {
            SpkSystem::connect(mChannel);
        } else {
            SpkSystem::disconnect(mChannel);
        }
    }

    mHasMoveStick = isConnected && rDevice.nunchuk != 0;
}

InputRumble* PlayerInput::getRumbleInstance() const {
    return mRumbleInUse;
}

// The device record's level while connected (0 critical to 4 full); -1 without a controller.
s32 PlayerInput::getBattery() const {
    return mIsConnected ? static_cast< s32 >(mReadInfo->mDevice.battery) : -1;
}

void PlayerInput::resetPad() {
}

bool MR::hasMoveStick(const PlayerInputSample* pSample) {
    return pSample != nullptr && pSample->mHasMoveStick;
}

PlayerInputSample* PlayerInput::getSample() const {
    return mReadInfo->getSample();
}
