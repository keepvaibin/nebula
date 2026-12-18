#include "Game/Screen/CustomTagProcessor.hpp"
#include "Game/Screen/NebulaIcons.hpp"
#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/System/Language.hpp"
#include "Game/Util/ByteView.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include <algorithm>
#include <Game/Ui/Material.hpp>
#include <Game/Ui/TextBox.hpp>
#include <Game/Ui/TextWriterBase.hpp>

namespace {
    const f32 mRubyBaseLineOffset = 3.0f;
    const f32 mRubyCharSpace = 2.0f;

    NebulaColor8 sTextColor[] = {{255, 255, 255, 255}, {220, 130, 130, 255}, {80, 170, 80, 255},   {80, 140, 210, 255},
                            {235, 200, 0, 255},   {180, 110, 200, 255}, {255, 190, 190, 255}, {110, 243, 70, 255},
                            {120, 255, 255, 255}, {255, 255, 80, 255},  {251, 188, 250, 255}, {190, 190, 200, 255}};


    u8 clampU8(s32 value);

    // The picture tag of the Wii Remote (the picture font's 0x33). Most of the game's lines with it teach a shake ("Shake
    // [remote] to skate"): with no remote in hand they show the spin's input (F-001, NebulaIcons::spinCode). These lines
    // name it for something else and keep it: the remote itself (the co-op tip, the connection errors), pointing it at the
    // screen, and tilting or twisting it (the Star Ball and the Ray). Ids, not words: the same in every language, and a
    // mod's words for one of these lines keep its id.
    const u16 cRemotePicture = 3;
    const char* const cRemoteNotShaken[] = {
        "2PGuidance001", "CONT_01", "CONT_10", "CONT_10_2",                                                    // the remote
        "AstroDome_Butler012", "Common_SurfingTutorial001", "DiskGardenZone_Tico001", "Layout_PointerGuidanceFrame1",
        "Layout_PointerGuidanceFrame2", "PeachCastleGardenGalaxy_Kinopio013",                                   // point it
        "Common_SurfingTutorial003", "Common_SurfingTutorial005", "Common_TamakoroTutorial004", "Common_TamakoroTutorial006",
        "HellBallZone_SignBoard001", "HellBallZone_SignBoard002", "SurfingLv2Galaxy_Penguin007", "TamakoroExBZone_SignBoard001",
        "TamakoroExBZone_SignBoard002",                                                                         // tilt it
    };

    // Whether `rText` shows the remote's picture to teach a shake: it has the picture, and it is none of the lines above.
    bool teachesShake(const TextRuns& rText) {
        bool remote = false;
        for (u32 r = 0; r < rText.mRunNum && !remote; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            if (rRun.mKind != MessageRunKind_Text) {
                const MessageTagRecord& rTag = rText.getTag(rRun);
                remote = rTag.mGroup == MessageTagGroup_Picture && rTag.mTag == cRemotePicture;
            }
        }
        if (!remote) {
            return false;
        }
        for (const char* pId : cRemoteNotShaken) {
            if (MR::getGameMessageDirect(pId).mRuns == rText.mRuns) {
                return false;
            }
        }
        return true;
    }

    NebulaColor8 toColor8(const Ui::StageColor& color) {
        NebulaColor8 result;
        result.r = clampU8(Ui::StageColorInt(color.r));
        result.g = clampU8(Ui::StageColorInt(color.g));
        result.b = clampU8(Ui::StageColorInt(color.b));
        result.a = clampU8(Ui::StageColorInt(color.a));
        return result;
    }

    u8 clampU8(s32 value) {
        return value < 0 ? 0 : value > 255 ? 255 : value;
    }

    const NebulaColor8& getTextColor(s32 index) {
        // A colour number past the table (an edited message) is the default colour.
        if (index < 0 || index >= ARRAY_SIZE(::sTextColor)) {
            index = 0;
        }

        return ::sTextColor[index];
    }

    void setTextColor(Ui::TextWriterBase< char16_t >* writer, s32 index) {
        NebulaColor8 color = getTextColor(index);
        color.a = writer->GetTextColor().a;
        writer->SetTextColor(color);
    }
};  // namespace

