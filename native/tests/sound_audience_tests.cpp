// SPDX-License-Identifier: GPL-3.0-only
// Where a sound is heard from (SoundAudience): its movement's pitch arrives whatever it left from, its place goes out in
// metres from the listener, and what is between the two hides it, with a bounded number of tries a frame.
#include "Game/Sound/SoundAudience.hpp"
#include "Game/Sound/StdSoundInfo.hpp"
#include "Game/System/NebulaArena.hpp"

#include <math.h>
#include <stdio.h>

// SoundAudience::startAudible's, not called here (the table would be the archive's).
const SoundAudibleSwitches StdSoundInfo::cAllAudible = {};
const SoundAudibleSwitches& StdSoundInfo::getAudibleSwitches(SoundID) const {
    return cAllAudible;
}

namespace {
    int sFailures;
    int sTries;
    bool sWall;
    Vec3f sTo;

    void expect(bool ok, const char* pWhat, f32 value = 0.0f) {
        if (!ok) {
            printf("FAIL %s (%g)\n", pWhat, value);
            sFailures++;
        }
    }

    bool near(f32 a, f32 b, f32 by) {
        return fabsf(a - b) <= by;
    }

    bool blocked(const Vec3f&, const Vec3f& rTo) {
        sTries++;
        sTo.set(rTo);
        return sWall;
    }

    SoundAudibleSwitches switches(f32 doppler) {
        SoundAudibleSwitches all = {};
        all.mFlags = SoundAudibleSwitches::VOLUME | SoundAudibleSwitches::PAN | SoundAudibleSwitches::DOLBY;
        all.mFarScale = 1.0f;
        all.mDopplerPower = doppler;
        return all;
    }

    // One frame of a sound at `rPos`: its values out of the mix.
    SoundParams frame(SoundAudience& rAudience, SoundAudible& rSound, const Vec3f& rPos) {
        rAudience.beginFrame();
        rSound.setPos(rPos);
        rSound.calc();
        rAudience.calcPriority(&rSound);
        rAudience.mixChannelOut(SoundParams(), &rSound, 0);
        return rSound.getOuterParams(0);
    }

    void pitchArrives() {
        SoundAudience audience;
        audience.setListenerCount(1);
        SoundAudible sound;
        sound.start(Vec3f(0.0f, 0.0f, -9000.0f), switches(1.0f), 1);
        // Still, then straight at the listener at 1500 units a frame, half the speed of sound: the pitch doubles, more than
        // the 1.5 one frame may change it by.
        f32 pitch = frame(audience, sound, Vec3f(0.0f, 0.0f, -9000.0f)).mPitch;
        expect(near(pitch, 1.0f, 1e-3f), "a sound at rest keeps its pitch", pitch);
        pitch = frame(audience, sound, Vec3f(0.0f, 0.0f, -7500.0f)).mPitch;
        expect(near(pitch, 1.5f, 1e-3f), "a jump of pitch goes as far as one frame may take it", pitch);
        pitch = frame(audience, sound, Vec3f(0.0f, 0.0f, -6000.0f)).mPitch;
        expect(near(pitch, 2.0f, 1e-2f), "and arrives in the next", pitch);
        // It stops: the pitch comes back (it used to stay where it was for the rest of the sound).
        frame(audience, sound, Vec3f(0.0f, 0.0f, -6000.0f));
        pitch = frame(audience, sound, Vec3f(0.0f, 0.0f, -6000.0f)).mPitch;
        expect(near(pitch, 1.0f, 1e-3f), "a sound that stops has its own pitch again", pitch);
        // Faster than sound: a number, in range, and back again.
        f32 z = -60000.0f;
        for (s32 i = 0; i < 8; i++) {
            z += 6000.0f;
            pitch = frame(audience, sound, Vec3f(0.0f, 0.0f, z)).mPitch;
            expect(pitch >= 0.25f && pitch <= 4.0f, "past the speed of sound the pitch is still one", pitch);
        }
        for (s32 i = 0; i < 12; i++) {
            pitch = frame(audience, sound, Vec3f(0.0f, 0.0f, z)).mPitch;
        }
        expect(near(pitch, 1.0f, 1e-3f), "and its own once it is still", pitch);
        // No doppler power: never.
        SoundAudible still;
        still.start(Vec3f(0.0f, 0.0f, -9000.0f), switches(0.0f), 1);
        frame(audience, still, Vec3f(0.0f, 0.0f, -9000.0f));
        expect(frame(audience, still, Vec3f(0.0f, 0.0f, -7000.0f)).mPitch == 1.0f, "a sound without it keeps its pitch moving");
    }

