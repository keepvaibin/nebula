#pragma once

#include <nebula_geometry.hpp>
#include "Game/System/NebulaInput.hpp"

class InputTilt;
class InputButtons;
class InputSwing;
class InputPointer;
class PlayerInputReader;
class InputRumble;
class InputStick;
struct PlayerInputSample;

class PlayerInput {
public:
    // `pReadInfo`: the reader of this pad's samples, which its parts set up as they are made.
    PlayerInput(s32, PlayerInputReader* pReadInfo);

    void update();
    // A controller a mod fills (player.set_input): its buttons, stick and swings only; no device, speaker or motor.
    void updateVirtual();
    // The rumble in use: the game's, or the menu's while a menu holds the pad (GameSystemFunction).
    InputRumble* getRumbleInstance() const;
    s32 getBattery() const;
    void resetPad();
    // This frame's sample; null while the controller has none.
    PlayerInputSample* getSample() const;

    s32 mChannel;
    PlayerInputReader* mReadInfo;
    InputButtons* mButton;
    InputPointer* mPointer;
    InputTilt* mMainTilt;
    InputSwing* mMainSwing;
    InputRumble* mRumble;
    InputRumble* mMenuRumble;
    InputRumble* mRumbleInUse;  // mRumble or mMenuRumble (InputRumble::use)
    InputStick* mStick;
    InputTilt* mSubTilt;
    InputSwing* mSubSwing;
    bool mIsConnected;
    bool mHasMoveStick;

private:
    void updateConnection();
};

namespace MR {
    bool hasMoveStick(const PlayerInputSample*);
};  // namespace MR
