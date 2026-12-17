#pragma once

#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/SaveKept.hpp"

struct GameEventValue {
    const char* mName;
    u16 mDefaultValue;
};

class GameEventValueChecker : public BinaryDataChunkBase {
public:
    GameEventValueChecker();
    ~GameEventValueChecker();
    GameEventValueChecker(const GameEventValueChecker&) = delete;
    GameEventValueChecker& operator=(const GameEventValueChecker&) = delete;

    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    virtual ChunkRead deserialize(const u8*, u32) override;

    // An old chunk's entry: the name's hash (low 16 bits), then the value, each a u16.
    static const u32 cEntrySize = 4;

    u32 getValue(const char*) const;
    void setValue(const char*, u16);

    s32 findIndex(const char*) const;
    s32 findIndexFromHashCode(u16) const;

    u16* mValues;
    s32 mNumValues;
    SaveKept mKept;  // the values this game has none of (a later version's), each as the record writes one
};
