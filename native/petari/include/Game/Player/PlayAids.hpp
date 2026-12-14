#pragma once

#include <nebula_types.h>

// The crouch and spin buttons as the ACCESSIBILITY page asks for them (PlayOptions), one call a frame each. Header only,
// for the tests.
namespace PlayAids {
    // CROUCH: TOGGLE. On the ground a press crouches and the next stands up. Leaving the ground stands up, so a jump from a
    // crouch, a ground pound and a dive work as they do with the button held.
    class CrouchToggle {
    public:
        // Whether the crouch button counts as held this frame.
        bool update(bool toggle, bool pressed, bool held, bool onGround) {
            if (!toggle) {
                mDown = false;
                mFromAir = false;
                return held;
            }
            if (!held) {
                mFromAir = false;
            }
            if (!onGround) {
                mDown = false;
                // The press that starts a pound is held through the landing.
                mFromAir = held;
                return held;
            }
            if (pressed) {
                mDown = !mDown;
                mFromAir = false;
            }
            return mDown || mFromAir;
        }

    private:
        bool mDown = false;
        bool mFromAir = false;
    };

    // SPIN HELP. A spin asked for while the last one is still ending starts as soon as it can, if that is soon.
    class EarlySpin {
    public:
        static const u32 cKeep = 24;  // frames an early press is kept

        // Whether a kept press starts now. `asked`: a spin was asked for this frame; `waiting`: none can start yet.
        bool update(bool on, bool asked, bool waiting) {
            if (!on) {
                mLeft = 0;
                return false;
            }
            if (asked) {
                mLeft = waiting ? cKeep : 0;
                return false;
            }
            if (mLeft == 0) {
                return false;
            }
            if (!waiting) {
                mLeft = 0;
                return true;
            }
            mLeft--;
            return false;
        }

    private:
        u32 mLeft = 0;
    };
}  // namespace PlayAids
