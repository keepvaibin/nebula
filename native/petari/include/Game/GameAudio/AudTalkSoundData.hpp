#pragma once


class SoundID;

namespace AudTalkSoundData {
    // The talk voice a message's sound number names: the game's table, then the voices added; anonymous for none.
    SoundID getSoundIDFromTalkSoundNo(s32);
    // A talk voice after the game's and those added before it (P-192: a byte into the game's 162, so an added character
    // had no voice of its own); the sound number a message names it by.
    s32 addTalkSound(SoundID soundID);
};  // namespace AudTalkSoundData
