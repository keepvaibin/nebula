#include "Game/Screen/TextLayoutCheck.hpp"
#include "Game/Screen/CustomTagProcessor.hpp"
#include "Game/Screen/MessageTagSkipTagProcessor.hpp"
#include "Game/Screen/NebulaAchievementToast.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/Screen/TitleSequenceProduct.hpp"
#include "Game/System/AssetFolder.hpp"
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
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/TextRuns.hpp"
#include "Game/Util/TextString.hpp"
#include <nebula_module.h>
#include <nebula_text_tags.h>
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

        bool operator==(const GlyphRecord& rOther) const {
            return mCode == rOther.mCode && mFont == rOther.mFont && same(mX, rOther.mX) && same(mY, rOther.mY) && same(mZ, rOther.mZ) &&
                   same(mScaleX, rOther.mScaleX) && same(mScaleY, rOther.mScaleY) && same(mFixedWidth, rOther.mFixedWidth) &&
                   memcmp(mColors, rOther.mColors, sizeof(mColors)) == 0;
        }

        // The same number, bit for bit.
        static bool same(f32 a, f32 b) {
            return __builtin_bit_cast(u32, a) == __builtin_bit_cast(u32, b);
        }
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
    LayoutRecorder* sOld;
    LayoutRecorder* sNew;
    // The talk balloon's layout the pages are laid out in, built at the first test as LayoutManager::initArc builds it
    // (no LayoutManager: its text boxes' messages are set through ReplaceTagProcessor::Replace, which reads the scene's
    // RaceManager, and the harness calls no function that needs a scene object the stage may not have).
    Ui::Layout* sBalloon;
    // Which languages' system messages the test has mounted (made at the first test).
    bool* sMounted;
    // The pages that differ, told in full up to this many.
    const u32 cToldDiffers = 8;
    // The system messages: a folder a language in this archive (GameSystemObjHolder::initMessageResource mounts the
    // current language's as /Memory/SystemMessage); the test mounts each under a name of its own at its first call.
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

    // A page laid out as TextBox::DrawSelf prints it: the box's writer, a processor of its own, nothing drawn. pText: the
    // text of version 1 (length units); else the runs from rBegin to rEnd.
    void layOut(LayoutRecorder* pRecorder, Ui::TextBox* pBox, bool isNumber, const char16_t* pText, int length, const TextRuns* pRuns,
                const TextRunPos& rBegin, const TextRunPos& rEnd) {
        pRecorder->mNum = 0;
        CustomTagProcessor processor(pBox);
        processor.mIsText = MR::isEqualStringPrefix(pBox->mName, "Txt");  // as LayoutCoreUtil::initTextBoxPane sets it
        Ui::WideTextWriter writer;
        writer.SetSilent(true);
        pBox->SetupTextWriter(&writer, isNumber);
        writer.SetTagProcessor(&processor);
        Ui::CharWriter::sGlyphRecorder = pRecorder;
        Ui::Rect rect;
        if (pRuns == nullptr) {
            writer.CalcStringRect(&rect, pText, length);
        } else {
            writer.CalcRunsRect(&rect, *pRuns, rBegin, rEnd);
        }
        rect = pBox->PlaceTextRect(rect);
        pBox->SetupTextColors(&writer);
        writer.SetCursor(rect.left, rect.top);
        pRecorder->mWidth = pRuns == nullptr ? writer.Print(pText, length) : writer.PrintRuns(*pRuns, rBegin, rEnd);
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
    };

    Digest makeDigest() {
        Digest digest;
        digest.mValue = 0xCBF29CE484222325ull;
        digest.mFontNum = 0;
        return digest;
    }

    // The first difference of the two layouts, or none.
    bool sameLayouts(u32* pAt) {
        const LayoutRecorder& rOld = *sOld;
        const LayoutRecorder& rNew = *sNew;
        const u32 num = rOld.mNum < rNew.mNum ? rOld.mNum : rNew.mNum;
        for (u32 i = 0; i < num; i++) {
            if (!(rOld.mGlyphs[i] == rNew.mGlyphs[i])) {
                *pAt = i;
                return false;
            }
        }
        *pAt = num;
        return rOld.mNum == rNew.mNum && GlyphRecord::same(rOld.mWidth, rNew.mWidth) && GlyphRecord::same(rOld.mRect.left, rNew.mRect.left) &&
               GlyphRecord::same(rOld.mRect.top, rNew.mRect.top) && GlyphRecord::same(rOld.mRect.right, rNew.mRect.right) &&
               GlyphRecord::same(rOld.mRect.bottom, rNew.mRect.bottom);
    }

    void tellDiffer(const char* pFile, const MessageData& rData, u32 index, u32 page, u32 at) {
        const char* const pName = rData.findMessageName(index);
        const LayoutRecorder& sOld = *::sOld;
        const LayoutRecorder& sNew = *::sNew;
        nebula_log("text layout: differs: %s %s page %u: %u and %u glyphs, width %.3f and %.3f, rect %.3f %.3f %.3f %.3f and %.3f %.3f %.3f %.3f\n",
                   pFile, pName != nullptr ? pName : "?", page, sOld.mNum, sNew.mNum, sOld.mWidth, sNew.mWidth, sOld.mRect.left, sOld.mRect.top,
                   sOld.mRect.right, sOld.mRect.bottom, sNew.mRect.left, sNew.mRect.top, sNew.mRect.right, sNew.mRect.bottom);
        if (at < sOld.mNum && at < sNew.mNum) {
            const GlyphRecord& rOld = sOld.mGlyphs[at];
            const GlyphRecord& rNew = sNew.mGlyphs[at];
            nebula_log("text layout: differs: glyph %u: U+%04X at %.3f %.3f scale %.3f %.3f colour %08X, and U+%04X at %.3f %.3f scale %.3f %.3f colour %08X\n", at,
                       static_cast< unsigned >(rOld.mCode), rOld.mX, rOld.mY, rOld.mScaleX, rOld.mScaleY, static_cast< unsigned >(rOld.mColors[0]),
                       static_cast< unsigned >(rNew.mCode), rNew.mX, rNew.mY, rNew.mScaleX, rNew.mScaleY, static_cast< unsigned >(rNew.mColors[0]));
        }
    }

    struct Count {
        u32 mFiles;
        u32 mMessages;
        u32 mPages;
        u32 mGlyphs;
        u32 mDiffer;
    };

    // Whether two texts in runs read the same, item by item (a character's unit; a tag's group, tag, parameters and
    // string), whatever their runs' lengths.
    bool sameRuns(const TextRuns& rA, const TextRuns& rB) {
        TextRunReader a(rA, TextRunReader::end(rA));
        TextRunReader b(rB, TextRunReader::end(rB));
        for (;;) {
            Ui::CharCode codeA = 0;
            Ui::CharCode codeB = 0;
            const MessageTagRecord* pTagA = nullptr;
            const MessageTagRecord* pTagB = nullptr;
            const TextRunReader::Item itemA = a.Next(&codeA, &pTagA);
            const TextRunReader::Item itemB = b.Next(&codeB, &pTagB);
            if (itemA != itemB) {
                return false;
            }
            if (itemA == TextRunReader::Item_End) {
                return true;
            }
            if (itemA == TextRunReader::Item_Char) {
                if (codeA != codeB) {
                    return false;
                }
                continue;
            }
            if (pTagA->mGroup != pTagB->mGroup || pTagA->mTag != pTagB->mTag || pTagA->mParamNum != pTagB->mParamNum ||
                pTagA->mStringNum != pTagB->mStringNum ||
                memcmp(rA.getParams(*pTagA), rB.getParams(*pTagB), pTagA->mParamNum * sizeof(u16)) != 0 ||
                memcmp(rA.getString(*pTagA), rB.getString(*pTagB), pTagA->mStringNum * sizeof(char32_t)) != 0) {
                return false;
            }
        }
    }

    // A race time for the test: the scene may have no race manager; the same text goes to both forms.
    const char16_t* testRaceTime(MR::Text16& rText, int tag) {
        char16_t* const pText = rText.room(24);
        MR::formatText(pText, 24, u"%d'23\"45", tag);
        return pText;
    }

    // A message's first page as a text box shows it (LayoutCoreUtil::setTextBoxMessage), from both forms: Replace's text
    // of version 1 against ReplaceRuns' runs.
    bool sameReplaced(Ui::TextBox* pBox, const char16_t* pMessage) {
        MR::Text16 text;
        char16_t* const pText = text.room(ReplaceTagProcessor::getReplaceRoom(pMessage, testRaceTime));
        ReplaceTagProcessor::Replace(pText, pMessage, testRaceTime);
        const int length = MR::getStringLengthWithMessageTag(pText);
        bool isNumber = length > 0;
        for (int i = 0; i < length && isNumber; i++) {
            isNumber = pText[i] >= u'0' && pText[i] <= u'9';
        }
        TextRunBuffer runs;
        ReplaceTagProcessor::ReplaceRuns(&runs, pMessage, testRaceTime);
        const TextRuns view = runs.view();
        const TextRunPos begin = TextRunReader::begin();
        layOut(sOld, pBox, isNumber, pText, length, nullptr, begin, begin);
        layOut(sNew, pBox, isNumber, nullptr, 0, &view, begin, TextRunReader::end(view));
        u32 at = 0;
        return sameLayouts(&at);
    }

    // Every page of every message of one message file.
    void checkFile(Ui::TextBox* pBox, const char* pArchive, const char* pFile, Count* pAll) {
        const MessageData* const pData = new MessageData(pArchive);
        Count count = {1, 0, 0, 0, 0};
        // Each message's first page replaced, then each of its pages, as laid out from the runs.
        Digest digest = makeDigest();
        u32 builtDiffer = 0;
        u32 replacedDiffer = 0;
        for (u32 index = 0; index < pData->getMessageNum(); index++) {
            TextRuns runs;
            if (!MR::getMessageTextRuns(pData->getRunFile(), index, &runs)) {
                count.mDiffer++;
                continue;
            }
            count.mMessages++;
            const char16_t* pPage = pData->mText + pData->mMessages[index].mText;
            // The game's own reading of the text into runs (a text box's) gives the cook's runs.
            TextRunBuffer built;
            built.addInText(pPage, 0xFFFFFFFFu);
            if (!sameRuns(built.view(), runs)) {
                if (pAll->mDiffer + count.mDiffer < cToldDiffers) {
                    const char* const pName = pData->findMessageName(index);
                    nebula_log("text layout: differs: %s %s: the game reads other runs from the text than the cook\n", pFile,
                               pName != nullptr ? pName : "?");
                }
                builtDiffer++;
                count.mDiffer++;
            }
            // The first page replaced as a text box takes it.
            if (!sameReplaced(pBox, pPage)) {
                if (pAll->mDiffer + count.mDiffer < cToldDiffers) {
                    const char* const pName = pData->findMessageName(index);
                    nebula_log("text layout: differs: %s %s: replaced, %u and %u glyphs\n", pFile, pName != nullptr ? pName : "?",
                               sOld->mNum, sNew->mNum);
                }
                replacedDiffer++;
                count.mDiffer++;
            }
            digest.addLayout(*sNew);
            TextRunPos pos = TextRunReader::begin();
            for (u32 page = 0;; page++) {
                const int length = MR::getStringLengthWithMessageTag(pPage);
                bool isNumber = length > 0;
                for (int i = 0; i < length && isNumber; i++) {
                    isNumber = pPage[i] >= u'0' && pPage[i] <= u'9';
                }
                layOut(sOld, pBox, isNumber, pPage, length, nullptr, pos, pos);
                layOut(sNew, pBox, isNumber, nullptr, 0, &runs, pos, MR::findRunsPageEnd(runs, pos));
                count.mPages++;
                count.mGlyphs += sOld->mNum;
                digest.addLayout(*sNew);
                u32 at = 0;
                if (!sameLayouts(&at)) {
                    if (pAll->mDiffer + count.mDiffer < cToldDiffers) {
                        tellDiffer(pFile, *pData, index, page, at);
                    }
                    count.mDiffer++;
                }
                const char16_t* const pNextPage = MR::getNextMessagePage(pPage);
                TextRunPos next;
                const bool hasNext = MR::findRunsNextPage(runs, pos, &next);
                if ((pNextPage != nullptr) != hasNext) {
                    nebula_log("text layout: differs: %s message %u page %u: the next page is in one form only\n", pFile, index, page);
                    count.mDiffer++;
                    break;
                }
                if (pNextPage == nullptr) {
                    break;
                }
                pPage = pNextPage;
                pos = next;
            }
        }
        nebula_log("text layout: %s: %u messages, %u pages, %u glyphs, %u differ (%u read, %u replaced), digest %08x%08x\n", pFile,
                   count.mMessages, count.mPages, count.mGlyphs, count.mDiffer, builtDiffer, replacedDiffer,
                   static_cast< unsigned >(digest.mValue >> 32), static_cast< unsigned >(digest.mValue));
        pAll->mFiles += count.mFiles;
        pAll->mMessages += count.mMessages;
        pAll->mPages += count.mPages;
        pAll->mGlyphs += count.mGlyphs;
        pAll->mDiffer += count.mDiffer;
    }
}  // namespace