CustomTagAlphaCtrl::CustomTagAlphaCtrl() : mStartDelay(), mEndDelay(), mFrame() {
    mCharInterval = 0.0f;
    mFadeSpeed = 0.0f;
    mCharIndex = 0;
    mCharCount = 0;
    mWaitTime = 0;
    mEnabled = false;
}

void CustomTagAlphaCtrl::init(u32 count, f32 speed, f32 interval, s32 startDelay, s32 endDelay) {
    if (0.0f == speed) {
        mEnabled = false;
        return;
    }

    mEnabled = true;
    mFrame = -startDelay;
    mCharIndex = 0;
    mCharInterval = interval;
    mFadeSpeed = speed;
    mCharCount = count;
    mWaitTime = 0;
    mStartDelay = startDelay;
    mEndDelay = endDelay;
}

u8 CustomTagAlphaCtrl::alpha() const {
    if (mEnabled) {
        f32 value = mFadeSpeed * (mFrame - mWaitTime) - mCharIndex * mCharInterval;
        return (s32)(255.0f * std::max(0.0f, std::min(1.0f, value)));
    }

    return 255;
}

void CustomTagAlphaCtrl::update() {
    s32 delay = mWaitTime + mEndDelay;
    mFrame = std::min(mFrame + 1, static_cast< s32 >((1.0f + mCharCount * mCharInterval) / mFadeSpeed) + delay);
}

bool CustomTagAlphaCtrl::isEnd() const {
    if (mEnabled) {
        s32 frame = mFrame;
        s32 delay = mWaitTime + mEndDelay;
        return frame >= static_cast< s32 >((1.0f + mCharCount * mCharInterval) / mFadeSpeed) + delay;
    }

    return true;
}

CustomTagProcessor::Impl::GroupFunctionInfo CustomTagProcessor::Impl::sGroupFunctionTable[] = {
    {1, &CustomTagProcessor::exeDisplayGroup},
    {2, &CustomTagProcessor::exeSoundGroup},
    {3, &CustomTagProcessor::exePictureGroup},
    {4, &CustomTagProcessor::exeFontSizeGroup},
    {5, &CustomTagProcessor::exeLocalizeGroup},
    {6, &CustomTagProcessor::exeNumberGroup},
    {7, &CustomTagProcessor::exeStringGroup},
    {255, &CustomTagProcessor::exeSystemGroup},
    {10, &CustomTagProcessor::exeFontGroup},


    {0, nullptr},
};

CustomTagProcessor::Impl::GroupFunctionInfo* CustomTagProcessor::Impl::findGroupFunctionInfo(int group) {
    GroupFunctionInfo* info = sGroupFunctionTable;
    while (info->mFunction) {
        if (info->mGroup == group) {
            return info;
        }

        info++;
    }

    return nullptr;
}

CustomTagProcessor::CustomTagProcessor(Ui::TextBox* textBox)
    : mAlphaCtrl(), mPlayedSounds(), mSoundNum(0), mSoundIndex(0), mColorMappingMin(::toColor8(textBox->GetMaterial()->GetStageColor(0))),
      mColorMappingMax(::toColor8(textBox->GetMaterial()->GetStageColor(1))) {
    mRubyFontWidth = 0.5f * textBox->mFontSize.width;
    mRubyFontHeight = 0.5f * textBox->mFontSize.height;
    mFontWidth = textBox->mFontSize.width;
    mFontHeight = textBox->mFontSize.height;


    mIsShadow = false;
    mIsText = false;
    mIsInfo = false;

    mNoCharSpace = true;
    mIsSoundPass = false;
    mSpinCode = 0;

    mTextBox = textBox;
}

void CustomTagProcessor::BeginPrintRuns(const TextRuns* pText) {
    // Only the box's own text starts the walk again (a string a tag writes in is printed by the same processor).
    if (pText != &mTextBox->GetTextRuns()) {
        return;
    }

    mSoundIndex = 0;
    mColorIndex = 0;
    mAlphaCtrl.mWaitTime = 0;
    mAlphaCtrl.mCharIndex = 0;
    mSpinCode = NebulaIcons::spinCode();
    if (mSpinCode != 0 && !::teachesShake(*pText)) {
        mSpinCode = 0;
    }
}

