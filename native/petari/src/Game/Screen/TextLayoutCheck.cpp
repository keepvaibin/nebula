#include "Game/Screen/TextLayoutCheck.hpp"
#include "Game/Screen/CustomTagProcessor.hpp"
#include "Game/Screen/NebulaAchievementToast.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/Screen/TitleSequenceProduct.hpp"
#include "Game/Sound/SoundID.hpp"
#include "Game/GameAudio/AudTalkSoundData.hpp"
#include "Game/NPC/TalkMessageInfo.hpp"
#include "Game/System/AssetFolder.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/Language.hpp"
#include "Game/System/LayoutHolder.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/Ui/Layout.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/Ui/TextBox.hpp"
#include "Game/Ui/WideTextWriter.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/TextRuns.hpp"
#include "Game/Util/TextString.hpp"
#include <nebula_module.h>
#include <string.h>

namespace {
    // A glyph as the writer printed it.
    struct GlyphRecord {
        Ui::CharCode mCode;
        const Ui::Font* mFont;
        f32 mX;
        f32 mY;
        f32 mZ;
        f32 mScaleX;
        f32 mScaleY;
        f32 mFixedWidth;  // -1: the font's own widths
        u32 mColors[4];
    };

    static_assert(sizeof(Ui::CharWriter::VertexColor) == sizeof(u32) * 4, "four colours of four bytes");

    // The glyphs of one layout, in the order printed.
    class LayoutRecorder : public Ui::GlyphRecorder {
    public:
        virtual void glyph(const Ui::CharWriter& rWriter, Ui::CharCode code, f32 x, f32 y) override {
            GlyphRecord& rRecord = mGlyphs.room(mNum + 1)[mNum];
            mNum++;
            rRecord.mCode = code;
            rRecord.mFont = rWriter.GetFont();
            rRecord.mX = x;
            rRecord.mY = y;
            rRecord.mZ = rWriter.mCursorPos.z;
            rRecord.mScaleX = rWriter.GetScaleH();
            rRecord.mScaleY = rWriter.GetScaleV();
            rRecord.mFixedWidth = rWriter.IsWidthFixed() ? rWriter.GetFixedWidth() : -1.0f;
            memcpy(rRecord.mColors, &rWriter.mVertexColor, sizeof(rRecord.mColors));
        }

        MR::GrowBuffer< GlyphRecord > mGlyphs;
        u32 mNum;
        Ui::Rect mRect;
        f32 mWidth;
    };

    // Made at the first test (a pointer: the module runs no constructor of a file's object).
    LayoutRecorder* sLayout;
    // The talk balloon's layout the pages are laid out in, built at the first test as LayoutManager::initArc builds it
    // (no LayoutManager: its text boxes' messages are set through ReplaceTagProcessor::ReplaceRuns, which reads the
    // scene's RaceManager, and the harness calls no function that needs a scene object the stage may not have).
    Ui::Layout* sBalloon;
    // Which languages' system messages the tests have mounted (made at the first test).
    bool* sMounted;
    // The system messages: a folder a language in this archive (GameSystemObjHolder::initMessageResource mounts the
    // current language's as /Memory/SystemMessage); the tests mount each under a name of their own at their first call.
    const char* const cSystemArchive = "ErrorMessageArchive";

    // The first text box at or under pPane whose name begins "Txt" (the balloon's text; "Sha" is its shadow), or null.
    Ui::TextBox* findTextBox(Ui::Pane* pPane) {
        Ui::TextBox* const pBox = Ui::PaneCast< Ui::TextBox >(pPane);
        if (pBox != nullptr && MR::isEqualStringPrefix(pBox->mName, "Txt")) {
            return pBox;
        }
        for (Ui::Pane* pChild : pPane->GetChildList()) {
            if (Ui::TextBox* const pFound = findTextBox(pChild)) {
                return pFound;
            }
        }
        return nullptr;
    }

