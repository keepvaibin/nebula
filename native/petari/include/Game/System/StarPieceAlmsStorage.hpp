#pragma once

#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/SaveKept.hpp"

class StarPieceAlmsStorage : public BinaryDataChunkBase {
public:
    StarPieceAlmsStorage();

    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    virtual ChunkRead deserialize(const u8*, u32) override;

    s32 getValue(int) const;
    s32 getMaxValue(int) const;
    void addValue(int, int);

private:
    u16* mValueArray;
    // The slots the array was made with; an index outside them reads 0 and adds nothing.
    s32 mValueNum;
    SaveKept mKept;  // the file's slots past those (a removed mod's), four bytes each
};
