#pragma once

#include "Game/AreaObj/AreaObj.hpp"
#include "Game/Map/CollisionCode.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

class AssistAreaCube : public AreaObj {
public:
    AssistAreaCube(int type, const char* pName);
};

namespace AssistModeUtil {
    // Switch text.bin Assist safe-ground floor-code allowlist (0x40f06009):
    // Normal(0), NoSlip(3), Sand(13), Glass(14), WaterBottomH(20), WaterBottomM(21),
    // WaterBottomL(22), Wet(23), NoStampSand(30).
    constexpr u32 kAssistSafeFloorCodeMask =
        (1u << CollisionFloorCode_Normal) | (1u << CollisionFloorCode_NoSlip) | (1u << CollisionFloorCode_Sand) |
        (1u << CollisionFloorCode_Glass) | (1u << CollisionFloorCode_WaterBottomH) |
        (1u << CollisionFloorCode_WaterBottomM) | (1u << CollisionFloorCode_WaterBottomL) |
        (1u << CollisionFloorCode_Wet) | (1u << CollisionFloorCode_NoStampSand);

    inline bool isAssistSafeFloorCode(u32 floorCode) {
        return floorCode < 32u && ((kAssistSafeFloorCodeMask >> floorCode) & 1u) != 0u;
    }

    inline bool shouldUpdateAssistSafeUp(const Vec3f& up) {
        return up.squared() > 3.8146973e-6f;
    }

    inline f32 calcAssistBubbleRadius(f32 dist) {
        return dist * 0.5f / sinf(1.2566371f);
    }

    inline s32 calcAssistBubbleFlightFrames(f32 dist) {
        return std::max< s32 >(120, static_cast< s32 >(calcAssistBubbleRadius(dist) / 25.0f));
    }

    inline f32 calcAssistBubblePeakLift(f32 dist) {
        return dist * 0.36327f;
    }

    inline Vec3f evalAssistBubblePosition(const Vec3f& startPos, const Vec3f& targetPos, const Vec3f& safeUp,
                                          s32 remainingFrames, s32 durationFrames, f32 peakLift) {
        const f32 dur = static_cast< f32 >(durationFrames > 0 ? durationFrames : 120);
        const f32 t = 1.0f - static_cast< f32 >(remainingFrames) / dur;
        const f32 s = (sinf((t - 0.5f) * 3.14159265f) + 1.0f) * 0.5f;
        const f32 lift = sinf(t * 3.14159265f) * peakLift;
        return startPos * (1.0f - s) + targetPos * s + safeUp * lift;
    }

    inline u32 assistAdjustedHealthMaxOnDec(u32 health, u32 maxHealth, bool assistEligible) {
        if (assistEligible && health < 4u && maxHealth != 3u) {
            return 3u;
        }
        return maxHealth;
    }

    inline u32 assistAdjustedHealthMaxOnInc(u32 health, u32 maxHealth, bool assistEligible) {
        if (assistEligible && health == 3u) {
            return 6u;
        }
        return maxHealth;
    }

    inline bool stepAssistRegenTimer(u32& timer, bool eligible, bool isIdle) {
        if (!eligible || !isIdle) {
            timer = 0;
            return false;
        }
        timer++;
        return timer >= 120u && (timer - 120u) % 60u == 0u;
    }

    inline u32 assistCometBonusSteps(const char* pGalaxyName, s32 scenarioNo, u32 steps15s, u32 steps30s) {
        if (pGalaxyName != nullptr && std::strcmp(pGalaxyName, "EggStarGalaxy") == 0 && scenarioNo == 4) {
            return steps15s;
        }
        return steps30s;
    }
}  // namespace AssistModeUtil