    // The runs from rBegin to rEnd laid out as TextBox::DrawSelf prints them: the box's writer, a processor of its own,
    // nothing drawn.
    void layOut(LayoutRecorder* pRecorder, Ui::TextBox* pBox, bool isNumber, const TextRuns& rText, const TextRunPos& rBegin,
                const TextRunPos& rEnd) {
        pRecorder->mNum = 0;
        CustomTagProcessor processor(pBox);
        processor.mIsText = MR::isEqualStringPrefix(pBox->mName, "Txt");  // as LayoutCoreUtil::initTextBoxPane sets it
        Ui::WideTextWriter writer;
        writer.SetSilent(true);
        pBox->SetupTextWriter(&writer, isNumber);
        writer.SetTagProcessor(&processor);
        Ui::CharWriter::sGlyphRecorder = pRecorder;
        Ui::Rect rect;
        writer.CalcRunsRect(&rect, rText, rBegin, rEnd);
        rect = pBox->PlaceTextRect(rect);
        pBox->SetupTextColors(&writer);
        writer.SetCursor(rect.left, rect.top);
        pRecorder->mWidth = writer.PrintRuns(rText, rBegin, rEnd);
        pRecorder->mRect = rect;
        Ui::CharWriter::sGlyphRecorder = nullptr;
    }

    // A digest of what a file's texts laid out or made (FNV-1a, 64 bits, over 32-bit words): the tests' recorded reference.
    // A font is its number in the order the file's layouts first used it, never its address.
    struct Digest {
        u64 mValue;
        const Ui::Font* mFonts[8];
        u32 mFontNum;

        void add(u32 word) {
            for (u32 i = 0; i < 4; i++) {
                mValue ^= (word >> (8 * i)) & 0xFF;
                mValue *= 0x100000001B3ull;
            }
        }
        void add(f32 value) {
            add(__builtin_bit_cast(u32, value));
        }
        void addFont(const Ui::Font* pFont) {
            u32 i = 0;
            while (i < mFontNum && mFonts[i] != pFont) {
                i++;
            }
            if (i == mFontNum && mFontNum < 8) {
                mFonts[mFontNum++] = pFont;
            }
            add(i);
        }
        // A layout: its glyphs (character, font, place, scale, fixed width, colours), its width and rectangle.
        void addLayout(const LayoutRecorder& rLayout) {
            add(rLayout.mNum);
            for (u32 i = 0; i < rLayout.mNum; i++) {
                const GlyphRecord& rGlyph = rLayout.mGlyphs[i];
                add(static_cast< u32 >(rGlyph.mCode));
                addFont(rGlyph.mFont);
                add(rGlyph.mX);
                add(rGlyph.mY);
                add(rGlyph.mZ);
                add(rGlyph.mScaleX);
                add(rGlyph.mScaleY);
                add(rGlyph.mFixedWidth);
                for (u32 c = 0; c < 4; c++) {
                    add(rGlyph.mColors[c]);
                }
            }
            add(rLayout.mWidth);
            add(rLayout.mRect.left);
            add(rLayout.mRect.top);
            add(rLayout.mRect.right);
            add(rLayout.mRect.bottom);
        }
        // A text in runs, item by item: a character's code point; a tag's group, tag, parameters and string.
        void addRuns(const TextRuns& rText) {
            TextRunReader reader(rText, TextRunReader::end(rText));
            Ui::CharCode code = 0;
            const MessageTagRecord* pTag = nullptr;
            for (TextRunReader::Item item; (item = reader.Next(&code, &pTag)) != TextRunReader::Item_End;) {
                if (item == TextRunReader::Item_Char) {
                    add(static_cast< u32 >(code));
                    continue;
                }
                add(0xFFFFFFFFu);
                add(static_cast< u32 >(pTag->mGroup) << 16 | pTag->mTag);
                add(pTag->mParamNum);
                for (u32 i = 0; i < pTag->mParamNum; i++) {
                    add(static_cast< u32 >(rText.getParams(*pTag)[i]));
                }
                add(pTag->mStringNum);
                for (u32 i = 0; i < pTag->mStringNum; i++) {
                    add(static_cast< u32 >(rText.getString(*pTag)[i]));
                }
            }
            add(0xFFFFFFFEu);
        }
        void tell(const char* pTest, const char* pFile, const char* pCounts) const {
            nebula_log("%s: %s: %s, digest %08x%08x\n", pTest, pFile, pCounts, static_cast< unsigned >(mValue >> 32),
                       static_cast< unsigned >(mValue));
        }
    };