namespace {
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
            sBalloon->Build(pHolder->GetResource('blyt', resource.c_str(), nullptr), pHolder);
            sOld = new LayoutRecorder();
            sNew = new LayoutRecorder();
        }
        Ui::Pane* const pText = sBalloon->FindPane("Text00");
        return pText != nullptr ? findTextBox(pText) : nullptr;
    }

    // The sound tags of the sound test, and the name each plays (a system sound).
    const u32 cSoundTags = 10;
    const char16_t cSoundName[] = u"SE_SY_POW_STAR_APPEAR";
}  // namespace

namespace MR {
    u32 checkSoundTags() {
        Ui::TextBox* const pBox = findBalloonBox();
        if (pBox == nullptr) {
            nebula_log("sound tags: the talk balloon has no text box under Text00\n");
            return cSoundTags;
        }
        // A character, then a sound tag, ten times: a tag is its 0x1A, its length in bytes and its group, its tag (0),
        // then the sound's name and a 0 as its parameters.
        const u32 nameUnits = sizeof(cSoundName) / sizeof(char16_t);  // with the 0
        const u32 tagUnits = 3 + nameUnits;
        MR::Text16 text;
        char16_t* const pText = text.room(cSoundTags * (1 + tagUnits) + 1);
        u32 at = 0;
        for (u32 i = 0; i < cSoundTags; i++) {
            pText[at++] = static_cast< char16_t >(u'a' + i);
            pText[at++] = cMessageTagEscape;
            pText[at++] = makeMessageTagHead(MessageTagGroup_Sound, static_cast< u8 >(2 * tagUnits));
            pText[at++] = 0;
            for (u32 c = 0; c < nameUnits; c++) {
                pText[at++] = cSoundName[c];
            }
        }
        pText[at] = 0;
        pBox->AllocStringBuffer(at);
        pBox->SetString(pText, 0, at);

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
            return 1;
        }
        Count all = {0, 0, 0, 0, 0};
        // Each language's game messages and system messages.
        AssetFolder* const pSystem = getArchive(cSystemArchive);
        NebulaArena* const pSystemArena = getArchiveArena(cSystemArchive);
        for (u32 i = 0; i < getLanguageNum(); i++) {
            const char* const pPrefix = getLanguagePrefixByIndex(i);
            const MR::FormattedName game("/%s/MessageData/Message", pPrefix);
            if (isFileExist(game.c_str(), false)) {
                checkFile(pBox, game.c_str(), game.c_str(), &all);
            }
            const MR::FormattedName system("/%s/MessageData/System", pPrefix);
            if (pSystem != nullptr && pSystem->findFolder(system.c_str()) >= 0) {
                const MR::FormattedName mounted("/Memory/TextLayoutCheck/%s", pPrefix);
                if (sMounted == nullptr) {
                    sMounted = new bool[getLanguageNum()]();
                }
                if (!sMounted[i]) {
                    addArchive(pSystem->getSubFolder(system.c_str(), pSystemArena), pSystemArena, mounted.c_str());
                    sMounted[i] = true;
                }
                checkFile(pBox, mounted.c_str(), system.c_str(), &all);
            }
        }
        nebula_log("text layout: %u files, %u messages, %u pages, %u glyphs, %u differ\n", all.mFiles, all.mMessages, all.mPages, all.mGlyphs,
                   all.mDiffer);
        return all.mFiles != 0 ? all.mDiffer : 1;
    }
}  // namespace MR

