#pragma once

#include <nebula_game_api.h>
#include <nebula_types.h>

// What the player chose for the corner displays and for accessibility (the DISPLAY and ACCESSIBILITY settings), as the
// game uses it: read from the host once as each frame begins (NebulaFrameClock), so a frame sees one set of choices.
struct PlayOptions {
    // The corner displays (NEBULA_OPTION_HUD).
    u32 mHudShape = NEBULA_HUD_MATCH;
    f32 mHudMargin = 0.0f;  // of the picture's height
    f32 mHudScale = 1.0f;
    // What the corner displays keep clear of inside the picture (a cutout in a corner), as shares of its width and height (NEBULA_OPTION_PICTURE_SAFE_*).
    f32 mSafeLeft = 0.0f;
    f32 mSafeTop = 0.0f;
    f32 mSafeRight = 0.0f;
    f32 mSafeBottom = 0.0f;
    // The controller's battery to show (NEBULA_OPTION_PAD_BATTERY): -1 none, else 0 to 100 percent.
    s32 mBattery = -1;
    bool mCharging = false;
    // NEBULA_OPTION_SCREEN_SHAKE: 1 the game's own.
    f32 mScreenShake = 1.0f;
    // NEBULA_OPTION_DIALOGUE.
    f32 mDialogueScale = 1.0f;
    f32 mDialogueBacking = 0.0f;
    // NEBULA_OPTION_PLAY_AIDS.
    bool mSpeakerNames = false;
    bool mToggleCrouch = false;
    bool mHoldToSpin = false;
    bool mEarlySpin = false;
    bool mCometBadges = false;
    bool mClearPointer = false;
    bool mReduceMotion = false;
    bool mHighContrast = false;
    bool mNoCutsceneLetterbox = false;
    bool mAssistMode = false;
};

namespace PlayOptionsOf {
    const PlayOptions& now();
    // The frame's choices, read from the host (NebulaFrameClock, as a frame begins).
    void refresh();

    // The host's words as choices. Header only, for the tests.
    inline f32 share(u32 thousandths) { return static_cast< f32 >(thousandths < 450u ? thousandths : 450u) * 0.001f; }

    inline void hud(PlayOptions* pOut, u32 packed) {
        const u32 shape = packed & 0xFFu;
        const u32 margin = packed >> 8 & 0xFFu;
        const u32 scale = packed >> 16;
        pOut->mHudShape = shape <= NEBULA_HUD_21_9 ? shape : NEBULA_HUD_MATCH;
        pOut->mHudMargin = static_cast< f32 >(margin < 15u ? margin : 15u) * 0.01f;
        pOut->mHudScale = scale == 0u ? 1.0f : static_cast< f32 >(scale < 70u ? 70u : scale > 160u ? 160u : scale) * 0.01f;
    }

    inline void safe(PlayOptions* pOut, u32 topLeft, u32 bottomRight) {
        pOut->mSafeTop = share(topLeft & 0xFFFFu);
        pOut->mSafeLeft = share(topLeft >> 16);
        pOut->mSafeBottom = share(bottomRight & 0xFFFFu);
        pOut->mSafeRight = share(bottomRight >> 16);
    }

    inline void battery(PlayOptions* pOut, u32 packed) {
        const u32 percent = packed & 0xFFu;
        pOut->mBattery = percent == 0u ? -1 : static_cast< s32 >((percent < 101u ? percent : 101u) - 1u);
        pOut->mCharging = (packed & 0x100u) != 0u;
    }

    inline void dialogue(PlayOptions* pOut, u32 packed) {
        const u32 scale = packed & 0xFFFFu;
        const u32 backing = packed >> 16;
        pOut->mDialogueScale = scale == 0u ? 1.0f : static_cast< f32 >(scale < 80u ? 80u : scale > 180u ? 180u : scale) * 0.01f;
        pOut->mDialogueBacking = static_cast< f32 >(backing < 100u ? backing : 100u) * 0.01f;
    }

    // A value above 100 is the game's own shake.
    inline void shake(PlayOptions* pOut, u32 percent) { pOut->mScreenShake = static_cast< f32 >(percent < 100u ? percent : 100u) * 0.01f; }

    inline void aids(PlayOptions* pOut, u32 bits) {
        pOut->mSpeakerNames = (bits & NEBULA_AID_SPEAKER_NAMES) != 0u;
        pOut->mToggleCrouch = (bits & NEBULA_AID_TOGGLE_CROUCH) != 0u;
        pOut->mHoldToSpin = (bits & NEBULA_AID_HOLD_TO_SPIN) != 0u;
        pOut->mEarlySpin = (bits & NEBULA_AID_EARLY_SPIN) != 0u;
        pOut->mCometBadges = (bits & NEBULA_AID_COMET_BADGES) != 0u;
        pOut->mClearPointer = (bits & NEBULA_AID_CLEAR_POINTER) != 0u;
        pOut->mReduceMotion = (bits & NEBULA_AID_REDUCE_MOTION) != 0u;
        pOut->mHighContrast = (bits & NEBULA_AID_HIGH_CONTRAST) != 0u;
        pOut->mNoCutsceneLetterbox = (bits & NEBULA_AID_NO_CUTSCENE_LETTERBOX) != 0u;
        pOut->mAssistMode = (bits & NEBULA_AID_ASSIST_MODE) != 0u;
    }
}  // namespace PlayOptionsOf
