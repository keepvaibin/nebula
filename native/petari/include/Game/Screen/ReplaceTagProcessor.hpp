#pragma once

#include <NebulaGpu.h>
#include <nebula_math.h>

class TextRunBuffer;
struct TextRuns;

// The tags whose text is written in when the game sets a message (a text box's, LayoutCoreUtil::setTextBoxMessage) or
// makes one (a date, a time, MR::makeDateString): their texts as text runs, every other tag as its record.
namespace ReplaceTagProcessor {
    // A race time tag's text (tag 5: the race being run; another: the best time of the race it numbers), added to pDst;
    // the game's is makeRaceTimeText. Given to ReplaceRuns so that a caller may write it without the scene's race
    // manager.
    typedef void (*RaceTimeText)(TextRunBuffer* pDst, int tag);
    void makeRaceTimeText(TextRunBuffer* pDst, int tag);

    // rSrc's first page into pDst (cleared first): the player's name and race times written in, the player's picture made
    // Mario's or Luigi's, every other tag as its record.
    void ReplaceRuns(TextRunBuffer* pDst, const TextRuns& rSrc, RaceTimeText pRaceTime);
    // rSrc's first page added to pDst with each number tag that names one of the numbers (its argument index, the
    // tag's second 32-bit parameter, below numberNum) written as its figures, one that names none left out, every other
    // tag as its record.
    void ReplaceNumbers(TextRunBuffer* pDst, const TextRuns& rSrc, const s32* pNumbers, u32 numberNum);

    // A number tag's figures: tags 5 to 9 at least 2 to 6 of them, any other as many as the number has. pDst holds
    // cNumberRoom units with the terminator; returns the units written.
    const u32 cNumberRoom = 16;  // an s32 is at most 11 characters, "-2147483648"
    u32 formatNumber(char16_t* pDst, int tag, s32 number);
    // A localize tag's text added to pDst: tag 0, the player's name in the form `param` (the tag's first parameter
    // byte); any other tag, nothing.
    void addLocalizeText(TextRunBuffer* pDst, int tag, u8 param);
    // The player's name in the form `form`, Mario's or Luigi's as the file is played: a message of the game.
    TextRuns findPlayerName(u8 form);
};  // namespace ReplaceTagProcessor
