#pragma once

#include "Game/Util/NameIndex.hpp"
#include "Game/Util/TextRuns.hpp"

class Table;
class TalkMessageInfo;
class TalkNode;

// A message file as the importer cooks it (crates/nebula-import cook/message.rs, NMSG version 4): each message parsed
// once into runs, text runs of code points and typed tag records (TextRuns.hpp). Counts and offsets from the file's
// start, every array 4-aligned except the parameter units (2).
struct MessageFileHeader {
    char mMagic[4];  // "NMSG"
    u32 mVersion;    // cMessageFileVersion
    u32 mMessageNum;
    u32 mMessageOffset;
    u32 mNodeNum;
    u32 mNodeOffset;
    u32 mBranchNum;
    u32 mBranchOffset;
    u32 mRunNum;
    u32 mRunOffset;
    u32 mTagNum;
    u32 mTagOffset;
    u32 mCodeNum;  // code points
    u32 mCodeOffset;
    u32 mParamNum;  // a tag's parameter units
    u32 mParamOffset;
};

static const u32 cMessageFileVersion = 4;

// A message: its runs, its plain text (its text runs' code points one after another, a 0 after the last), and how it
// is talked.
struct MessageRecord {
    u32 mFirstRun;
    u32 mRunNum;
    u32 mPlainText;
    u32 mPlainNum;
    // P-192: a u16 and bytes, the sound, area and already-read ids signed bytes; -1 for none.
    u32 mCameraSetID;
    s32 mSoundId;
    s32 mAreaId;
    s32 mAlreadyReadId;
    u8 mCameraType;
    u8 mTalkType;
    u8 mBalloonType;
    u8 mReserved;
};

static_assert(sizeof(MessageFileHeader) == 64 && sizeof(MessageRecord) == 36, "NMSG layout");

// A message file read in place. attach checks every count, offset and index once against the file's size and the
// arrays; the getters then need no check.
class MessageFile {
public:
    MessageFile()
        : mHeader(nullptr), mMessages(nullptr), mNodes(nullptr), mBranches(nullptr), mRuns(nullptr), mTags(nullptr), mCodes(nullptr),
          mParams(nullptr) {
    }

    // False for a file that is not NMSG version 4 or whose arrays are not whole and inside it (nothing is attached then).
    bool attach(u8* pFile, u32 size);

    u32 getMessageNum() const {
        return mHeader != nullptr ? mHeader->mMessageNum : 0;
    }
    u32 getNodeNum() const {
        return mHeader != nullptr ? mHeader->mNodeNum : 0;
    }
    u32 getBranchNum() const {
        return mHeader != nullptr ? mHeader->mBranchNum : 0;
    }
    // index < getMessageNum().
    const MessageRecord& getRecord(u32 index) const {
        return mMessages[index];
    }
    // The text in runs of message index (< getMessageNum()).
    TextRuns getText(u32 index) const {
        const MessageRecord& rRecord = mMessages[index];
        return TextRuns{mRuns + rRecord.mFirstRun, rRecord.mRunNum, mCodes, mTags, mParams, nullptr};
    }
    // Its plain text: rRecord.mPlainNum code points and a 0.
    const char32_t* getPlainText(const MessageRecord& rRecord) const {
        return mCodes + rRecord.mPlainText;
    }
    TalkNode* getNodes() const {
        return mNodes;
    }
    const u32* getBranches() const {
        return mBranches;
    }

private:
    const MessageFileHeader* mHeader;
    const MessageRecord* mMessages;
    TalkNode* mNodes;
    const u32* mBranches;
    const MessageRun* mRuns;
    const MessageTagRecord* mTags;
    const char32_t* mCodes;
    const u16* mParams;
};