    Digest makeDigest() {
        Digest digest;
        digest.mValue = 0xCBF29CE484222325ull;
        digest.mFontNum = 0;
        return digest;
    }

    // Each language's game messages and system messages (mounted at the first call), given to pCheck with the archive
    // to read and the file's name. The files given.
    u32 forEachMessageFile(void (*pCheck)(void* pUser, const char* pArchive, const char* pFile), void* pUser) {
        u32 files = 0;
        AssetFolder* const pSystem = MR::getArchive(cSystemArchive);
        NebulaArena* const pSystemArena = MR::getArchiveArena(cSystemArchive);
        for (u32 i = 0; i < MR::getLanguageNum(); i++) {
            const char* const pPrefix = MR::getLanguagePrefixByIndex(i);
            const MR::FormattedName game("/%s/MessageData/Message", pPrefix);
            if (MR::isFileExist(game.c_str(), false)) {
                pCheck(pUser, game.c_str(), game.c_str());
                files++;
            }
            const MR::FormattedName system("/%s/MessageData/System", pPrefix);
            if (pSystem != nullptr && pSystem->findFolder(system.c_str()) >= 0) {
                const MR::FormattedName mounted("/Memory/TextLayoutCheck/%s", pPrefix);
                if (sMounted == nullptr) {
                    sMounted = new bool[MR::getLanguageNum()]();
                }
                if (!sMounted[i]) {
                    MR::addArchive(pSystem->getSubFolder(system.c_str(), pSystemArena), pSystemArena, mounted.c_str());
                    sMounted[i] = true;
                }
                pCheck(pUser, mounted.c_str(), system.c_str());
                files++;
            }
        }
        return files;
    }

    // A race time for the test: the scene may have no race manager.
    void testRaceTime(TextRunBuffer* pDst, int tag) {
        char16_t text[24];
        MR::formatText(text, 24, u"%d'23\"45", tag);
        pDst->addUnits(text);
    }

    // Whether the runs from rBegin to rEnd are a number (TextBox's check of the text it holds).
    bool isNumberRange(const TextRuns& rText, const TextRunPos& rBegin, const TextRunPos& rEnd) {
        TextRunBuffer range;
        range.addRuns(rText, rBegin, rEnd);
        return MR::isRunsNumber(range.view());
    }

    struct LayoutCount {
        Ui::TextBox* mBox;
        u32 mMessages;
        u32 mPages;
        u32 mGlyphs;
    };

    // Every message of one message file: its first page replaced as a text box takes it (LayoutCoreUtil::setTextBoxMessage),
    // then each of its pages.
    void layOutFile(void* pUser, const char* pArchive, const char* pFile) {
        LayoutCount& rAll = *static_cast< LayoutCount* >(pUser);
        const MessageData* const pData = new MessageData(pArchive);
        LayoutCount count = {rAll.mBox, 0, 0, 0};
        Digest digest = makeDigest();
        for (u32 index = 0; index < pData->getMessageNum(); index++) {
            const TextRuns runs = pData->getFile().getText(index);
            count.mMessages++;
            TextRunBuffer replaced;
            ReplaceTagProcessor::ReplaceRuns(&replaced, runs, testRaceTime);
            const TextRuns replacedView = replaced.view();
            layOut(sLayout, count.mBox, MR::isRunsNumber(replacedView), replacedView, TextRunReader::begin(),
                   TextRunReader::end(replacedView));
            digest.addLayout(*sLayout);
            TextRunPos pos = TextRunReader::begin();
            for (;;) {
                const TextRunPos pageEnd = MR::findRunsPageEnd(runs, pos);
                layOut(sLayout, count.mBox, isNumberRange(runs, pos, pageEnd), runs, pos, pageEnd);
                count.mPages++;
                count.mGlyphs += sLayout->mNum;
                digest.addLayout(*sLayout);
                TextRunPos next;
                if (!MR::findRunsNextPage(runs, pos, &next)) {
                    break;
                }
                pos = next;
            }
        }
        MR::FormattedName counts("%u messages, %u pages, %u glyphs", count.mMessages, count.mPages, count.mGlyphs);
        digest.tell("text layout", pFile, counts.c_str());
        rAll.mMessages += count.mMessages;
        rAll.mPages += count.mPages;
        rAll.mGlyphs += count.mGlyphs;
    }

