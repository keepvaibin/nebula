#pragma once

#include "Game/Ui/TagProcessorBase.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/MessageTag.hpp"
#include <NebulaGpuTypes.h>

namespace Ui {
    class TextBox;
}  // namespace Ui

class CustomTagAlphaCtrl {
public:
    CustomTagAlphaCtrl();

    void init(u32, f32, f32, s32, s32);
    u8 alpha() const;
    void update();
    bool isEnd() const;

    s32 mStartDelay;
    s32 mEndDelay;
    s32 mFrame;
    s32 mCharIndex;
    s32 mWaitTime;
    u32 mCharCount;
    bool mEnabled;
    f32 mCharInterval;
    f32 mFadeSpeed;
};

// A message box's processor: each tag of its text in runs met as its record, by the group functions; a code under ' '
// as the base processor meets it (a line feed, a tab).
class CustomTagProcessor : public Ui::TagProcessorBase< char16_t > {
public:
    CustomTagProcessor(Ui::TextBox*);

    virtual ~CustomTagProcessor();
    // The box's own text begins: the walk starts again (a text a tag writes in is printed by the same processor).
    virtual void BeginPrintRuns(const TextRuns* pText) override;
    virtual bool NextCharAlpha(u8* pAlpha) override;
    virtual Operation ProcessRunTag(const MessageTagRecord& rTag, ContextType* pContext) override;
    virtual Operation CalcRectRunTag(Ui::Rect* pRect, const MessageTagRecord& rTag, ContextType* pContext) override;
    Operation runTag(Ui::Rect* pRect, const MessageTagRecord& rTag, ContextType* pContext);
    // The rectangle of the page's text after the tag (the display group's offset and centre measure it).
    void calcRestRect(const Ui::TextWriterBase< char16_t >& rWriter, Ui::Rect* pRect, ContextType* pContext) const;

    // The box's number or string argument `index` (its tags of group 6 or 7 that name it, up to four): a number tag's
    // value, a string tag's argument (a copy of rString, a text in runs).
    void setArgNumber(s32, s32);
    void setArgString(const TextRuns& rString, s32 index);
    void initAlpha(f32, f32, s32, s32);
    // A text a tag writes in (its first page) at the cursor, or measured into pRect.
    void writeText(Ui::Rect* pRect, const TextRuns& rText, ContextType* pContext);
    Operation exeDisplayGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeSoundGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exePictureGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeFontSizeGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeSystemGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeLocalizeGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeNumberGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeStringGroup(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeSystemGroupColor(Ui::Rect*, int, ContextType*);
    Operation exeSystemGroupRuby(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeDisplayGroupWait(Ui::Rect*, u16, ContextType*);
    Operation exeDisplayGroupOffset(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeDisplayGroupCenter(Ui::Rect*, const MessageTagView&, ContextType*);
    Operation exeFontGroup(Ui::Rect*, const MessageTagView&, ContextType*);

    struct Impl {
        struct GroupFunctionInfo {
            u8 mGroup;
            Operation (CustomTagProcessor::*mFunction)(Ui::Rect*, const MessageTagView&, ContextType*);
        };

        static GroupFunctionInfo* findGroupFunctionInfo(int);
        static GroupFunctionInfo sGroupFunctionTable[];
    };

    bool mIsShadow;
    bool mIsText;
    bool mIsInfo;
    bool mNoCharSpace;
    // True while the step walks the text (MR::nextStepTagProcessorRecursive, TextBox::PrintSilent): the sound tags are
    // played there, never from the draw (P-214).
    bool mIsSoundPass;
    // The spin's input's picture code for the Wii Remote's picture tag in the box's text, 0 for the remote's own
    // (BeginPrintRuns: a line that teaches a shake, with no remote in hand; F-001).
    u16 mSpinCode;
    CustomTagAlphaCtrl mAlphaCtrl;
    Ui::TextBox* mTextBox;
    // Which of the message's sound tags have played, one entry a tag (P-201): sized to the box's sound tags at
    // initAlpha, grown if a walk meets more.
    MR::GrowBuffer< bool > mPlayedSounds;
    u32 mSoundNum;
    u32 mSoundIndex;
    u8 mColorIndex;
    NebulaColor8 mColorMappingMin;
    NebulaColor8 mColorMappingMax;
    f32 mRubyFontWidth;
    f32 mRubyFontHeight;
    f32 mFontWidth;
    f32 mFontHeight;
};