namespace {
    // The screens' readers and writers of the text of version 1 as they were before G7.3, the references of the screen
    // test (checkScreenTexts): each gives the text the screen made.

    // NebulaText's {message:}: the characters, a tag skipped whole by its length in bytes halved (at least one unit).
    // (The settings menu's stage name stopped at a 0 in a tag's parameters.)
    void oldPlain(MR::Text16& rDst, const char16_t* pText) {
        char16_t* const pOut = rDst.room(MR::inTextLength(pText, 0xFFFFFFFFu) + 1);
        u32 used = 0;
        for (const char16_t* p = pText; *p != 0;) {
            if (*p == cMessageTagEscape && p[1] != 0) {
                const s32 units = getMessageTagUnits(p[1]);
                p += units > 0 ? units : 1;
                continue;
            }
            pOut[used++] = *p++;
        }
        pOut[used] = 0;
    }

    // NebulaAchievementToast::start: the size and colour tags written unit by unit around the heading and the name.
    void oldToast(MR::Text16& rDst, const char16_t* pHeading, const char16_t* pName) {
        char16_t* p = rDst.room(3 + 4 + static_cast< u32 >(MR::textLength(pHeading)) + 1 + 3 + 4 + static_cast< u32 >(MR::textLength(pName)) + 1);
        for (u32 part = 0; part < 2; part++) {
            const char16_t* pText = part == 0 ? pHeading : pName;
            *p++ = 0x1A;
            *p++ = static_cast< char16_t >(6 | (4 << 8));
            *p++ = static_cast< char16_t >(part == 0 ? 0 : 1);
            *p++ = 0x1A;
            *p++ = static_cast< char16_t >(8 | (0xFF << 8));
            *p++ = 0;
            *p++ = static_cast< char16_t >((part == 0 ? 4 : 0) << 8);
            while (*pText != 0) {
                *p++ = *pText++;
            }
            if (part == 0) {
                *p++ = u'\n';
            }
        }
        *p = 0;
    }

