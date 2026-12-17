#pragma once

#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/SaveKept.hpp"

struct GameEventFlag;

namespace MR {
    class BitArray;
};  // namespace MR

class GameEventFlagStorage : public BinaryDataChunkBase {
public:
    GameEventFlagStorage();

    // The record: the saved flags by name (P-232: the console kept them under a 15-bit hash, so two names could be one).
    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    virtual ChunkRead deserialize(const u8*, u32) override;

    void set(const GameEventFlag*, bool);
    bool isOn(const GameEventFlag*) const;

    MR::BitArray* mFlagBitArray;
    SaveKept mKept;  // the flags this game has none of, each as the record writes one
};
