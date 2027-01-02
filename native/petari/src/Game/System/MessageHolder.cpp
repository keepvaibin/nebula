#include "Game/System/NebulaMods.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/NPC/TalkMessageInfo.hpp"
#include "Game/NPC/TalkNodeCtrl.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/System/NebulaTextReplace.hpp"
#include <cstring>
#include "Game/System/AssetFolder.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include <nebula_format.h>
#include <nebula_module.h>

namespace {
    const char* const cSystemMessageArc = "/Memory/SystemMessage";
    const char* const cMessageArc = "/MessageData/Message";
    const char* const cSwitchMessageArc = "/MessageData/SwitchMessage";
}  // namespace

bool MessageData::getMessageDirect(TalkMessageInfo* pMessageInfo, const char* pMessage) const {
    // No id (a placement without a message name) finds no message, as an unknown id does.
    if (pMessage == nullptr) {
        return false;
    }

    // A mod's words: a line of the game keeps its talk (camera set, sound, camera, talk and balloon type, area), a new line
    // takes the talk of the game's line it names as like, else an ordinary talk.
    const char* pLike = nullptr;
    if (const TextRuns words = NebulaMods::text(pMessage, &pLike); !words.isNone()) {
        const s32 talkIndex = findMessageIndex(pLike != nullptr ? pLike : pMessage);
        if (talkIndex < 0 || !getMessage(pMessageInfo, static_cast< u32 >(talkIndex))) {
            *pMessageInfo = TalkMessageInfo();
        }
        pMessageInfo->mText = NebulaTextReplace::shown(words);
        return true;
    }

    // Nebula's own talk (Nebula_<id>: the Achievement Luma's): an Observatory Luma's talk settings (a normal talk in
    // its balloon, with its voice and camera) and Nebula's words in the played language.
    static const char cNebula[] = "Nebula_";
    if (MR::isEqualStringPrefix(pMessage, cNebula)) {
        const TextRuns text = NebulaText::getTalk(pMessage + sizeof(cNebula) - 1);
        if (text.isNone() || mNebulaTalkIndex < 0 || static_cast< u32 >(mNebulaTalkIndex) >= getMessageNum()) {
            return false;
        }
        getMessage(pMessageInfo, mNebulaTalkIndex);
        pMessageInfo->mText = text;
        return true;
    }
    s32 messageIndex = findMessageIndex(pMessage);

    if (messageIndex >= 0) {
        return getMessage(pMessageInfo, messageIndex);
    }

    char zzzKey[256];
    const char* pZzz = SwitchMessages::makeZzzKey(pMessage, zzzKey, sizeof(zzzKey));
    if (pZzz != nullptr) {
        const s32 zzzIndex = findMessageIndex(pZzz);
        if (zzzIndex >= 0) {
            return getMessage(pMessageInfo, zzzIndex);
        }
    }

    if (mSwitchOverlay != nullptr) {
        const s32 overlayIndex = mSwitchOverlay->findMessageIndex(pMessage);
        if (overlayIndex >= 0) {
            return mSwitchOverlay->getMessage(pMessageInfo, static_cast< u32 >(overlayIndex));
        }
        if (pZzz != nullptr) {
            const s32 overlayZzzIndex = mSwitchOverlay->findMessageIndex(pZzz);
            if (overlayZzzIndex >= 0) {
                return mSwitchOverlay->getMessage(pMessageInfo, static_cast< u32 >(overlayZzzIndex));
            }
        }
    }

    if (const TextRuns fallback = SwitchMessages::findFallbackWithZzz(pMessage); !fallback.isNone()) {
        *pMessageInfo = TalkMessageInfo();
        pMessageInfo->mText = NebulaTextReplace::shown(fallback);
        return true;
    }

    return false;
}

bool MessageData::getMessage(TalkMessageInfo* pMessageInfo, u32 index) const {
    if (index >= getMessageNum()) {
        return false;
    }

    const MessageRecord& rRecord = mFile.getRecord(index);
    pMessageInfo->mText = NebulaTextReplace::shown(mFile.getText(index));
    pMessageInfo->mCameraSetID = rRecord.mCameraSetID;
    // The disc's talk voice is a number 0 to 254 (-1, its 255, none). Game files cooked before 2.1.0 read it as a signed
    // byte, which left the 90 messages of the voices from 128 up silent (GitHub 137).
    pMessageInfo->mSoundId = rRecord.mSoundId >= -128 && rRecord.mSoundId <= -2 ? rRecord.mSoundId + 256 : rRecord.mSoundId;
    pMessageInfo->mCameraType = rRecord.mCameraType;
    pMessageInfo->mTalkType = rRecord.mTalkType;
    pMessageInfo->mAreaId = rRecord.mAreaId;
    pMessageInfo->mAlreadyReadId = rRecord.mAlreadyReadId;
    pMessageInfo->mBalloonType = rRecord.mBalloonType;

    return true;
}

TalkNode* MessageData::findNode(const char* pMessage) const {
    s32 messageIndex = findMessageIndex(pMessage);

    for (u32 i = 0; i < mFile.getNodeNum(); i++) {
        TalkNode* pNode = &mFile.getNodes()[i];

        if (pNode->mNodeType == TalkNodeType_Message && static_cast< s32 >(pNode->mIndex) == messageIndex) {
            return pNode;
        }
    }

    return nullptr;
}

TalkNode* MessageData::getNode(u32 index) const {
    return &mFile.getNodes()[index];
}

TalkNode* MessageData::getBranchNode(u32 index) const {
    return &mFile.getNodes()[mFile.getBranches()[index]];
}

