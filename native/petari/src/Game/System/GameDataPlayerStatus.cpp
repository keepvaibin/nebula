#include "Game/System/GameDataPlayerStatus.hpp"
#include "Game/System/GameRules.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/System/SaveBytes.hpp"

namespace {
    // The lives the player starts with and has again on every load (4).
    const s32 cStartingPlayerLeft = 4;
    // The most lives (99).
    const s32 cMaxPlayerLeft = 99;
};  // namespace

GameDataPlayerStatus::GameDataPlayerStatus() {
    initializeData();
}

u32 GameDataPlayerStatus::makeHeaderHashCode() const {
    return 0x27C90F;
}

u32 GameDataPlayerStatus::getSignature() const {
    return 'PLAY';
}

const char* GameDataPlayerStatus::getRecordName() const {
    return "player";
}

// The record: the story's progress, the stocked star bits and the lives, u32 each. The lives are read back as
// mPlayerLeftSupply; the lives start again on every load.
void GameDataPlayerStatus::writeRecord(SaveWriter& rWriter) const {
    rWriter.writeU32(mStoryProgress);
    rWriter.writeU32(mStockedStarPiece);
    rWriter.writeU32(mPlayerLeft);
}

ChunkRead GameDataPlayerStatus::readRecord(SaveReader& rReader) {
    const u32 storyProgress = rReader.readU32();
    mStockedStarPiece = rReader.readU32();
    const u32 playerLeft = rReader.readU32();
    // Values the fields hold: this game writes no others.
    if (playerLeft > 0xFFFF) {
        return ChunkRead::Damaged;
    }
    mStoryProgress = storyProgress;
    mPlayerLeftSupply = static_cast< u16 >(playerLeft);
    mPlayerLeft = ::cStartingPlayerLeft;
    return ChunkRead::Ok;
}

ChunkRead GameDataPlayerStatus::deserialize(const u8* pBuffer, u32 size) {
    initializeData();

    SaveReader stream(pBuffer, size);

    // The console's chunk keeps the progress in a byte.
    u8 storyProgress = 0;
    stream.read(&storyProgress, sizeof(storyProgress));
    mStoryProgress = storyProgress;
    stream.read(&mStockedStarPiece, sizeof(mStockedStarPiece));

    if (stream.getAvailable() != 0) {
        stream.read(&mPlayerLeftSupply, sizeof(mPlayerLeftSupply));
    }

    // Read only to convert the file into records: the lives as saved are its lives too, so the record made from it
    // holds them (a record's load starts the lives again).
    mPlayerLeft = mPlayerLeftSupply;

    return ChunkRead::Ok;
}

void GameDataPlayerStatus::initializeData() {
    mPlayerLeft = ::cStartingPlayerLeft;
    mPlayerLeftSupply = 4;
    mStockedStarPiece = 0;
    mStoryProgress = 0;
}

s32 GameDataPlayerStatus::getPlayerLeft() const {
    s32 playerLeft = mPlayerLeft;

    return MR::clamp(playerLeft, 0, ::cMaxPlayerLeft);
}

void GameDataPlayerStatus::addPlayerLeft(int num) {
    s32 playerLeft = mPlayerLeft + num;

    mPlayerLeft = MR::clamp(playerLeft, 0, ::cMaxPlayerLeft);
}

bool GameDataPlayerStatus::isPlayerLeftSupply() const {
    return mPlayerLeftSupply >= 10;
}

void GameDataPlayerStatus::offPlayerLeftSupply() {
    mPlayerLeftSupply = 0;
}

void GameDataPlayerStatus::addStockedStarPiece(int num) {
    s32 stockedStarPiece = mStockedStarPiece + num;

    mStockedStarPiece = MR::clamp(stockedStarPiece, 0, GameRules::maxStarBits());
}