    // TitleSequenceProduct's Android prompt: the first square unit made a picture tag of three units.
    void oldPrompt(MR::Text16& rDst, const char16_t* pText) {
        const u32 length = static_cast< u32 >(MR::textLength(pText));
        char16_t* const pPrompt = rDst.room(length + 3);
        u32 at = 0;
        while (pText[at] != 0 && pText[at] != u'■') {
            at++;
        }
        for (u32 i = 0; i <= length; i++) {
            pPrompt[i] = pText[i];
        }
        if (pText[at] != 0) {
            for (u32 i = length; i > at; i--) {
                pPrompt[i + 2] = pPrompt[i];
            }
            pPrompt[at] = 0x1A;
            pPrompt[at + 1] = static_cast< char16_t >(6 | (3 << 8));
            pPrompt[at + 2] = 0x0000;
        }
    }

    // StaffRoll::makeLine: the columns one after another in one text, each ended where its '|' was, a tag copied whole.
    void oldColumns(MR::Text16& rText, const char16_t* pMessage, MR::InlineVector< const char16_t*, 3 >* pColumns) {
        char16_t* pColumn = rText.room(MR::inTextLength(pMessage, 0xFFFFFFFFu) + 2);
        pColumns->push_back(pColumn);
        while (true) {
            if (*pMessage == 0x1A) {
                *pColumn++ = *pMessage++;
                MessageEditorMessageTag tag(pMessage);
                for (s32 i = 0; i < static_cast< s32 >(tag.getSkipLength()); i++) {
                    *pColumn = *pMessage;
                    pMessage++;
                    pColumn++;
                }
                continue;
            }
            if (*pMessage != u'|' && *pMessage != u'\0') {
                *pColumn++ = *pMessage;
            } else {
                *pColumn = u'\0';
                if (*pMessage == u'\0') {
                    break;
                }
                pColumn++;
                pColumns->push_back(pColumn);
            }
            pMessage++;
        }
    }

