#pragma once

#include "Game/Util/TextRuns.hpp"

namespace Ui {
    class TextBox;
}  // namespace Ui

namespace MR {
    template < class T >
    struct GrowBuffer;
}  // namespace MR

// Nebula's own text (its questions, buttons and achievements) in the played language. In order:
//  1. the language folder's MessageData/NebulaText.txt, from a mod, a Riivolution patch or a translation;
//  2. Nebula's own translation for that folder (localization/NebulaText.tsv), or for the language the file names;
//  3. the folder's sister language (UsFrench and EuFrench, ...), then American English.
// {galaxy:Name} in a text becomes that galaxy's name in the game's own text. docs/modding/how-tos/changing-nebulas-text.md has the details.
namespace NebulaText {
    // The text for `pId`, tokens expanded, into pDst (at most `capacity` units with the terminator); its length.
    s32 get(char16_t* pDst, s32 capacity, const char* pId);
    // The units get gives for `pId`, without the terminator: get with one more than this has all of it.
    s32 length(const char* pId);
    // All of the text for `pId` in pText (which grows to hold it); pText's items.
    const char16_t* get(MR::GrowBuffer< char16_t >* pText, const char* pId);
    // Whether any of those has a text for `pId`.
    bool has(const char* pId);
    // A row's American English words as the table holds them, its {names} unfilled (the game's log, which is English);
    // null when there is no such row.
    const char16_t* english(const char* pId);
    // A talk in the game's balloon for MessageData (Nebula_<id>), its pages in the played language: AchievementLuma
    // (LumaGreeting, then LumaBoard); none for another id.
    TextRuns getTalk(const char* pId);
    // Whether rText is the talk getTalk gave.
    bool isTalk(const TextRuns& rText);
    // TalkTextFormer, as a talk shows in pBox: a talk of getTalk's has its lines broken where they would run past the
    // box, as the box measures them (font, size, spacing), and *pText is the talk then. Other text is left alone.
    void fitTalk(TextRuns* pText, Ui::TextBox* pBox);
    // The settings fit test (MR::checkSettingsFit): the table's column `column` in place of the played language's, no
    // override file read; that column's language, or null past the last. -1: the played language again (null).
    const char* checkLanguage(s32 column);
};  // namespace NebulaText