    void placeGoesOut() {
        SoundAudience audience;
        audience.setListenerCount(1);
        SoundAudible sound;
        sound.start(Vec3f(300.0f, 500.0f, -700.0f), switches(0.0f), 1);
        const SoundPlace place = frame(audience, sound, Vec3f(300.0f, 500.0f, -700.0f)).mPlace;
        expect(place.mSet != 0, "a positional sound has a place");
        expect(near(place.mRight, 3.0f, 1e-3f) && near(place.mUp, 5.0f, 1e-3f) && near(place.mBehind, -7.0f, 1e-3f),
               "in metres to the right, up and behind", place.mUp);
        expect(place.mOcclusion == 0.0f, "with nothing to ask, nothing hides it");
        // A sound the data gives no pan and no rear has none.
        SoundAudibleSwitches flat = switches(0.0f);
        flat.mFlags = SoundAudibleSwitches::VOLUME;
        SoundAudible everywhere;
        everywhere.start(Vec3f(300.0f, 0.0f, 0.0f), flat, 1);
        expect(frame(audience, everywhere, Vec3f(300.0f, 0.0f, 0.0f)).mPlace.mSet == 0, "a sound heard everywhere has none");
        // Two sounds' values combined keep the inner one's place.
        SoundParams a, b, both;
        a.mPlace.mSet = 1;
        a.mPlace.mUp = 1.0f;
        both.combine(a, b);
        expect(both.mPlace.mUp == 1.0f, "the outer place when the inner has none");
        b.mPlace.mSet = 1;
        b.mPlace.mUp = 2.0f;
        both.combine(a, b);
        expect(both.mPlace.mUp == 2.0f, "else the inner one's");
    }

    void wallsHide() {
        SoundAudience audience;
        audience.setListenerCount(1);
        audience.setBlocked(&blocked);
        sWall = true;
        sTries = 0;
        SoundAudible sound;
        sound.start(Vec3f(0.0f, 0.0f, -2000.0f), switches(0.0f), 1);
        const Vec3f at(0.0f, 0.0f, -2000.0f);
        expect(frame(audience, sound, at).mPlace.mOcclusion == 1.0f, "a sound that starts behind a wall is hidden at once");
        expect(near(sTo.z, -1850.0f, 1.0f), "the way ends short of what makes the sound", sTo.z);
        sWall = false;
        f32 last = 1.0f;
        s32 frames = 0;
        f32 most = 0.0f;
        while (last > 0.0f && frames < 60) {
            const f32 now = frame(audience, sound, at).mPlace.mOcclusion;
            most = last - now > most ? last - now : most;
            last = now;
            frames++;
        }
        expect(last == 0.0f && frames > 10 && frames < 30, "it comes out over about a quarter of a second", static_cast< f32 >(frames));
        expect(most < 0.1f, "with no step", most);
        // Sixty sounds: six tries a frame, and every one gets its turn.
        static SoundAudible many[60];
        for (SoundAudible& rOne : many) {
            rOne.start(at, switches(0.0f), 1);
        }
        sWall = true;
        s32 hidden = 0;
        for (s32 f = 0; f < 60; f++) {
            sTries = 0;
            audience.beginFrame();
            for (SoundAudible& rOne : many) {
                rOne.calc();
                audience.calcPriority(&rOne);
                audience.mixChannelOut(SoundParams(), &rOne, 0);
            }
            expect(sTries <= SoundAudience::cRaysPerFrame, "no more tries a frame than its share", static_cast< f32 >(sTries));
        }
        for (SoundAudible& rOne : many) {
            hidden += rOne.mOcclusionTarget == 1.0f ? 1 : 0;
        }
        expect(hidden >= 48, "every sound gets its turn", static_cast< f32 >(hidden));
        // One within arm's reach of the listener is not asked about.
        sTries = 0;
        SoundAudible close;
        close.start(Vec3f(0.0f, 100.0f, 0.0f), switches(0.0f), 1);
        frame(audience, close, Vec3f(0.0f, 100.0f, 0.0f));
        expect(sTries == 0, "a sound at the listener needs no way");
    }
}  // namespace

int main() {
    NebulaArena::create(nullptr);
    pitchArrives();
    placeGoesOut();
    wallsHide();
    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("sound audience: all passed\n");
    return 0;
}
