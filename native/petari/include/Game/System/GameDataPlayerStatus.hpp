#pragma once

#include "Game/System/BinaryDataChunkHolder.hpp"

// The save's lives and stocked star bits.
class GameDataPlayerStatus : public BinaryDataChunkBase {
public:
    GameDataPlayerStatus();

    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    // Ok: the chunk is read, or the defaults kept.
    virtual ChunkRead deserialize(const u8* pBuffer, u32 size) override;

    s32 getPlayerLeft() const;
    void addPlayerLeft(int num);
    // Whether the last session earned enough lives to start with them.
    bool isPlayerLeftSupply() const;
    void offPlayerLeftSupply();
    void addStockedStarPiece(int num);

    u16 mPlayerLeft;
    u32 mStockedStarPiece;
    u8 mStoryProgress;

private:
    // The lives from the previous session.
    u16 mPlayerLeftSupply;
};
