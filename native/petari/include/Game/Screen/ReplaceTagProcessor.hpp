#pragma once

#include <cstdarg>

class MessageEditorMessageTag;
class TextRunBuffer;
struct TextRuns;

namespace MR {
    class Text16;
}  // namespace MR

namespace ReplaceTagProcessor {
    // A race time tag's text (tag 5: the race being run; another: the best time of the race it numbers), into rText; the
    // game's is makeRaceTimeText. Given to Replace so that a caller may write it without the scene's race manager.
    typedef const char16_t* (*RaceTimeText)(MR::Text16& rText, int tag);
    const char16_t* makeRaceTimeText(MR::Text16& rText, int tag);

    // The code units Replace writes for pSrc, with the terminator.
    u32 getReplaceRoom(const char16_t* pSrc, RaceTimeText pRaceTime);
    // pSrc's first page with the player's name, race times and the player's picture written in.
    u32 Replace(char16_t* pDst, const char16_t* pSrc, RaceTimeText pRaceTime);
    // The same in runs: the replaced tags' texts as text runs (each read once into runs), the picture as its record;
    // every other tag as its record. No text is written in the form of version 1.
    void ReplaceRuns(TextRunBuffer* pDst, const char16_t* pSrc, RaceTimeText pRaceTime);
    // The same of a text in runs (a screen's own, built with TextRunBuffer).
    void ReplaceRuns(TextRunBuffer* pDst, const TextRuns& rSrc, RaceTimeText pRaceTime);
    // argCount is the number of arguments args holds; a tag naming a later one gives the empty text.
    u32 ReplaceArgs(char16_t* pDst, const char16_t* pSrc, va_list args, u32 argCount);
    u32 exePictureGroup(char16_t* pDst, const MessageEditorMessageTag& rTag);
    u32 exeStringGroup(char16_t* pDst, const MessageEditorMessageTag& rTag, va_list args, u32 argCount);
    // The code units exeStringGroup writes for the tag, without the terminator.
    u32 getStringGroupRoom(const MessageEditorMessageTag& rTag, va_list args, u32 argCount);
    u32 exeNumberGroup(char16_t* pDst, const MessageEditorMessageTag& rTag, va_list args, u32 argCount);
    u32 exeLocalizeGroup(char16_t* pDst, const MessageEditorMessageTag& rTag);
    // The code units exeLocalizeGroup writes for the tag, with the terminator.
    u32 getLocalizeGroupRoom(const MessageEditorMessageTag& rTag);
    // The same of a localize tag by its number and its first parameter byte (a text in runs gives them from its record).
    u32 exeLocalizeTag(char16_t* pDst, int tag, u8 param);
    u32 getLocalizeTagRoom(int tag, u8 param);
    u32 exeLocalizeGroupPlayerName(char16_t* pDst, u8 form);
    u32 exeRaceTimeGroup(char16_t* pDst, const MessageEditorMessageTag& rTag, RaceTimeText pRaceTime);
    // The code units exeRaceTimeGroup writes for the tag, without the terminator.
    u32 getRaceTimeGroupRoom(const MessageEditorMessageTag& rTag, RaceTimeText pRaceTime);
};  // namespace ReplaceTagProcessor

namespace ReplaceTagFunction {
    // Writes pFormat with its tags replaced into pDst (length units with the terminator, cut to fit) and returns the
    // whole text's units without the terminator, cut or not. A null pDst only measures. argCount is how many
    // arguments follow.
    u32 ReplaceArgs(char16_t* pDst, s32 length, const char16_t* pFormat, u32 argCount, ...);
};  // namespace ReplaceTagFunction