bool CustomTagProcessor::NextCharAlpha(u8* pAlpha) {
    *pAlpha = mAlphaCtrl.alpha();
    mAlphaCtrl.mCharIndex++;
    return true;
}

CustomTagProcessor::Operation CustomTagProcessor::ProcessRunTag(const MessageTagRecord& rTag, ContextType* pContext) {
    return runTag(nullptr, rTag, pContext);
}

CustomTagProcessor::Operation CustomTagProcessor::CalcRectRunTag(Ui::Rect* pRect, const MessageTagRecord& rTag, ContextType* pContext) {
    return runTag(pRect, rTag, pContext);
}

// A tag of a group with no function is skipped; the place after the tag is the writer's.
CustomTagProcessor::Operation CustomTagProcessor::runTag(Ui::Rect* pRect, const MessageTagRecord& rTag, ContextType* pContext) {
    Impl::GroupFunctionInfo* info = Impl::findGroupFunctionInfo(rTag.mGroup);
    if (info == nullptr) {
        return OPERATION_DEFAULT;
    }

    if (!mNoCharSpace && !(pContext->flags & 1)) {
        pContext->writer->MoveCursorX(pContext->writer->GetCharSpace());
    }

    return (this->*info->mFunction)(pRect, MessageTagView(rTag, *pContext->runs), pContext);
}

void CustomTagProcessor::calcRestRect(const Ui::TextWriterBase< char16_t >& rWriter, Ui::Rect* pRect, ContextType* pContext) const {
    rWriter.CalcRunsRect(pRect, *pContext->runs, pContext->runPos, MR::findRunsPageEnd(*pContext->runs, pContext->runPos));
}

namespace {
    // The box's run tags of a group that name argument `index` (their third and fourth parameter units, high first, as
    // getParam32(1) reads them), up to four, each given to `set`.
    template < class Set >
    void setRunArgs(Ui::TextBox* pBox, u8 group, s32 index, Set set) {
        TextRunBuffer* const pRuns = pBox->EditTextRuns();
        if (pRuns == nullptr) {
            return;
        }
        // The records the text holds now: an argument set adds records of its own, never named.
        const u32 tagNum = pRuns->getTagNum();
        u32 found = 0;
        for (u32 i = 0; i < tagNum && found < 4; i++) {
            const MessageTagRecord& rTag = pRuns->getTag(i);
            if (rTag.mGroup != group || rTag.mParamNum < 4) {
                continue;
            }
            const u16* const pParams = pRuns->getParams(i);
            if ((static_cast< u32 >(pParams[2]) << 16 | pParams[3]) == static_cast< u32 >(index)) {
                set(pRuns, i);
                found++;
            }
        }
        pBox->UpdateTextRuns();
    }
}  // namespace

void CustomTagProcessor::setArgNumber(s32 number, s32 index) {
    setRunArgs(mTextBox, MessageTagGroup_Number, index, [number](TextRunBuffer* pRuns, u32 tag) { writeBytes< s32 >(pRuns->getParams(tag), number); });
}

void CustomTagProcessor::setArgString(const TextRuns& rString, s32 index) {
    setRunArgs(mTextBox, MessageTagGroup_String, index, [&rString](TextRunBuffer* pRuns, u32 tag) { pRuns->setArgument(tag, rString); });
}

void CustomTagProcessor::initAlpha(f32 speed, f32 interval, s32 startDelay, s32 endDelay) {
    mAlphaCtrl.init(static_cast< u32 >(MR::countMessageChar(mTextBox->GetTextRuns())), speed, interval, startDelay, endDelay);
    const TextRunBuffer* const pRuns = mTextBox->EditTextRuns();
    mSoundNum = pRuns != nullptr ? pRuns->countTags(MessageTagGroup_Sound) : 0;
    bool* const pPlayed = mPlayedSounds.room(mSoundNum);
    for (u32 i = 0; i < mSoundNum; i++) {
        pPlayed[i] = false;
    }
    mSoundIndex = 0;
    mColorIndex = 0;
}