    // The screen test's measure of a line: 7 a character or tag (no box: a box's text is set through Replace, which reads
    // the scene's race manager).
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

    f32 oldItemWidth(const char16_t* pLine) {
        TextRunBuffer runs;
        runs.addInText(pLine, 0xFFFFFFFFu);
        return itemWidth(nullptr, runs.view());
    }

    // NebulaUi::wrapWords' breaking: a tag stepped over by its claimed length (P-215), the line measured as text.
    void oldWrap(MR::Text16& rOut, const char16_t* pSource, f32 limit) {
        const s32 sourceLength = static_cast< s32 >(MR::textLength(pSource));
        const u32 room = static_cast< u32 >(sourceLength) + 3;
        MR::Text16 lineText;
        char16_t* const out = rOut.room(room);
        char16_t* const line = lineText.room(room);
        s32 length = 0;
        s32 lineStart = 0;
        s32 i = 0;
        while (pSource[i] != 0) {
            s32 end = i;
            while (pSource[end] != 0 && pSource[end] != u' ') {
                s32 units = 1;
                if (pSource[end] == 0x1A && pSource[end + 1] != 0) {
                    units = (pSource[end + 1] & 0xFF) / 2;
                    units = units > 0 ? units : 1;
                }
                end += units;
            }
            if (end > sourceLength) {
                end = sourceLength;
            }
            s32 n = 0;
            for (s32 k = lineStart; k < length; k++) {
                line[n++] = out[k];
            }
            if (length > lineStart) {
                line[n++] = u' ';
            }
            for (s32 k = i; k < end; k++) {
                line[n++] = pSource[k];
            }
            line[n] = 0;
            const f32 width = oldItemWidth(line);
            if (width > limit && length > lineStart) {
                out[length++] = u'\n';
                lineStart = length;
            } else if (length > lineStart) {
                out[length++] = u' ';
            }
            for (s32 k = i; k < end; k++) {
                out[length++] = pSource[k];
            }
            i = end;
            while (pSource[i] == u' ') {
                i++;
            }
        }
        out[length] = 0;
    }

