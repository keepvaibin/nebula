#pragma once

#include <nebula_types.h>

namespace ParticleEase {
    // How much of its full size and alpha a particle has at its step `age` (0 its first) of `life` steps, when it comes in
    // over the first `share` of them: a smooth rise (3t^2 - 2t^3) that shows something on the first step and is 1 from the
    // share's end on.
    constexpr f32 in(s32 age, s32 life, f32 share) {
        const f32 steps = share * static_cast< f32 >(life);
        const f32 at = static_cast< f32 >(age + 1);
        if (!(at < steps)) {
            return 1.0f;
        }
        const f32 t = at / steps;
        return t * t * (3.0f - 2.0f * t);
    }
}  // namespace ParticleEase
