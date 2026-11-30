#pragma once

#include "Game/Util/TextRuns.hpp"

// The game's messages as texts in runs (TextRuns.hpp): none (TextRuns::isNone) for an id the text lacks.
namespace MR {
    class FormattedName;

    TextRuns getSystemMessageDirect(const char*);
    TextRuns getGameMessageDirect(const char*);
    TextRuns getLayoutMessageDirect(const char*);
    TextRuns getCurrentGalaxyNameOnCurrentLanguage();
    TextRuns getCurrentScenarioNameOnCurrentLanguage();
    TextRuns getRaceNameOnCurrentLanguage(int);
    // Whether the game's text has the message and its first page has a character or a tag.
    bool isExistGameMessage(const char*);
    // Line `line` of a text's first page, from *pBegin up to *pEnd (its line feed left out); false when the page has
    // fewer lines.
    bool findMessageLine(const TextRuns& rText, u32 line, TextRunPos* pBegin, TextRunPos* pEnd);
    // The lines of a text's first page (none is one empty line).
    s32 countMessageLine(const TextRuns& rText);
    // The characters a fade walks on a text's first page: a code point past U+FFFF as two, a picture as one, a number as
    // its figures, a player's name as three, a string argument as its own characters.
    s32 countMessageChar(const TextRuns& rText);
    s32 countMessageFigure(s32);
    TextRuns getGalaxyNameOnCurrentLanguage(const char*);
    TextRuns getGalaxyNameShortOnCurrentLanguage(const char*);
    TextRuns getScenarioNameOnCurrentLanguage(const char*, s32);
    void getLayoutMessageID(FormattedName&, const char*, const char*);
    void makeCometMessageID(FormattedName&, const char*);
};  // namespace MR