    // The old text read into runs as a box reads it, against the new runs.
    bool sameAsOld(const char16_t* pOld, const TextRuns& rNew) {
        TextRunBuffer old;
        old.addInText(pOld, 0xFFFFFFFFu);
        return sameRuns(old.view(), rNew);
    }

    // A mod's text read into runs, as NebulaMods' wordsOf builds it.
    struct ModRunSink {
        TextRunBuffer* mRuns;
        void code(uint32_t c) {
            mRuns->addCode(static_cast< char32_t >(c));
        }
        void tag(uint32_t group, uint32_t number, const uint16_t* pParams, uint32_t num) {
            mRuns->addTag(static_cast< u8 >(group), static_cast< u16 >(number), pParams, num);
        }
    };

    // The mod surface's texts of runtime/src/luma_tests.cpp: its tags in brackets, "[[", words that name no tag, UTF-8.
    const char* const cModTexts[] = {"A[wait 30]B", "[page]", "[color 1]x[color 0]", "[player]", "[icon 7][LARGE]", "[sound SE_A]",
                                     "[tag 6 5 0 0x1 2]", "[[a] [nope 1] [wait] [wait x] [color 256]", "[wait 1", "\xC3\xA9\xF0\x9F\x98\x80",
                                     "\xE3\x41[page]"};
    // NebulaText's tags as it wrote them before G7.3: the player's name ({player}) and the next page.
    const char16_t cOldPlayerTag[] = {0x1A, 0x0508, 0x0000, 0x0000};
    const char16_t cOldPageTag[] = {0x1A, 0x0106, 0x0001};
    const char16_t cToastHeading[] = u"Achievement get!";
    const char16_t cTapPrompt[] = u"Press ■ or tap the screen ■";
    // The wrap's width: 24 characters or tags a line.
    const f32 cWrapLimit = 7.0f * 24.0f;

    // The writers that need no message: NebulaText's two tags, the mod surface's texts (built in runs, written by the
    // game's writer, against nebula_text::encode), the prompt's own text. The differences.
    u32 checkWriters() {
        u32 differ = 0;
        char16_t units[4];
        const u16 form = 0;
        if (MR::writeInTextTag(units, MessageTagGroup_Localize, 0, &form, 1) != 4 || memcmp(units, cOldPlayerTag, sizeof(cOldPlayerTag)) != 0) {
            nebula_log("screen texts: differs: NebulaText's player tag\n");
            differ++;
        }
        if (MR::writeInTextTag(units, MessageTagGroup_Display, cMessageTagNextPage, nullptr, 0) != 3 ||
            memcmp(units, cOldPageTag, sizeof(cOldPageTag)) != 0) {
            nebula_log("screen texts: differs: NebulaText's page tag\n");
            differ++;
        }
        for (const char* pText : cModTexts) {
            TextRunBuffer runs;
            ModRunSink sink = {&runs};
            nebula_text::parse(pText, sink);
            const u32 units = MR::writeInText(runs.view(), nullptr, 0);
            MR::Text16 written;
            MR::writeInText(runs.view(), written.room(units + 1), units + 1);
            const u32 encodedUnits = nebula_text::encode(pText, nullptr, 0);
            MR::Text16 encoded;
            nebula_text::encode(pText, encoded.room(encodedUnits + 1), encodedUnits + 1);
            if (units != encodedUnits || memcmp(written.c_str(), encoded.c_str(), units * sizeof(char16_t)) != 0) {
                nebula_log("screen texts: differs: the mod text \"%s\": %u and %u units\n", pText, units, encodedUnits);
                differ++;
            }
        }
        MR::Text16 old;
        oldPrompt(old, cTapPrompt);
        TextRunBuffer prompt;
        TitleSequenceProductSub::makeTapPrompt(prompt, cTapPrompt);
        if (!sameAsOld(old.c_str(), prompt.view())) {
            nebula_log("screen texts: differs: the tap prompt\n");
            differ++;
        }
        return differ;
    }