void CustomTagProcessor::writeText(Ui::Rect* pRect, const TextRuns& rText, ContextType* pContext) {
    Ui::TextWriterBase< char16_t >* writer = pContext->writer;
    const TextRunPos begin = TextRunReader::begin();
    const TextRunPos end = MR::findRunsPageEnd(rText, begin);
    if (!pRect) {
        writer->MoveCursorY(-writer->GetFontAscent());
        writer->PrintRuns(rText, begin, end);
        writer->MoveCursorY(writer->GetFontAscent());
    } else {
        Ui::TextWriterBase< char16_t > copy = *writer;
        f32 x = copy.GetCursorX();
        f32 y = copy.GetCursorY();
        copy.CalcRunsRect(pRect, rText, begin, end);
        writer->MoveCursorX(pRect->GetWidth());
        writer->MoveCursorY(pRect->GetHeight() - copy.GetFontHeight());
        pRect->left += x;
        pRect->right += x;
        pRect->top += y;
        pRect->bottom += y;
    }
}

CustomTagProcessor::Operation CustomTagProcessor::exeDisplayGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    switch (tag.getTag()) {
    case 0:
        return exeDisplayGroupWait(rect, tag.getParam16(0), context);
    case 2:
        return exeDisplayGroupOffset(rect, tag, context);
    case 3:
        return exeDisplayGroupCenter(rect, tag, context);
    case 1:
        return OPERATION_END_DRAW;
    }

    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeSoundGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* /*context*/) {
    // Played in the step's walk of the text alone (mIsSoundPass), where its character's fade has begun.
    if (rect || mIsText || !mIsSoundPass || !mAlphaCtrl.alpha()) {
        return OPERATION_NO_CHAR_SPACE;
    }

    // Each sound tag of the message has its entry (P-201); a walk that meets more than initAlpha counted (a text set
    // after it) adds theirs, unplayed.
    if (mSoundIndex >= mSoundNum) {
        bool* const pPlayed = mPlayedSounds.room(mSoundIndex + 1);
        for (u32 i = mSoundNum; i <= mSoundIndex; i++) {
            pPlayed[i] = false;
        }
        mSoundNum = mSoundIndex + 1;
    }

    if (!mPlayedSounds[mSoundIndex]) {
        // The record's string: the parameters to their first 0.
        MR::FormattedName name;
        MR::Text16 string;
        const s32 length = static_cast< s32 >(tag.getString(string)) + 1;
        MR::convertUTF16ToASCII(name.room(length), string.c_str(), length);
        MR::startSystemSE(name.c_str());
        mPlayedSounds[mSoundIndex] = true;
    }

    mSoundIndex++;
    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exePictureGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    Ui::TextWriterBase< char16_t > writer = *context->writer;
    writer.SetFont(*MR::getPictureFont());
    // The picture font's character for the tag, a text of its own: in a line that teaches a shake, the spin's input for
    // the remote (BeginPrintRuns).
    const char32_t picture = tag.getTag() == ::cRemotePicture && mSpinCode != 0 ? static_cast< char32_t >(mSpinCode)
                                                                                : static_cast< char32_t >(tag.getTag() + u'0');
    PlainRuns pictureRuns;
    const TextRuns pictureText = pictureRuns.view(&picture, 1);
    f32 width = writer.CalcRunsWidth(pictureText, TextRunReader::begin(), TextRunReader::end(pictureText)) + writer.GetCharSpace();
    context->writer->MoveCursorX(width);

    if (rect) {
        rect->right = rect->left + width;
        rect->SetHeight(writer.GetFontHeight() + writer.GetLineSpace());
    } else {
        if (!mIsShadow) {
            writer.ResetColorMapping();
            writer.Setup();
            if (mColorIndex) {
                ::setTextColor(&writer, 0);
            }
        }

        writer.MoveCursorY(-writer.GetFontAscent());

        writer.PrintRuns(pictureText, TextRunReader::begin(), TextRunReader::end(pictureText));
        if (!mIsShadow) {
            context->writer->Setup();
        }
    }

    return OPERATION_DEFAULT;
}

