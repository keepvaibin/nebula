#pragma once

#include "Game/Util/NameIndex.hpp"
#include "Game/Util/TextRuns.hpp"
#ifdef NEBULA_GAME_MODULE
#include <nebula_format.h>
#else
#include <cstdio>
#endif
#include <cstring>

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
    // Optional Switch ZZZ_* message overlay (/MessageData/SwitchMessage), mounted when present.
    MessageData* mSwitchOverlay;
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

namespace SwitchMessages {
    struct FallbackEntry {
        const char* mKey;
        const char32_t* mCodes;
        MessageRun mRun;
    };

#define NEBULA_SWITCH_FALLBACK(key, text)                                                                                    \
    {                                                                                                                        \
        key, U##text, { MessageRunKind_Text, 0, static_cast< u32 >((sizeof(U##text) / sizeof(char32_t)) - 1) }               \
    }

    // Sorted in ASCII order by mKey for binary search.
    inline const FallbackEntry cFallbacks[] = {
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_01", "Ground Pound"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_02", "Spin Jump"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_03", "Triple Jump"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_04", "Backward Somersault"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_05", "Wall Jump"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_06", "Side Somersault"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_07", "Long Jump"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_08", "Hold/Throw"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_09", "Flutter Kick"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_10", "Dive"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_11", "Skate"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_12", "Stop an Enemy (Player 2)"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_13", "Make Mario Jump (Player 2)"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Action_14", "Super Jump (Player 2)"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_01", "In the air, press ZL"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_02", "In the air, shake Controller or press Y"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_03", "While running, press A > A > A"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_04", "Press ZL > A"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_05", "Jump toward a wall and press A on contact"),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_Layout_ActionGuideItem_Instruction_06", "While running, tilt L-Stick in the opposite direction and press A"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_07", "While running, press ZL + A"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_08", "Shake Controller or press Y"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_09", "In water, hold A"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_10", "Press ZL on the water's surface"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_11", "While on ice, shake Controller or press Y"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_12", "Point at an enemy and press A/B"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ActionGuideItem_Instruction_13", "Point at Mario and press A/B"),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_Layout_ActionGuideItem_Instruction_14", "Point at Mario and press A/B in sync with Player 1"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_AssistNotificationTxtAm", "Assist Mode"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_ButtonSetting_Help", "Help"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpAB", "B/A"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpAim", "Controller"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpAim_00", "Pointer (aim)"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpAim_01", "Aim with Pointer"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpCam_00", "Change Camera View"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpCam_01", "Change Camera View"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpCrouch", "Crouch"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpDL", "Left"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpDRD", "A/B/Down"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpDU", "Up"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpJumpSwim", "Jump, Swim"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpL", "L"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpMinus", "-"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpMove_00", "Move Mario"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpMove_01", "Move"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpPause", "Pause Menu"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpPlus", "+"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpPoint", "Pointer"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpR", "R"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpReCamera", "Camera Reset"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpRePoint", "Reset Pointer"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpSL", "SL"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpSR", "SR"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpShoot", "Shoot a Star Bit"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpSpin", "Controller"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpSpin_00", "Spin"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpSpin_01", "Spin (shake)"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpStick", "Stick"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpStickD", "D-Pad"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpStickDU", "Up+Stick"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpStickL", "L-Stick"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpStickR", "R-Stick"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpStop", "Stop an Enemy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpTxtNoti", "Shown with Joy-Con (R) for P1 and Joy-Con (L) for P2."),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpXY", "X/Y"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpZL", "ZL"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_HelpZR", "ZR"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Help_1P", "Solo Mode"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Help_2P", "Co-Star Mode"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Help_ActionGuide", "Actions"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_OpenSoundtrackTxtOpen", "-"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_SoundtrackMenuSubtitle", ""),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_SoundtrackMenuTitle", "Super Mario Galaxy\nOriginal Soundtrack"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_01", "Overture"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_02", "The Star Festival"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_03", "Attack of the Airships"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_04", "Catastrophe"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_05", "Peach's Castle Stolen"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_06", "Enter the Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_07", "Egg Planet"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_08", "Rosalina in the Observatory 1"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_09", "The Honeyhive"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_10", "Space Junk Road"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_11", "Battlerock Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_12", "Beach Bowl Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_13", "Rosalina in the Observatory 2"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_14", "Enter Bowser Jr.!"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_15", "Waltz of the Boos"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_16", "Buoy Base Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_17", "Gusty Garden Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_18", "Rosalina in the Observatory 3"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_19", "King Bowser"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_20", "Melty Molten Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_21", "The Galaxy Reactor"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_22", "Final Battle with Bowser"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_23", "Daybreak - A New Dawn"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_24", "Birth"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_25", "Super Mario Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_26", "Purple Comet"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_27", "Blue Sky Athletic"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_28", "Super Mario 2007"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_29", "File Select"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_30", "Luma"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_31", "Gateway Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_32", "Stolen Grand Star"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_33", "To the Observatory Grounds 1"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_34", "Observation Dome"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_35", "Course Select"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_36", "Dino Piranha"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_37", "A Chance to Grab a Star!"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_38", "A Tense Moment"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_39", "Big Bad Bugaboom"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_40", "King Kaliente"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_41", "The Toad Brigade"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_42", "Airship Armada"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_43", "Aquatic Race"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_44", "Space Fantasy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_45", "Megaleg"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_46", "To the Observatory Grounds 2"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_47", "Space Athletic"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_48", "Speedy Comet"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_49", "Beach Bowl Galaxy - Undersea"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_50", "Interlude"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_51", "Bowser's Stronghold Appears"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_52", "The Fiery Stronghold"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_53", "The Big Staircase"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_54", "Bowser Appears"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_55", "Star Ball"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_56", "The Library"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_57", "Buoy Base Galaxy - Undersea"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_58", "Rainbow Mario"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_59", "Chase the Bunnies!"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_60", "Help!"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_61", "Major Burrows"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_62", "Pipe Interior"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_63", "Cosmic Comet"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_64", "Drip Drop Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_65", "Kingfin"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_66", "Boo Race"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_67", "Ice Mountain"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_68", "Ice Mario"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_69", "Lava Path"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_70", "Fire Mario"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_71", "Dusty Dune Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_72", "Heavy Metal Mecha-Bowser"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_73", "A-wa-wa-wa!"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_74", "Deep Dark Galaxy"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_75", "Kamella"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_76", "Star Ball 2"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_77", "Sad Girl"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_78", "Flying Mario"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_79", "Star Child"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_80", "A Wish"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_81", "Family"),
        NEBULA_SWITCH_FALLBACK("ZZZ_Layout_Soundtrack_82", "Good Night"),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page1_000",
            "Though it was time to sleep, the\nLumas were so excited that even\na bedtime story couldn't calm\nthem down.\n\n"
            "\"What's this new world gonna be like?\"\n\"I hope it's wilder than the last!\"\n\"Mama, I'm scared! Can I sleep\nin your bed?\""),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page2_000",
            "The girl picked up her guitar, sat on\nthe bed, and began plucking out a\nlullaby. The Lumas surrounded her,\n"
            "jostling for the best spots to hear\nher play.\n\nThe calming tones of the music\nechoed through the bedroom and\nbeckoned them to sleep."),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page3_000",
            "\"Good night, my dears.\" But the\nonce-noisy Lumas had already\nslipped into the world of dreams.\n\n"
            "The girl placed the guitar\nnear her pillow and then\nlay down on the bed."),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page4_000",
            "The girl would soon join the Lumas\nin their slumber as their comet traveled\ntoward planets on journeys all their own.\n\n"
            "When next they woke, they would continue\ntheir search for the birthplace of the Lumas."),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page5_000",
            "As the girl drifted off to sleep, she\nthought, \"It's so exciting to meet\nnew people. It can be a little scary,\n"
            "but that's part of what makes it fun.\n\n\"Greeting old friends can be just\nas exciting.\""),
        NEBULA_SWITCH_FALLBACK("ZZZ_PictureBookChapter10_Page6_000", "\"Maybe next time, I'll visit an\nentirely new world.\""),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page7_000",
            "\"Goodbye to those we met on this\njourney. I will cherish the memories\nforever.\n\n"
            "\"And to those we will meet on the next\njourney, hello.\""),
        NEBULA_SWITCH_FALLBACK("ZZZ_PictureBookChapter10_Page8_000", "\"May the stars shine down on you...\n\n\"Good night.\""),
        NEBULA_SWITCH_FALLBACK(
            "ZZZ_PictureBookChapter10_Page9_000",
            "With the Lumas and the girl onboard,\nthe comet hurtled through the starry\nskies, chasing the light to a new\njourney."),
        NEBULA_SWITCH_FALLBACK("ZZZ_PictureBookChapter10_Page9_001", "-The End-"),
        NEBULA_SWITCH_FALLBACK("ZZZ_PictureBookChapter10_Title", "Epilogue\n-Good Night-"),
    };