    struct ScreenCount {
        u32 mWritten;
        u32 mPlain;
        u32 mColumns;
        u32 mToast;
        u32 mPrompt;
        u32 mWrapped;
        u32 mCompared;  // the messages the toast, prompt and wrap were compared on
    };

    // Every message of one message file through each screen's path, old against new. The messages that differ.
    u32 checkScreenFile(const char* pArchive, const char* pFile, u32* pMessages, u32 told) {
        const MessageData* const pData = new MessageData(pArchive);
        ScreenCount count = {0, 0, 0, 0, 0, 0, 0};
        Digest digest = makeDigest();
        u32 messages = 0;
        u32 differ = 0;
        for (u32 index = 0; index < pData->getMessageNum(); index++) {
            TextRuns runs;
            const char16_t* const pText = pData->mText + pData->mMessages[index].mText;
            u32 before = count.mWritten + count.mPlain + count.mColumns + count.mToast + count.mPrompt + count.mWrapped;
            if (!MR::getMessageTextRuns(pData->getRunFile(), index, &runs)) {
                differ++;
                continue;
            }
            messages++;
            // The game's writer of version 1 writes the message as the disc holds it.
            const u32 length = MR::inTextLength(pText, 0xFFFFFFFFu);
            MR::Text16 written;
            const u32 units = MR::writeInText(runs, written.room(length + 1), length + 1);
            count.mWritten += units != length || memcmp(written.c_str(), pText, length * sizeof(char16_t)) != 0 ? 1 : 0;
            // The settings menu's stage name, NebulaText's {message:}, the host's names.
            MR::Text16 oldText;
            MR::Text16 newText;
            oldPlain(oldText, pText);
            const u32 plainUnits = MR::getPlainText(newText, pText);
            count.mPlain += plainUnits != MR::textLength(oldText.c_str()) ||
                                    memcmp(oldText.c_str(), newText.c_str(), plainUnits * sizeof(char16_t)) != 0
                                ? 1
                                : 0;
            // The staff roll's columns.
            TextRunBuffer line;
            line.addInText(pText, 0xFFFFFFFFu);
            const TextRuns lineRuns = line.view();
            MR::InlineVector< const char16_t*, 3 > oldColumnTexts;
            MR::Text16 columnsText;
            oldColumns(columnsText, pText, &oldColumnTexts);
            MR::InlineVector< TextRunPos, 3 > begins;
            MR::InlineVector< TextRunPos, 3 > ends;
            MR::splitRuns(lineRuns, u'|', &begins, &ends);
            bool columns = oldColumnTexts.size() == ends.size();
            for (s32 i = 0; columns && i < ends.size(); i++) {
                TextRunBuffer column;
                column.addRuns(lineRuns, begins[i], ends[i]);
                columns = sameAsOld(oldColumnTexts[i], column.view());
            }
            count.mColumns += columns ? 0 : 1;
            // The reference: what each path makes of every message from its runs (the plain text, the columns, the
            // toast, the prompt, the wrap).
            for (u32 i = 0; i < plainUnits; i++) {
                digest.add(static_cast< u32 >(newText.c_str()[i]));
            }
            digest.add(static_cast< u32 >(ends.size()));
            for (s32 i = 0; i < ends.size(); i++) {
                TextRunBuffer column;
                column.addRuns(lineRuns, begins[i], ends[i]);
                digest.addRuns(column.view());
            }
            {
                TextRunBuffer toast;
                NebulaAchievementToast::makeText(toast, cToastHeading, pText);
                digest.addRuns(toast.view());
                TextRunBuffer prompt;
                TitleSequenceProductSub::makeTapPrompt(prompt, pText);
                digest.addRuns(prompt.view());
                TextRunBuffer wrapped;
                NebulaUi::wrapWordRuns(&wrapped, lineRuns, cWrapLimit, itemWidth, nullptr);
                digest.addRuns(wrapped.view());
            }
            // The toast, the prompt and the wrap read their text to its first 0 unit, a tag's parameter's too (the wrap
            // then stepped past the text's end, P-215): each is compared on the messages whose tags hold no 0.
            if (MR::textLength(pText) == length) {
                count.mCompared++;
                // The achievement toast with the message as its name.
                oldToast(oldText, cToastHeading, pText);
                TextRunBuffer toast;
                NebulaAchievementToast::makeText(toast, cToastHeading, pText);
                count.mToast += sameAsOld(oldText.c_str(), toast.view()) ? 0 : 1;
                // The tap prompt with the message as its text.
                oldPrompt(oldText, pText);
                TextRunBuffer prompt;
                TitleSequenceProductSub::makeTapPrompt(prompt, pText);
                count.mPrompt += sameAsOld(oldText.c_str(), prompt.view()) ? 0 : 1;
                // NebulaUi's word wrap.
                oldWrap(oldText, pText, cWrapLimit);
                TextRunBuffer wrapped;
                NebulaUi::wrapWordRuns(&wrapped, lineRuns, cWrapLimit, itemWidth, nullptr);
                count.mWrapped += sameAsOld(oldText.c_str(), wrapped.view()) ? 0 : 1;
            }

            if (count.mWritten + count.mPlain + count.mColumns + count.mToast + count.mPrompt + count.mWrapped != before) {
                if (told + differ < cToldDiffers) {
                    const char* const pName = pData->findMessageName(index);
                    nebula_log("screen texts: differs: %s %s: written %u, plain %u, columns %u, toast %u, prompt %u, wrapped %u\n", pFile,
                               pName != nullptr ? pName : "?", count.mWritten, count.mPlain, count.mColumns, count.mToast, count.mPrompt,
                               count.mWrapped);
                }
                differ++;
            }
        }
        nebula_log("screen texts: %s: %u messages, %u differ (%u written, %u plain, %u columns; of %u compared, %u toast, %u prompt, %u wrapped), "
                   "digest %08x%08x\n",
                   pFile, messages, differ, count.mWritten, count.mPlain, count.mColumns, count.mCompared, count.mToast, count.mPrompt,
                   count.mWrapped, static_cast< unsigned >(digest.mValue >> 32), static_cast< unsigned >(digest.mValue));
        *pMessages += messages;
        return differ;
    }
}  // namespace