inline bool MessageFile::attach(u8* pFile, u32 size) {
    *this = MessageFile();
    // A flow node's bytes (TalkNode, TalkNodeCtrl.hpp, asserts it).
    const u64 cNodeBytes = 16;
    // An array of num items of that size and alignment at offset, inside the file.
    const auto inside = [size](u32 offset, u32 num, u64 itemSize, u32 align) {
        return offset % align == 0 && static_cast< u64 >(offset) + static_cast< u64 >(num) * itemSize <= size;
    };
    if (pFile == nullptr || size < sizeof(MessageFileHeader)) {
        return false;
    }
    const MessageFileHeader* pHeader = reinterpret_cast< const MessageFileHeader* >(pFile);
    if (pHeader->mMagic[0] != 'N' || pHeader->mMagic[1] != 'M' || pHeader->mMagic[2] != 'S' || pHeader->mMagic[3] != 'G' ||
        pHeader->mVersion != cMessageFileVersion || !inside(pHeader->mMessageOffset, pHeader->mMessageNum, sizeof(MessageRecord), 4) ||
        !inside(pHeader->mNodeOffset, pHeader->mNodeNum, cNodeBytes, 4) || !inside(pHeader->mBranchOffset, pHeader->mBranchNum, sizeof(u32), 4) ||
        !inside(pHeader->mRunOffset, pHeader->mRunNum, sizeof(MessageRun), 4) ||
        !inside(pHeader->mTagOffset, pHeader->mTagNum, sizeof(MessageTagRecord), 4) ||
        !inside(pHeader->mCodeOffset, pHeader->mCodeNum, sizeof(char32_t), 4) ||
        !inside(pHeader->mParamOffset, pHeader->mParamNum, sizeof(u16), 2)) {
        return false;
    }
    const MessageRecord* pMessages = reinterpret_cast< const MessageRecord* >(pFile + pHeader->mMessageOffset);
    const MessageRun* pRuns = reinterpret_cast< const MessageRun* >(pFile + pHeader->mRunOffset);
    const MessageTagRecord* pTags = reinterpret_cast< const MessageTagRecord* >(pFile + pHeader->mTagOffset);
    const char32_t* pCodes = reinterpret_cast< const char32_t* >(pFile + pHeader->mCodeOffset);
    // first and num inside an array of total; ended: a 0 code point follows them.
    const auto span = [](u32 first, u32 num, u32 total) { return static_cast< u64 >(first) + num <= total; };
    const auto ended = [&](u32 first, u32 num) {
        return span(first, num, pHeader->mCodeNum) && first + num < pHeader->mCodeNum && pCodes[first + num] == 0;
    };
    for (u32 i = 0; i < pHeader->mMessageNum; i++) {
        if (!span(pMessages[i].mFirstRun, pMessages[i].mRunNum, pHeader->mRunNum) || !ended(pMessages[i].mPlainText, pMessages[i].mPlainNum)) {
            return false;
        }
    }
    for (u32 i = 0; i < pHeader->mRunNum; i++) {
        const MessageRun& rRun = pRuns[i];
        const bool ok = rRun.mKind == MessageRunKind_Text ? span(rRun.mFirst, rRun.mCount, pHeader->mCodeNum)
                                                          : rRun.mKind == MessageRunKind_Tag && rRun.mFirst < pHeader->mTagNum && rRun.mCount == 1;
        if (!ok) {
            return false;
        }
    }
    // A file's tag strings are code points (an argument's runs are a game text's own, TextRunBuffer::setArgument).
    for (u32 i = 0; i < pHeader->mTagNum; i++) {
        if (pTags[i].mStringForm != MessageTagString_Codes || !span(pTags[i].mParam, pTags[i].mParamNum, pHeader->mParamNum) ||
            !ended(pTags[i].mString, pTags[i].mStringNum)) {
            return false;
        }
    }
    mHeader = pHeader;
    mMessages = pMessages;
    mNodes = reinterpret_cast< TalkNode* >(pFile + pHeader->mNodeOffset);
    mBranches = reinterpret_cast< const u32* >(pFile + pHeader->mBranchOffset);
    mRuns = pRuns;
    mTags = pTags;
    mCodes = pCodes;
    mParams = reinterpret_cast< const u16* >(pFile + pHeader->mParamOffset);
    return true;
}

class MessageData {
public:
    // A flow node's next (a message's) or a branch with none.
    static const u32 cNoNode = 0xFFFFFFFFu;

    MessageData(const char*);

    bool getMessageDirect(TalkMessageInfo*, const char*) const;
    // False for an index past the messages.
    bool getMessage(TalkMessageInfo*, u32 index) const;
    TalkNode* findNode(const char*) const;
    TalkNode* getNode(u32) const;
    TalkNode* getBranchNode(u32) const;
    bool isValidBranchNode(u32) const;
    // The message an id names, or -1 (no id, or one the file lacks): one probe of the index made at load.
    s32 findMessageIndex(const char*) const;
    // The id of the message of that number, or null: a walk of the index, for a rare lookup.
    const char* findMessageName(u32) const;

    u32 getMessageNum() const {
        return mFile.getMessageNum();
    }
    const MessageFile& getFile() const {
        return mFile;
    }

    Table* mIDTable;
    MessageFile mFile;
    // Each message's id to its number, from the id table when the file is loaded (P-189: a binary search of the table,
    // finding its columns by name at every probe, ran at each fetch).
    MR::NameIndex mIndex;
    // The Observatory Luma's talk that Nebula's own talk takes its settings from, or -1.
    s32 mNebulaTalkIndex;
};

class MessageHolder {
public:
    MessageHolder();

    void initSceneData();
    void destroySceneData();
    void initSystemData();
    void initGameData();
    // Dev Mode's messages reload (CONTRACT-M1-M2 8.3; NEBULA_OPTION_DEV_TEXT_RELOAD), at the frame's start: the game's
    // messages read again when the store has another file for them. A look-up by name has the new text at once; the
    // scene's talk keeps the data its nodes point into and takes the new data with the next scene (initSceneData). The
    // old data stays, so a window open now shows its text to the end.
    void reloadIfAsked();

    MessageData* mSystemMessageData;
    MessageData* mGameMessageData;
    MessageData* mSceneMessageData;
    u32 mTextReloadTaken;  // the last NEBULA_OPTION_DEV_TEXT_RELOAD number taken
};

class MessageSystem {
public:
    static bool getSystemMessageDirect(TalkMessageInfo*, const char*);
    static bool getGameMessageDirect(TalkMessageInfo*, const char*);
    static bool getLayoutMessageDirect(TalkMessageInfo*, const char*);
    static MessageData* getSceneMessageData();
};