    // The balloon's text box, its layout built at the first test; null when the layout has none.
    Ui::TextBox* findBalloonBox() {
        if (sBalloon == nullptr) {
            MR::FormattedName archive;
            MR::makeLayoutArchiveFileNameFromPrefix(archive, "TalkBalloonStretch", true);
            MR::FormattedName name;
            MR::removeExtensionString(name, archive.c_str());
            const char* const pName = MR::getBasename(name.c_str());
            LayoutHolder* const pHolder = MR::createAndAddLayoutHolder(pName);
            const MR::FormattedName resource("%s.brlyt", pName);
            sBalloon = new Ui::Layout();
            u32 bytes = 0;
            void* const pLayoutRes = pHolder->GetResource('blyt', resource.c_str(), &bytes);
            sBalloon->Build(pLayoutRes, bytes, pHolder);
            sLayout = new LayoutRecorder();
        }
        Ui::Pane* const pText = sBalloon->FindPane("Text00");
        return pText != nullptr ? findTextBox(pText) : nullptr;
    }

    // The sound tags of the sound test, and the name each plays (a system sound).
    const u32 cSoundTags = 10;
    const char16_t cSoundName[] = u"SE_SY_POW_STAR_APPEAR";
}  // namespace

namespace MR {
    u32 checkTalkSounds() {
        const MessageData* const pData = MR::getGameSystemObjHolder()->mMessageHolder->mGameMessageData;
        u32 silent = 0;
        for (u32 i = 0; i < pData->getMessageNum(); i++) {
            TalkMessageInfo info;
            if (pData->getMessage(&info, i) && info.mSoundId != -1 && info.mSoundId != 0 && AudTalkSoundData::getSoundIDFromTalkSoundNo(info.mSoundId).isAnonymous()) {
                silent++;
            }
        }
        nebula_log("talk voices: %u of %u messages name no voice\n", silent, pData->getMessageNum());
        return silent;
    }

    s32 startMessageTalkSound(u32 index) {
        const MessageData* const pData = MR::getGameSystemObjHolder()->mMessageHolder->mGameMessageData;
        TalkMessageInfo info;
        if (!pData->getMessage(&info, index)) {
            return -1;
        }
        MR::startTalkSound(info.mSoundId, nullptr);
        return info.mSoundId;
    }

    u32 checkSoundTags() {
        Ui::TextBox* const pBox = findBalloonBox();
        if (pBox == nullptr) {
            nebula_log("sound tags: the talk balloon has no text box under Text00\n");
            return cSoundTags;
        }
        // A character, then a sound tag, ten times: a sound tag's parameters are the sound's name and a 0.
        const u32 nameUnits = sizeof(cSoundName) / sizeof(char16_t);  // with the 0
        TextRunBuffer text;
        for (u32 i = 0; i < cSoundTags; i++) {
            text.addCode(static_cast< char32_t >(u'a' + i));
            text.addTag(MessageTagGroup_Sound, 0, reinterpret_cast< const u16* >(cSoundName), nameUnits);
        }
        pBox->GrowTextRoom(cSoundTags);
        pBox->SetText(text);

        // The step's walk of the text where its fade has begun (TalkTextFormer: initAlpha, then the sound pass).
        Ui::TagProcessorBase< char16_t >* const pBoxProcessor = pBox->mpTagProcessor;
        CustomTagProcessor processor(pBox);
        pBox->SetTagProcessor(&processor);
        processor.initAlpha(1.0f, 0.0f, 0, 0);
        processor.mAlphaCtrl.update();
        processor.mIsSoundPass = true;
        pBox->PrintSilent();
        processor.mIsSoundPass = false;
        pBox->SetTagProcessor(pBoxProcessor);

        u32 played = 0;
        for (u32 i = 0; i < processor.mSoundNum; i++) {
            played += processor.mPlayedSounds[i] ? 1 : 0;
        }
        nebula_log("sound tags: %u of %u played (%u counted)\n", played, cSoundTags, processor.mSoundNum);
        return played == cSoundTags && processor.mSoundNum == cSoundTags ? 0 : cSoundTags - played + 1;
    }