#undef NEBULA_SWITCH_FALLBACK

    inline u32 fallbackCount() {
        return static_cast< u32 >(sizeof(cFallbacks) / sizeof(cFallbacks[0]));
    }

    inline const char* makeZzzKey(const char* pKey, char* pBuf, u32 bufSize) {
        if (pKey == nullptr || pBuf == nullptr || bufSize == 0) {
            return nullptr;
        }
        if (std::strncmp(pKey, "ZZZ_", 4) == 0) {
            return nullptr;
        }
#ifdef NEBULA_GAME_MODULE
        nebula_snprintf(pBuf, bufSize, "ZZZ_%s", pKey);
#else
        std::snprintf(pBuf, bufSize, "ZZZ_%s", pKey);
#endif
        return pBuf;
    }

    inline TextRuns findFallback(const char* pKey) {
        if (pKey == nullptr) {
            return TextRuns::none();
        }
        u32 low = 0;
        u32 high = fallbackCount();
        while (low < high) {
            const u32 mid = low + (high - low) / 2;
            const int cmp = std::strcmp(pKey, cFallbacks[mid].mKey);
            if (cmp == 0) {
                const FallbackEntry& rEntry = cFallbacks[mid];
                return TextRuns{&rEntry.mRun, rEntry.mRun.mCount != 0 ? 1u : 0u, rEntry.mCodes, nullptr, nullptr, nullptr};
            }
            if (cmp < 0) {
                high = mid;
            } else {
                low = mid + 1;
            }
        }
        return TextRuns::none();
    }

    inline TextRuns findFallbackWithZzz(const char* pKey) {
        if (const TextRuns exact = findFallback(pKey); !exact.isNone()) {
            return exact;
        }
        char zzzKey[256];
        if (const char* pZzz = makeZzzKey(pKey, zzzKey, sizeof(zzzKey))) {
            return findFallback(pZzz);
        }
        return TextRuns::none();
    }
}  // namespace
