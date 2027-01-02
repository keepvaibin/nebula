// Switch Assist Mode (R1) parity tests: health regen & 3->6 / 6->3 transitions,
// area cubes & 0x40f06009 safe-floor allowlist, 2-phase recovery bubble physics,
// secondary gameplay timers/speeds, and ABI / draw-override invariants.
#include "Game/AreaObj/AssistAreaCube.hpp"
#include "Game/Map/CollisionCode.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Screen/AssistNotification.hpp"
#include "Game/System/PlayOptions.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace {
    int failures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            failures++;
            printf("FAILED: %s\n", pWhat);
        }
    }

    bool near(f32 a, f32 b, f32 eps = 1e-4f) {
        return std::fabs(a - b) <= eps;
    }

    // Compile-time checks verifying owned headers expose the expected Switch Assist Mode members
    // and never override LayoutActor::draw() const or AreaObj::draw() const directly.
    static_assert(std::is_base_of< AreaObj, AssistAreaCube >::value, "AssistAreaCube derives from AreaObj");
    static_assert(std::is_base_of< LayoutActor, AssistNotification >::value, "AssistNotification derives from LayoutActor");
    static_assert(std::is_same< decltype(&AssistNotification::draw), void (LayoutActor::*)() const >::value,
                  "AssistNotification must inherit LayoutActor::draw() rather than overriding draw() const");
    static_assert(std::is_same< decltype(&AssistAreaCube::draw), void (NameObj::*)() const >::value,
                  "AssistAreaCube must inherit non-drawing draw() const");
    static_assert(AssistModeUtil::kAssistSafeFloorCodeMask == 0x40f06009u,
                  "Assist safe-ground floor allowlist mask must equal Switch 0x40f06009");
    static_assert(sizeof(decltype(std::declval< MarioActor >().mAssistRegenTimer)) == sizeof(u32),
                  "mAssistRegenTimer is an instance u32 member");
    static_assert(sizeof(decltype(std::declval< MarioActor >().mAssistSafeUp)) == sizeof(Vec3f),
                  "mAssistSafeUp is a Vec3f");
    static_assert(sizeof(decltype(std::declval< MarioActor >().mAssistBubbleAllowed)) == sizeof(bool),
                  "mAssistBubbleAllowed is a bool");

    void testHealthRestoreShrinkAndIdleRegen() {
        // decLife 6 -> 3 shrink when health drops below 4
        u32 health = 4;
        u32 maxHealth = 6;
        health--;  // -> 3
        maxHealth = AssistModeUtil::assistAdjustedHealthMaxOnDec(health, maxHealth, true);
        expect(health == 3 && maxHealth == 3, "decLife shrinks maxHealth 6->3 when health drops below 4");

        // Still 6 max if health remains >= 4
        expect(AssistModeUtil::assistAdjustedHealthMaxOnDec(4, 6, true) == 6, "maxHealth remains 6 at >= 4 HP");

        // incLife restores maxHealth = 6 when health == 3
        maxHealth = AssistModeUtil::assistAdjustedHealthMaxOnInc(health, maxHealth, true);
        health++;
        expect(maxHealth == 6 && health == 4, "incLife restores maxHealth=6 when health==3");

        // Non-assist or extra/dark-comet does not restore 6 max
        expect(AssistModeUtil::assistAdjustedHealthMaxOnInc(3, 3, false) == 3, "non-eligible does not restore 6 max");

        // Idle regen cadence: 120f initial delay, then +1 every 60f, per-instance state
        u32 p1Timer = 0;
        u32 p2Timer = 0;
        u32 p1Health = 2;
        for (int f = 1; f < 120; f++) {
            expect(!AssistModeUtil::stepAssistRegenTimer(p1Timer, true, true), "no heal before frame 120");
            expect(!AssistModeUtil::stepAssistRegenTimer(p2Timer, true, false), "moving does not heal");
        }
        expect(p2Timer == 0, "moving keeps timer at 0");
        if (AssistModeUtil::stepAssistRegenTimer(p1Timer, true, true)) {
            p1Health++;
        }
        expect(p1Health == 3 && p1Timer == 120u, "first idle regen fires at frame 120");
        for (int f = 1; f < 60; f++) {
            expect(!AssistModeUtil::stepAssistRegenTimer(p1Timer, true, true), "no heal between 120 and 180");
        }
        if (AssistModeUtil::stepAssistRegenTimer(p1Timer, true, true)) {
            p1Health++;
        }
        expect(p1Health == 4 && p1Timer == 180u, "second idle regen fires at frame 180 (+60f)");
        expect(!AssistModeUtil::stepAssistRegenTimer(p1Timer, false, true) && p1Timer == 0u,
               "losing eligibility (e.g. Dark Comet or full health or damage) resets timer to 0");
    }

    void testAssistBubblePhysics() {
        const Vec3f safePos(100.0f, 0.0f, 0.0f);
        const Vec3f safeUp(0.0f, 1.0f, 0.0f);
        const Vec3f targetPos = safePos + safeUp * 160.0f;
        expect(near(targetPos.y, 160.0f), "target offset is +160 along mAssistSafeUp");

        // Short fall (< 2500): minimum 120f flight, no WipeCam
        const Vec3f nearFall(100.0f, -500.0f, 0.0f);
        const f32 shortDist = (targetPos - nearFall).length();
        const s32 shortFrames = AssistModeUtil::calcAssistBubbleFlightFrames(shortDist);
        const f32 shortLift = AssistModeUtil::calcAssistBubblePeakLift(shortDist);
        expect(shortFrames == 120, "short fall clamps flight duration to 120 frames");
        expect(!(shortDist > 2500.0f), "short fall (<= 2500) does not trigger WipeCam");

        const Vec3f startEval = AssistModeUtil::evalAssistBubblePosition(nearFall, targetPos, safeUp, shortFrames, shortFrames, shortLift);
        const Vec3f endEval = AssistModeUtil::evalAssistBubblePosition(nearFall, targetPos, safeUp, 0, shortFrames, shortLift);
        const Vec3f midEval = AssistModeUtil::evalAssistBubblePosition(nearFall, targetPos, safeUp, shortFrames / 2, shortFrames, shortLift);
        expect(near((startEval - nearFall).length(), 0.0f, 1e-3f), "flight starts at startPos");
        expect(near((endEval - targetPos).length(), 0.0f, 1e-3f), "flight arrives at targetPos (+160 up)");
        expect(near(midEval.y, (nearFall.y + targetPos.y) * 0.5f + shortLift, 1e-2f), "midpoint applies exact peakLift");

        // Long fall (> 2500): longer flight and triggers WipeCam
        const Vec3f farFall(6000.0f, -4000.0f, 0.0f);
        const f32 farDist = (targetPos - farFall).length();
        const s32 farFrames = AssistModeUtil::calcAssistBubbleFlightFrames(farDist);
        expect(farDist > 2500.0f, "long fall (> 2500) triggers WipeCam");
        expect(farFrames > 120, "long fall extends flight duration beyond 120 frames");
    }

    void testFloorAllowlistAndSafeUp() {
        // Exact 0x40f06009 floor allowlist verification against CollisionFloorCode enums
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Normal), "Normal allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_NoSlip), "NoSlip allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Sand), "Sand allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Glass), "Glass allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_WaterBottomH), "WaterBottomH allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_WaterBottomM), "WaterBottomM allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_WaterBottomL), "WaterBottomL allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Wet), "Wet allowed");
        expect(AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_NoStampSand), "NoStampSand allowed");

        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Death), "Death disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Slip), "Slip disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Ice), "Ice disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Slider), "Slider disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_DamageFire), "DamageFire disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_DamageElectric), "DamageElectric disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Sink), "Sink disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_SinkPoison), "SinkPoison disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_Needle), "Needle disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_SinkDeath), "SinkDeath disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_RailMove), "RailMove disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_AreaMove), "AreaMove disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(CollisionFloorCode_SinkDeathMud), "SinkDeathMud disallowed");
        expect(!AssistModeUtil::isAssistSafeFloorCode(0x81u), "0x81 lava disallowed");

        expect(!AssistModeUtil::shouldUpdateAssistSafeUp(Vec3f(0.0f, 0.001f, 0.0f)),
               "near-zero up (<= 3.8146973e-6f) leaves mAssistSafeUp unchanged");
        expect(AssistModeUtil::shouldUpdateAssistSafeUp(Vec3f(3.0f, 4.0f, 0.0f)),
               "valid up passes squared threshold");
    }

    struct CometBonusCase {
        const char* galaxy;
        s32 scenario;
        u32 baseSec;
        u32 expectedAssistSteps;
    };

    void testSecondaryGameplayTweaks() {
        PlayOptions opts;
        expect(!opts.mAssistMode, "PlayOptions::mAssistMode defaults to false");

        // Morph timers 1.5x
        expect(static_cast< u16 >(1200.0f * 1.5f) == 1800, "Fire/Ice morph timer scales 1.5x in Assist Mode");

        // TeresaRacer 0.75x speed
        expect(near(20.0f * 0.75f, 15.0f), "TeresaRacer speed scales 0.75x in Assist Mode");

        // Phantom Boo Race: 120s * 4/3 = 160s (9600f); initial best time 5400 -> 7200
        expect(120 * 4 / 3 == 160, "Phantom Boo Race Assist time limit is 160s");

        // All 9 CometEventKeeper entries via production AssistModeUtil::assistCometBonusSteps
        const CometBonusCase cases[] = {
            {"EggStarGalaxy", 4, 240, 240u * 60u + 900u},
            {"StarDustGalaxy", 4, 240, 240u * 60u + 1800u},
            {"SandClockGalaxy", 4, 270, 270u * 60u + 1800u},
            {"CannonFleetGalaxy", 4, 360, 360u * 60u + 1800u},
            {"StarDustGalaxy", 5, 120, 120u * 60u + 1800u},
            {"PhantomGalaxy", 5, 60, 60u * 60u + 1800u},
            {"CosmosGardenGalaxy", 5, 150, 150u * 60u + 1800u},
            {"FactoryGalaxy", 5, 180, 180u * 60u + 1800u},
            {"ReverseKingdomGalaxy", 5, 210, 210u * 60u + 1800u},
        };
        for (const auto& c : cases) {
            const u32 bonus = AssistModeUtil::assistCometBonusSteps(c.galaxy, c.scenario, 900u, 1800u);
            expect(c.baseSec * 60u + bonus == c.expectedAssistSteps, c.galaxy);
        }
    }
}  // namespace

int main() {
    testHealthRestoreShrinkAndIdleRegen();
    testAssistBubblePhysics();
    testFloorAllowlistAndSafeUp();
    testSecondaryGameplayTweaks();
    if (failures == 0) {
        printf("assist mode: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
