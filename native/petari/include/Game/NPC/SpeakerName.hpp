#pragma once

#include <nebula_types.h>
#include <string.h>

// Who says a message, from its name: "<stage>_<speaker><number>" (AstroGalaxy_Kinopio100). Header only, for the tests.
namespace SpeakerName {
    // NebulaText's id of the speaker's name; null for a sign, a tutorial, a story page or a speaker without one (a mod's).
    inline const char* textId(const char* pFlowName) {
        struct Row {
            const char* mSpeaker;
            const char* mText;
        };
        static constexpr Row cRows[] = {
            {"Butler", "Speaker.Luma"},
            {"ButlerExplain", "Speaker.Luma"},
            {"ButlerMap", "Speaker.Luma"},
            {"Caretaker", "Speaker.Gearmo"},
            {"Caretakerr", "Speaker.Gearmo"},
            {"DemoKoopaMeetPeach", "Speaker.Bowser"},
            {"DemoRabbit", "Speaker.StarBunny"},
            {"DodoryuRabbit", "Speaker.StarBunny"},
            {"HoneyBee", "Speaker.Bee"},
            {"HoneyQueen", "Speaker.QueenBee"},
            {"Kinopio", "Speaker.Toad"},
            {"Koopa", "Speaker.Bowser"},
            {"KoopaJr", "Speaker.BowserJr"},
            {"LuigiEvent", "Speaker.Luigi"},
            {"LuigiNPC", "Speaker.Luigi"},
            {"Messenger", "Speaker.Toad"},
            {"Peach", "Speaker.Peach"},
            {"Penguin", "Speaker.Penguin"},
            {"PenguinCoach", "Speaker.Coach"},
            {"PenguinCoarch", "Speaker.Coach"},
            {"PenguinMaster", "Speaker.Penguin"},
            {"PenguinRacer", "Speaker.Penguin"},
            {"PenguinRacerLeader", "Speaker.Penguin"},
            {"PenguinSkater", "Speaker.Penguin"},
            {"PenguinStudent", "Speaker.Penguin"},
            {"Rabbit", "Speaker.StarBunny"},
            {"Rosetta", "Speaker.Rosalina"},
            {"RunawayTico", "Speaker.Luma"},
            {"SnowRabbit", "Speaker.StarBunny"},
            {"SnowRabbitCollect", "Speaker.StarBunny"},
            {"StoryDemoKameckTalk", "Speaker.Kamek"},
            {"StoryDemoKoopaTalk", "Speaker.Bowser"},
            {"StoryDemoPeachTalk", "Speaker.Peach"},
            {"StoryDemoRosettaTalk", "Speaker.Rosalina"},
            {"SyatiRing", "Speaker.Guppy"},
            {"TeresaRacer", "Speaker.Boo"},
            {"Tico", "Speaker.Luma"},
            {"TicoComet", "Speaker.Luma"},
            {"TicoCommon", "Speaker.Luma"},
            {"TicoFat", "Speaker.HungryLuma"},
            {"TicoJii", "Speaker.Luma"},
            {"TicoShop", "Speaker.HungryLuma"},
            {"TrickRabbit", "Speaker.StarBunny"},
            {"TrickRabbitFreeRun", "Speaker.StarBunny"},
        };
        if (pFlowName == nullptr) {
            return nullptr;
        }
        const char* const pUnder = strchr(pFlowName, '_');
        const char* const pSpeaker = pUnder != nullptr ? pUnder + 1 : pFlowName;
        size_t length = strlen(pSpeaker);
        while (length > 0 && pSpeaker[length - 1] >= '0' && pSpeaker[length - 1] <= '9') {
            length--;
        }
        for (const Row& rRow : cRows) {
            if (strlen(rRow.mSpeaker) == length && strncmp(rRow.mSpeaker, pSpeaker, length) == 0) {
                return rRow.mText;
            }
        }
        return nullptr;
    }
}  // namespace SpeakerName