namespace MR {
    u32 checkScreenTexts() {
        u32 differ = checkWriters();
        u32 files = 0;
        u32 messages = 0;
        AssetFolder* const pSystem = getArchive(cSystemArchive);
        NebulaArena* const pSystemArena = getArchiveArena(cSystemArchive);
        for (u32 i = 0; i < getLanguageNum(); i++) {
            const char* const pPrefix = getLanguagePrefixByIndex(i);
            const MR::FormattedName game("/%s/MessageData/Message", pPrefix);
            if (isFileExist(game.c_str(), false)) {
                differ += checkScreenFile(game.c_str(), game.c_str(), &messages, differ);
                files++;
            }
            const MR::FormattedName system("/%s/MessageData/System", pPrefix);
            if (pSystem != nullptr && pSystem->findFolder(system.c_str()) >= 0) {
                const MR::FormattedName mounted("/Memory/TextLayoutCheck/%s", pPrefix);
                if (sMounted == nullptr) {
                    sMounted = new bool[getLanguageNum()]();
                }
                if (!sMounted[i]) {
                    addArchive(pSystem->getSubFolder(system.c_str(), pSystemArena), pSystemArena, mounted.c_str());
                    sMounted[i] = true;
                }
                differ += checkScreenFile(mounted.c_str(), system.c_str(), &messages, differ);
                files++;
            }
        }
        nebula_log("screen texts: %u files, %u messages, %u differ\n", files, messages, differ);
        return files != 0 ? differ : 1;
    }
}  // namespace MR