CustomTagProcessor::Operation CustomTagProcessor::exeFontSizeGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    if (rect != nullptr) {
        return OPERATION_NO_CHAR_SPACE;
    }

    Ui::TextWriterBase< char16_t >* writer = context->writer;
    switch (tag.getTag()) {
    case 0:
        writer->SetFontSize(0.75f * mFontWidth, 0.75f * mFontHeight);
        break;
    case 1:
        writer->SetFontSize(mFontWidth, mFontHeight);
        break;
    case 2:
        writer->SetFontSize(1.5f * mFontWidth, 1.5f * mFontHeight);
        break;
    }


    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeSystemGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    switch (tag.getTag()) {
    case 0:
        return exeSystemGroupColor(rect, tag.getParam8(0), context);
    case 2:
        return exeSystemGroupRuby(rect, tag, context);
    }

    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeLocalizeGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    // Tag 0, the player's name (a message of the game, its tags as they are); any other, the empty text.
    TextRunBuffer text;
    ReplaceTagProcessor::addLocalizeText(&text, tag.getTag(), tag.getParam8(0));
    writeText(rect, text.view(), context);
    return OPERATION_DEFAULT;
}

CustomTagProcessor::Operation CustomTagProcessor::exeNumberGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    char16_t figures[ReplaceTagProcessor::cNumberRoom];
    ReplaceTagProcessor::formatNumber(figures, tag.getTag(), tag.getNumber());
    PlainText< ReplaceTagProcessor::cNumberRoom > text(figures);
    writeText(rect, text.view(), context);
    return OPERATION_DEFAULT;
}

CustomTagProcessor::Operation CustomTagProcessor::exeStringGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    // A record whose argument is not set yet writes nothing.
    if (tag.hasArgument()) {
        writeText(rect, tag.getArgument(), context);
    }
    return OPERATION_DEFAULT;
}