    u32 checkTextLayout() {
        Ui::TextBox* const pBox = findBalloonBox();
        if (pBox == nullptr) {
            nebula_log("text layout: the talk balloon has no text box under Text00\n");
            return 0;
        }
        LayoutCount all = {pBox, 0, 0, 0};
        const u32 files = forEachMessageFile(layOutFile, &all);
        nebula_log("text layout: %u files, %u messages, %u pages, %u glyphs\n", files, all.mMessages, all.mPages, all.mGlyphs);
        return files;
    }
}  // namespace MR

namespace {
    // The screen test's measure of a line: 7 a character or tag (no box: a box's text is set through ReplaceRuns, which
    // reads the scene's race manager).
    f32 itemWidth(void*, const TextRuns& rLine) {
        TextRunReader reader(rLine, TextRunReader::end(rLine));
        Ui::CharCode code = 0;
        const MessageTagRecord* pTag = nullptr;
        u32 items = 0;
        while (reader.Next(&code, &pTag) != TextRunReader::Item_End) {
            items++;
        }
        return 7.0f * static_cast< f32 >(items);
    }

    const char16_t cToastHeading[] = u"Achievement get!";
    // The wrap's width: 24 characters or tags a line.
    const f32 cWrapLimit = 7.0f * 24.0f;

    // Every message of one message file through each screen's path: the plain text, the staff roll's columns, the
    // achievement toast with the message as its name, the tap prompt with the message as its text, NebulaUi's word wrap.
    void readScreenFile(void* pUser, const char* pArchive, const char* pFile) {
        const MessageData* const pData = new MessageData(pArchive);
        Digest digest = makeDigest();
        TextRunBuffer heading;
        heading.addUnits(cToastHeading);
        u32 messages = 0;
        for (u32 index = 0; index < pData->getMessageNum(); index++) {
            const TextRuns runs = pData->getFile().getText(index);
            messages++;
            // The settings menu's stage name, NebulaText's {message:}, the host's names.
            MR::Text16 plain;
            const u32 plainUnits = MR::getPlainText(plain, runs);
            for (u32 i = 0; i < plainUnits; i++) {
                digest.add(static_cast< u32 >(plain.c_str()[i]));
            }
            // The staff roll's columns.
            MR::InlineVector< TextRunPos, 3 > begins;
            MR::InlineVector< TextRunPos, 3 > ends;
            MR::splitRuns(runs, u'|', &begins, &ends);
            digest.add(static_cast< u32 >(ends.size()));
            for (s32 i = 0; i < ends.size(); i++) {
                TextRunBuffer column;
                column.addRuns(runs, begins[i], ends[i]);
                digest.addRuns(column.view());
            }
            TextRunBuffer toast;
            NebulaAchievementToast::makeText(&toast, heading.view(), runs);
            digest.addRuns(toast.view());
            TextRunBuffer prompt;
            TitleSequenceProductSub::makeTapPrompt(&prompt, runs);
            digest.addRuns(prompt.view());
            TextRunBuffer wrapped;
            NebulaUi::wrapWordRuns(&wrapped, runs, cWrapLimit, itemWidth, nullptr);
            digest.addRuns(wrapped.view());
        }
        MR::FormattedName counts("%u messages", messages);
        digest.tell("screen texts", pFile, counts.c_str());
        *static_cast< u32* >(pUser) += messages;
    }
}  // namespace

namespace MR {
    u32 checkScreenTexts() {
        u32 messages = 0;
        const u32 files = forEachMessageFile(readScreenFile, &messages);
        nebula_log("screen texts: %u files, %u messages\n", files, messages);
        return files;
    }
}  // namespace MR
