#pragma once

#include <nebula_geometry.hpp>
#include <nebula_game_api.h>

extern "C" const NebulaHostServices* nebula_host(void);

class PlayerInput;

// A player's controller this frame, as the game's PlayerInput classes read it.
struct PlayerInputSample {
    u32 mHold;      // NEBULA_BUTTON_*
    u32 mTrigger;
    u32 mRelease;
    bool mHasMoveStick;
    bool mIsPointerOn;
    Vec3f mLean;     // the main hand's tilt from the player's neutral: right, forward, upright
    Vec3f mSubLean;  // the sub hand's
    Vec2f mStick;
    Vec2f mPointerPos;
    Vec2f mHorizon;
    f32 mDistance;

    // The game's own measures of a pointer no device measures: level, and one distance for every step, so a distance
    // never changes under a held button (CameraPointer's zoom).
    static constexpr f32 cDefaultDistance = 1.0f;

    // A pointing read: the position, and the roll and distance where a real remote measured them.
    void takePointer(const NebulaInputSample& rSample) {
        mPointerPos.set(rSample.pointer[0], rSample.pointer[1]);
        if ((rSample.pointer_measures & NEBULA_POINTER_ROLL) != 0) {
            mHorizon.set(rSample.roll[0], rSample.roll[1]);
        } else {
            mHorizon.set(1.0f, 0.0f);
        }
        mDistance = (rSample.pointer_measures & NEBULA_POINTER_DISTANCE) != 0 ? rSample.distance : cDefaultDistance;
    }
};

class PlayerInputReader {
public:
    PlayerInputReader();

    void read(s32 chan);
    // A mod's controller's state for this frame (player.set_input): held buttons, the move stick, new shakes.
    void inject(u32 hold, f32 stickX, f32 stickY, u32 spins);
    void requestReset();
    u32 takeSpinPresses(s32 hand);
    PlayerInputSample* getSample();

    NebulaInputDevice mDevice;

private:
    void resetState();

    PlayerInputSample mState;
    bool mValid;
    bool mResetRequested;
    u32 mSpinPresses[2];  // the main hand's and the sub hand's, not yet taken (InputSwing)
};

class PlayerInputs {
public:
    PlayerInputs();

    void updateReadDataOnly();
    void updateProjectPadData();
    void updateInGame();
    void update();
    void resetPad();
    PlayerInput* getPlayerInput(s32);

    PlayerInput* mPad[2];
    PlayerInputReader* mReadDataInfoArray;
    u32 mMode;
    PlayerInput* mNone;  // a controller no one holds: an extra player driven by nothing
};

namespace MR {
    // A player's controller; PLAYER_1's is the acting extra player's while one is acted for (MarioAccess::ActingPlayer).
    PlayerInput* getPlayerInput(s32);
    void resetPlayerInput();
    void setPlayerInputsModeHome();
    void setPlayerInputsModeGame();
    // How strongly the controller rumbles, 0 to 255.
    void setInputRumble(s32, u8);
};  // namespace MR