bool MessageData::isValidBranchNode(u32 index) const {
    return mFile.getBranches()[index] != cNoNode;
}

MessageHolder::MessageHolder()
    : mSystemMessageData(nullptr), mGameMessageData(nullptr), mSceneMessageData(nullptr), mTextReloadTaken(0) {
}

void MessageHolder::reloadIfAsked() {
    const u32 asked = NebulaHost::option(NEBULA_OPTION_DEV_TEXT_RELOAD);
    if (asked == mTextReloadTaken) {
        return;
    }
    mTextReloadTaken = asked;
    if (mGameMessageData != nullptr) {
        // Kept for the session, as the start's are.
        NebulaArena::CurrentScope scope(Arenas::permanent());
        if (MR::reloadArchive(::cMessageArc, Arenas::permanent()) != nullptr) {
            mGameMessageData = new MessageData(::cMessageArc);
            if (MR::isFileExist(::cSwitchMessageArc, true)) {
                (void)MR::reloadArchive(::cSwitchMessageArc, Arenas::permanent());
                mGameMessageData->mSwitchOverlay = new MessageData(::cSwitchMessageArc);
            }
            nebula_log("messages: read again (Dev Mode)\n");
        }
    }
    NebulaHost::gameContext(NEBULA_CONTEXT_DEV_TEXT_READ, static_cast< s32 >(asked));
}

void MessageHolder::initSceneData() {
    NebulaTextReplace::beginScene();
    mSceneMessageData = mGameMessageData;
}

void MessageHolder::destroySceneData() {
    mSceneMessageData = nullptr;
}

bool MessageSystem::getSystemMessageDirect(TalkMessageInfo* pMessageInfo, const char* pMessageId) {
    return MR::getGameSystemObjHolder()->mMessageHolder->mSystemMessageData->getMessageDirect(pMessageInfo, pMessageId);
}

bool MessageSystem::getGameMessageDirect(TalkMessageInfo* pMessageInfo, const char* pMessageId) {
    return MR::getGameSystemObjHolder()->mMessageHolder->mGameMessageData->getMessageDirect(pMessageInfo, pMessageId);
}

bool MessageSystem::getLayoutMessageDirect(TalkMessageInfo* pMessageInfo, const char* pMessageId) {
    return MR::getGameSystemObjHolder()->mMessageHolder->mGameMessageData->getMessageDirect(pMessageInfo, pMessageId);
}

MessageData* MessageSystem::getSceneMessageData() {
    return MR::getGameSystemObjHolder()->mMessageHolder->mSceneMessageData;
}

MessageData::MessageData(const char* pArchiveName)
    : mIDTable(nullptr), mFile(), mIndex(), mNebulaTalkIndex(-1), mSwitchOverlay(nullptr) {
    AssetFolder* pArchive = MR::getArchive(pArchiveName);

    AssetFolder::Resource message;
    pArchive->findResource("Message.bmg", &message);
    u8* msgData = static_cast< u8* >(message.mData);
    u8* mapData = (u8*)pArchive->getResource("MessageId.tbl");

    mIDTable = new Table();
    mIDTable->attach(mapData);

    const u32 size = message.mSize;
    const MessageFileHeader* const pHeader = reinterpret_cast< const MessageFileHeader* >(msgData);
    if (size < sizeof(MessageFileHeader) || pHeader->mMagic[0] != 'N' || pHeader->mMagic[1] != 'M' || pHeader->mMagic[2] != 'S' ||
        pHeader->mMagic[3] != 'G') {
        NEBULA_PANIC("%s: Message.bmg the importer did not cook", pArchiveName);
    }
    if (!mFile.attach(msgData, size)) {
        NEBULA_PANIC("%s: Message.bmg is not whole (NMSG version %u, this game reads %u)", pArchiveName,
                     static_cast< unsigned >(pHeader->mVersion), static_cast< unsigned >(cMessageFileVersion));
    }

    const s32 idColumn = mIDTable->searchItemInfo("MessageId");
    const s32 indexColumn = mIDTable->searchItemInfo("Index");
    if (idColumn < 0 || indexColumn < 0) {
        NEBULA_PANIC("%s: MessageId.tbl has no MessageId or Index column", pArchiveName);
    }
    const s32 rows = mIDTable->getNumEntries();
    mIndex.reset(static_cast< u32 >(rows));
    for (s32 i = 0; i < rows; i++) {
        const char* pName = nullptr;
        s32 index = -1;
        if (!mIDTable->getValueFast(i, idColumn, &pName) || !mIDTable->getValueFast(i, indexColumn, &index) || index < 0) {
            NEBULA_PANIC("%s: MessageId.tbl row %d is not a message id and a number", pArchiveName, static_cast< int >(i));
        }
        // The first row of an id is the one a fetch finds.
        mIndex.add(pName, static_cast< u32 >(index));
    }
    mNebulaTalkIndex = findMessageIndex("AstroGalaxy_Tico034");
}

s32 MessageData::findMessageIndex(const char* pMessage) const {
    if (pMessage == nullptr) {
        return -1;
    }
    const u32 index = mIndex.find(pMessage);
    return index == MR::NameIndex::cNoValue ? -1 : static_cast< s32 >(index);
}

const char* MessageData::findMessageName(u32 index) const {
    return mIndex.nameOf(index);
}

void MessageHolder::initSystemData() {
    mSystemMessageData = new MessageData(::cSystemMessageArc);
}

void MessageHolder::initGameData() {
    mGameMessageData = new MessageData(::cMessageArc);
    if (MR::isFileExist(::cSwitchMessageArc, true)) {
        mGameMessageData->mSwitchOverlay = new MessageData(::cSwitchMessageArc);
    }
}