CustomTagProcessor::Operation CustomTagProcessor::exeSystemGroupColor(Ui::Rect* rect, int index, ContextType* context) {
    if (mIsShadow) {
        return OPERATION_NO_CHAR_SPACE;
    }

    if (mIsInfo && index >= 1 && index < 6) {
        index += 5;
    }

    if (!rect) {
        mColorIndex = index;
        if (index == 0) {
            context->writer->SetColorMapping(mColorMappingMin, mColorMappingMax);
        } else {
            NebulaColor8 color = ::getTextColor(index);
            color.a = mColorMappingMin.a;
            context->writer->SetColorMapping(color, ::getTextColor(index));
        }

        context->writer->Setup();
        ::setTextColor(context->writer, index);
    }

    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeSystemGroupRuby(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    if (MR::getLanguage() != LanguageId_JpJapanese) {
        return OPERATION_NO_CHAR_SPACE;
    }

    // A ruby tag with no room for its text (an edited message) draws no ruby.
    if (tag.getParamLength() < 2 + static_cast< s32 >(sizeof(char16_t))) {
        return OPERATION_NO_CHAR_SPACE;
    }

    // The base is the characters that follow the tag, up to its count and never past a tag or the text's end (P-215);
    // the count is of UTF-16 units, a code point past U+FFFF two, and one that no longer fits ends the base.
    const s32 baseCount = tag.getParam8(0);
    TextRunReader reader(*context->runs, TextRunReader::end(*context->runs));
    reader.Set(context->runPos);
    TextRunPos baseEnd = reader.GetPos();
    s32 baseLength = 0;
    for (;;) {
        Ui::CharCode code = 0;
        const MessageTagRecord* pNextTag = nullptr;
        if (baseLength >= baseCount || reader.Next(&code, &pNextTag) != TextRunReader::Item_Char) {
            break;
        }
        const s32 units = code > 0xFFFF ? 2 : 1;
        if (baseLength + units > baseCount) {
            break;
        }
        baseLength += units;
        baseEnd = reader.GetPos();
    }
    // The reading is the record's string; its length in UTF-16 units.
    PlainRuns rubyRuns;
    const TextRuns ruby = tag.getString(&rubyRuns);
    s32 rubyLength = 0;
    for (u32 i = 0; i < ruby.mRunNum; i++) {
        for (u32 c = 0; c < ruby.mRuns[i].mCount; c++) {
            rubyLength += ruby.getText(ruby.mRuns[i])[c] > 0xFFFF ? 2 : 1;
        }
    }
    Ui::TextWriterBase< char16_t >* writer = context->writer;
    writer->GetDrawFlag();
    writer->GetCharSpace();
    Ui::TextWriterBase< char16_t > rubyWriter = *writer;
    rubyWriter.SetDrawFlag(Ui::TextWriterBase< char16_t >::VERTICAL_ORIGIN_BASELINE);
    rubyWriter.SetLineSpace(0.0f);
    rubyWriter.SetCharSpace(mRubyCharSpace);
    rubyWriter.SetFontSize(mRubyFontWidth, mRubyFontHeight);
    rubyWriter.SetTagProcessor(this);
    f32 baseWidth = writer->CalcRunsWidth(*context->runs, context->runPos, baseEnd);
    f32 rubyWidth = rubyWriter.CalcRunsWidth(ruby, TextRunReader::begin(), TextRunReader::end(ruby));
    if (!rect) {
        f32 extraWidth = baseWidth - rubyWidth;
        if (extraWidth > 0.0f) {
            f32 space = extraWidth / (rubyLength + 1);
            rubyWriter.MoveCursorX(space);
            rubyWriter.SetCharSpace(mRubyCharSpace + space);
        } else {
            rubyWriter.MoveCursorX(extraWidth / 2.0f);
        }

        rubyWriter.MoveCursorY(mRubyBaseLineOffset + -writer->GetFontAscent());
        CustomTagAlphaCtrl alpha = mAlphaCtrl;
        s32 index = baseLength != 0 ? rubyLength * alpha.mCharIndex / baseLength : 0;
        f32 interval = (baseLength * alpha.mCharInterval) / rubyLength;
        mAlphaCtrl.mCharInterval = interval;
        mAlphaCtrl.mCharIndex = index;
        rubyWriter.PrintRuns(ruby, TextRunReader::begin(), TextRunReader::end(ruby));
        mAlphaCtrl = alpha;
    }

    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeDisplayGroupWait(Ui::Rect* rect, u16 frames, ContextType* /*context*/) {
    if (!rect) {
        mAlphaCtrl.mWaitTime += frames;
    }

    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeDisplayGroupOffset(Ui::Rect* /*rect*/, const MessageTagView& tag,
                                                                        ContextType* context) {
    Ui::TextWriterBase< char16_t >* writer = context->writer;
    Ui::Rect bounds;
    if (mTextBox->GetTextPositionV() == 0) {
        calcRestRect(*writer, &bounds, context);
        writer->MoveCursorY((mTextBox->GetDrawSize().height - bounds.GetHeight()) / 2.0f);
    }

    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeDisplayGroupCenter(Ui::Rect* /*rect*/, const MessageTagView& tag,
                                                                        ContextType* context) {
    Ui::TextWriterBase< char16_t > writer = *context->writer;
    Ui::Rect bounds;
    calcRestRect(writer, &bounds, context);
    f32 offset = (mTextBox->GetDrawSize().width - bounds.GetWidth()) / 2.0f;
    context->writer->MoveCursorX(offset);
    context->xOrigin += offset;
    return OPERATION_NO_CHAR_SPACE;
}

CustomTagProcessor::Operation CustomTagProcessor::exeFontGroup(Ui::Rect* rect, const MessageTagView& tag, ContextType* context) {
    Ui::TextWriterBase< char16_t > writer = *context->writer;
    writer.SetFont(*MR::getNumberFont());
    // The record's string is the number font's text: all of its parameters.
    PlainRuns fontRuns;
    const TextRuns fontText = tag.getString(&fontRuns);
    f32 width = writer.CalcRunsWidth(fontText, TextRunReader::begin(), TextRunReader::end(fontText)) + writer.GetCharSpace();
    context->writer->MoveCursorX(width);
    if (rect) {
        rect->right = rect->left + width;
        rect->SetHeight(writer.GetFontHeight() + writer.GetLineSpace());
    } else {
        f32 offset = -writer.GetFontAscent();
        if (!mIsShadow) {
            writer.ResetColorMapping();
            writer.Setup();
            ::setTextColor(&writer, 0);
        }

        writer.MoveCursorY(offset);
        writer.PrintRuns(fontText, TextRunReader::begin(), TextRunReader::end(fontText));
        if (!mIsShadow) {
            context->writer->Setup();
        }
    }

    return OPERATION_NO_CHAR_SPACE;
}


CustomTagProcessor::~CustomTagProcessor() {
    delete[] mPlayedSounds.mItems;
}
