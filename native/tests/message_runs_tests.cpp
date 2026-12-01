// SPDX-License-Identifier: GPL-3.0-only
// A message file (NMSG version 4, Game/System/MessageHolder.hpp MessageFile) as the game reads it, on the file the cook
// writes (message_runs_fixture.inc, crates/nebula-import cook/message.rs tests::fixture, which that crate's test
// the_game_reads_the_runs_the_cook_writes keeps equal to the cook's bytes): each message's runs, written in the disc's
// text form, are the fixture's text to its 0; its tags' strings are the ones their parameters name; and attach refuses a
// file whose arrays are not whole.
#include "Game/System/MessageHolder.hpp"
#include "Game/Util/TextRuns.hpp"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, u32 index) {
        if (!ok) {
            printf("FAIL %s (%u)\n", pWhat, static_cast< unsigned >(index));
            sFailures++;
        }
    }

    alignas(4) const u8 cFixture[] = {
#include "message_runs_fixture.inc"
    };

    // A copy the file is attached in (attach takes the file as the game loads it, writable).
    alignas(4) u8 sFile[sizeof(cFixture)];

    MessageFile attachFixture() {
        memcpy(sFile, cFixture, sizeof(cFixture));
        MessageFile file;
        expect(file.attach(sFile, static_cast< u32 >(sizeof(sFile))), "the cook's file attaches", 0);
        return file;
    }

    void putUnits(std::vector< u16 >* pOut, char32_t code) {
        if (code >= 0x10000) {
            const u32 c = code - 0x10000;
            pOut->push_back(static_cast< u16 >(0xD800 | (c >> 10)));
            pOut->push_back(static_cast< u16 >(0xDC00 | (c & 0x3FF)));
        } else {
            pOut->push_back(static_cast< u16 >(code));
        }
    }

    // The message's runs in the disc's text form (a tag: 0x1A, its length in bytes and its group, its tag, its
    // parameters), without its 0; and its plain text checked against its text runs.
    std::vector< u16 > unitsOf(const MessageFile& rFile, u32 index) {
        const TextRuns text = rFile.getText(index);
        const MessageRecord& rRecord = rFile.getRecord(index);
        std::vector< u16 > out;
        std::vector< char32_t > plain;
        for (u32 r = 0; r < text.mRunNum; r++) {
            const MessageRun& rRun = text.mRuns[r];
            if (rRun.mKind == MessageRunKind_Text) {
                for (u32 i = 0; i < rRun.mCount; i++) {
                    putUnits(&out, text.getText(rRun)[i]);
                    plain.push_back(text.getText(rRun)[i]);
                }
            } else {
                const MessageTagRecord& rTag = text.getTag(rRun);
                out.push_back(0x1A);
                out.push_back(static_cast< u16 >((6 + 2 * rTag.mParamNum) | (rTag.mGroup << 8)));
                out.push_back(rTag.mTag);
                for (u32 i = 0; i < rTag.mParamNum; i++) {
                    out.push_back(text.getParams(rTag)[i]);
                }
            }
        }
        const char32_t* const pPlain = rFile.getPlainText(rRecord);
        expect(plain.size() == rRecord.mPlainNum && pPlain[rRecord.mPlainNum] == 0 &&
                   (plain.empty() || memcmp(plain.data(), pPlain, plain.size() * sizeof(char32_t)) == 0),
               "the plain text is the text runs", index);
        return out;
    }

    // The fixture's messages in the disc's text form (cook/message.rs tests::fixture): characters, a ruby read "ご", a
    // sound "SE_A", a pair and a lone surrogate, a colour; the same text again; an empty text; the number font's "12".
    const std::vector< u16 > cFirst = {u'H', u'i', 0x1A, 0xFF0A, 2,      0x0130, 0x5400, 0x8A9E, 0x1A,   0x0210, 0,      u'S',
                                       u'E', u'_', u'A', 0,      0xD83D, 0xDE00, 0xD800, 0x1A,   0xFF08, 0,      0x0100, u'!'};
    const std::vector< u16 > cFont = {0x1A, 0x0A0A, 0, u'1', u'2'};

    void testRunsAreTheText() {
        const MessageFile file = attachFixture();
        expect(file.getMessageNum() == 4 && file.getNodeNum() == 1 && file.getBranchNum() == 1, "the fixture's counts", file.getMessageNum());
        const std::vector< u16 > cWant[4] = {cFirst, cFirst, {}, cFont};
        u32 tags = 0;
        for (u32 m = 0; m < file.getMessageNum() && m < 4; m++) {
            expect(unitsOf(file, m) == cWant[m], "the runs are the text to its 0", m);
            const TextRuns text = file.getText(m);
            for (u32 r = 0; r < text.mRunNum; r++) {
                tags += text.mRuns[r].mKind == MessageRunKind_Tag;
            }
        }
        expect(tags == 7, "the fixture's tags", tags);
        expect(file.getRecord(0).mFirstRun == file.getRecord(1).mFirstRun && file.getRecord(0).mPlainText == file.getRecord(1).mPlainText,
               "a shared text is written once", 0);
        expect(file.getRecord(0).mCameraSetID == 1 && file.getRecord(0).mSoundId == 0 && file.getRecord(0).mAlreadyReadId == 5,
               "a message's attributes", 0);

        // The strings the tags name: the first message's ruby reads U+3054, its sound "SE_A"; the last message's number
        // font text "12". A colour names none.
        const TextRuns first = file.getText(0);
        const MessageTagRecord& rRuby = first.getTag(first.mRuns[1]);
        expect(rRuby.mGroup == 255 && rRuby.mTag == 2 && rRuby.mStringNum == 1 && first.getString(rRuby)[0] == 0x3054 &&
                   first.getString(rRuby)[1] == 0,
               "the ruby's reading", rRuby.mStringNum);
        const MessageTagRecord& rSound = first.getTag(first.mRuns[3]);
        const char32_t cSound[] = {'S', 'E', '_', 'A', 0};
        expect(rSound.mGroup == 2 && rSound.mStringNum == 4 && memcmp(first.getString(rSound), cSound, sizeof(cSound)) == 0,
               "the sound's name", rSound.mStringNum);
        expect(first.mRuns[4].mKind == MessageRunKind_Text && first.mRuns[4].mCount == 2 && first.getText(first.mRuns[4])[0] == 0x1F600 &&
                   first.getText(first.mRuns[4])[1] == 0xD800,
               "a character past U+FFFF is one code point, a lone surrogate keeps its value", first.mRuns[4].mCount);
        const MessageTagRecord& rColour = first.getTag(first.mRuns[5]);
        expect(rColour.mGroup == 255 && rColour.mTag == 0 && rColour.mStringNum == 0 && first.getString(rColour)[0] == 0,
               "a colour names no string", rColour.mStringNum);
        const TextRuns font = file.getText(3);
        const MessageTagRecord& rFont = font.getTag(font.mRuns[0]);
        expect(font.mRunNum == 1 && rFont.mGroup == 10 && rFont.mStringNum == 2 && font.getString(rFont)[0] == '1' &&
                   font.getString(rFont)[1] == '2',
               "the number font's text", rFont.mStringNum);

        // The reader walks the first message item by item: its characters as code points, its tags as records.
        TextRunReader reader(first, TextRunReader::end(first));
        std::vector< u32 > codes;
        u32 readTags = 0;
        u32 code = 0;
        const MessageTagRecord* pTag = nullptr;
        for (TextRunReader::Item item = reader.Next(&code, &pTag); item != TextRunReader::Item_End; item = reader.Next(&code, &pTag)) {
            if (item == TextRunReader::Item_Char) {
                codes.push_back(code);
            } else {
                readTags++;
            }
        }
        const std::vector< u32 > cCodes = {'H', 'i', 0x8A9E, 0x1F600, 0xD800, '!'};
        expect(codes == cCodes && readTags == 3, "the reader's code points and tags", static_cast< u32 >(codes.size()));
    }

    // A copy of the fixture with one u32 changed at that offset, attached in `size` bytes.
    bool attachesWith(size_t offset, u32 value, size_t size = sizeof(cFixture)) {
        memcpy(sFile, cFixture, sizeof(cFixture));
        memcpy(sFile + offset, &value, sizeof(value));
        MessageFile file;
        const bool attached = file.attach(sFile, static_cast< u32 >(size));
        expect(attached == (file.getMessageNum() != 0), "attach leaves nothing attached when it refuses", static_cast< u32 >(offset));
        return attached;
    }

    void testBrokenFilesAreRefused() {
        const MessageFileHeader* pHeader = reinterpret_cast< const MessageFileHeader* >(cFixture);
        const size_t version = offsetof(MessageFileHeader, mVersion);
        const size_t message = pHeader->mMessageOffset;
        const size_t run = pHeader->mRunOffset;
        const size_t tag = pHeader->mTagOffset;
        expect(attachesWith(version, cMessageFileVersion), "the fixture unchanged", 0);
        expect(!attachesWith(version, 1), "a file of version 1", 1);
        expect(!attachesWith(version, 2), "a file of version 2", 2);
        expect(!attachesWith(offsetof(MessageFileHeader, mRunOffset), static_cast< u32 >(sizeof(cFixture))), "runs past the file", 3);
        expect(!attachesWith(offsetof(MessageFileHeader, mRunOffset), pHeader->mRunOffset + 2), "runs out of their alignment", 4);
        expect(!attachesWith(version, cMessageFileVersion, sizeof(cFixture) - 2), "a file cut short", 5);
        expect(!attachesWith(offsetof(MessageFileHeader, mCodeNum), 0x40000000u), "code points past the file", 6);
        expect(!attachesWith(offsetof(MessageFileHeader, mMessageNum), 0x10000000u), "messages past the file", 7);
        // The first message's runs past the runs; its plain text with no 0 after it.
        expect(!attachesWith(message + offsetof(MessageRecord, mRunNum), pHeader->mRunNum + 1), "a message's runs past the runs", 8);
        expect(!attachesWith(message + offsetof(MessageRecord, mPlainNum), 1), "a plain text with no 0 after it", 9);
        // The first message's first run, its text's count past the code points.
        expect(!attachesWith(run + offsetof(MessageRun, mCount), pHeader->mCodeNum + 1), "a text run past the code points", 10);
        // Its second run, a tag, naming a record past the tags, then made a kind of no run.
        expect(!attachesWith(run + sizeof(MessageRun) + offsetof(MessageRun, mFirst), pHeader->mTagNum), "a tag run past the records", 11);
        expect(!attachesWith(run + sizeof(MessageRun) + offsetof(MessageRun, mKind), 2), "a run of no kind", 12);
        // The first tag's parameters past the units; its string with no 0 after it; its string named an argument's runs.
        expect(!attachesWith(tag + offsetof(MessageTagRecord, mParamNum), pHeader->mParamNum + 1), "parameters past the units", 13);
        expect(!attachesWith(tag + offsetof(MessageTagRecord, mStringNum), 0), "a string with no 0 after it", 14);
        expect(!attachesWith(tag, 255 | MessageTagString_Runs << 8), "a file's tag naming argument runs", 15);
        MessageFile none;
        expect(!none.attach(nullptr, 0) && !none.attach(sFile, static_cast< u32 >(sizeof(MessageFileHeader) - 1)), "no file", 16);
    }
}  // namespace

int main() {
    testRunsAreTheText();
    testBrokenFilesAreRefused();
    if (sFailures != 0) {
        printf("%d failure(s)\n", sFailures);
        return 1;
    }
    printf("message runs: all passed\n");
    return 0;
}
