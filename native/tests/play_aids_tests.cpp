// The accessibility settings' rules, as the game uses them: the crouch that stays down, the spin asked for early, the
// balloon's size and who speaks.
#include "Game/NPC/DialogueFit.hpp"
#include "Game/NPC/SpeakerName.hpp"
#include "Game/Player/PlayAids.hpp"

#include <cstdio>
#include <cstring>

namespace {
    int failures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            failures++;
            printf("FAILED: %s\n", pWhat);
        }
    }

    void testCrouch() {
        PlayAids::CrouchToggle crouch;
        expect(crouch.update(false, true, true, true) && !crouch.update(false, false, false, true), "HOLD: the button's own state");
        crouch.update(true, false, false, true);
        expect(crouch.update(true, true, true, true), "a press crouches");
        bool down = true;
        for (int i = 0; i < 100; i++) {
            down = down && crouch.update(true, false, i < 3, true);
        }
        expect(down, "and Mario stays down with the button let go");
        expect(!crouch.update(true, true, true, true) && !crouch.update(true, false, true, true), "the next press stands up, though it is held");
        // A jump from a crouch leaves it: he lands standing.
        crouch.update(true, false, false, true);
        crouch.update(true, true, true, true);
        crouch.update(true, false, false, true);
        expect(!crouch.update(true, false, false, false) && !crouch.update(true, false, false, true), "leaving the ground stands up");
        // A ground pound: pressed in the air, held into the landing, then let go.
        expect(crouch.update(true, true, true, false) && crouch.update(true, false, true, true), "a pound's press is held through the landing");
        expect(!crouch.update(true, false, false, true), "and over when it is let go");
        // Switched off while down.
        crouch.update(true, true, true, true);
        expect(!crouch.update(false, false, false, true), "switching to HOLD stands up");
    }

    void testEarlySpin() {
        PlayAids::EarlySpin early;
        bool started = false;
        early.update(true, true, true);
        for (int i = 0; i < 10; i++) {
            started = started || early.update(true, false, true);
        }
        expect(!started, "an early spin waits");
        expect(early.update(true, false, false), "and starts when it can");
        expect(!early.update(true, false, false), "once");
        early.update(true, true, true);
        for (u32 i = 0; i < PlayAids::EarlySpin::cKeep; i++) {
            early.update(true, false, true);
        }
        expect(!early.update(true, false, false), "one asked for too long ago is forgotten");
        early.update(true, true, false);
        expect(!early.update(true, false, false), "one that started is not asked for twice");
        early.update(true, true, true);
        early.update(false, false, true);
        expect(!early.update(true, false, false), "switched off it keeps nothing");
    }

    void testDialogue() {
        expect(DialogueFit::grown(80.0f, 100.0f) == 0.0f && DialogueFit::grown(130.0f, 100.0f) == 30.0f, "a box grows by what its text needs");
        expect(DialogueFit::balloonScale(1.5f, 200.0f, 600.0f) == 1.5f, "a short balloon is as large as asked");
        expect(DialogueFit::balloonScale(1.8f, 400.0f, 600.0f) == 1.5f, "but no wider than the screen");
        expect(DialogueFit::balloonScale(1.8f, 700.0f, 600.0f) == 1.0f, "and never smaller for it");
        expect(DialogueFit::balloonScale(0.8f, 700.0f, 600.0f) == 0.8f, "a smaller one is as asked");
    }

    void testSpeakers() {
        const auto is = [](const char* pFlow, const char* pText) {
            const char* const pGot = SpeakerName::textId(pFlow);
            return pText == nullptr ? pGot == nullptr : pGot != nullptr && strcmp(pGot, pText) == 0;
        };
        expect(is("AstroGalaxy_Kinopio100", "Speaker.Toad"), "Toad");
        expect(is("Common_TicoFat000", "Speaker.HungryLuma") && is("Common_Tico000", "Speaker.Luma"), "a Hungry Luma is not a Luma");
        expect(is("HeavensDoorGalaxy_TrickRabbitFreeRun001", "Speaker.StarBunny"), "a Star Bunny");
        expect(is("AstroGalaxy_Rosetta012", "Speaker.Rosalina"), "Rosalina");
        expect(is("EggStarGalaxy_SignBoard003", nullptr) && is("Common_TamakoroTutorial007", nullptr) && is(nullptr, nullptr) && is("", nullptr) &&
                   is("MyMod_NewFriend001", nullptr),
               "a sign, a tutorial and an unknown speaker have no name");
    }
}  // namespace

int main() {
    testCrouch();
    testEarlySpin();
    testDialogue();
    testSpeakers();
    if (failures == 0) {
        printf("play aids: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
