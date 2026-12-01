#pragma once

#include "Game/System/NebulaCalendar.hpp"
#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/SaveFileId.hpp"

class ConfigDataCreateChunk;
class ConfigDataMii;
class ConfigDataMisc;

class ConfigDataHolder {
    friend class UserFile;

public:
    ConfigDataHolder();

    void setIsCreated(bool);
    bool isCreated() const;
    void setLastLoadedMario(bool);
    bool isLastLoadedMario() const;
    void onCompleteEndingMario();
    void onCompleteEndingLuigi();
    bool isOnCompleteEndingMario();
    bool isOnCompleteEndingLuigi();
    void updateLastModified();
    NebulaCalendar::SaveTime getLastModified() const;
    void setMiiOrIconId(const void*, const u32*);
    bool getMiiId(void*) const;
    bool getIconId(u32*) const;
    void resetAllData();
    // The file's records (BinaryDataChunkHolder::makeFileBinary): their size, 0 when they do not fit.
    u32 makeFileBinary(u8*, u32);
    bool loadFromFileBinary(SaveFileId, const u8*, u32);
    // A config file of the console's chunk layout, read once to convert it.
    bool loadFromChunkBinary(SaveFileId, const u8*, u32);
    SaveFileId getFileId() const {
        return {SaveFileId::Kind_Config, mUser};
    }

private:
    BinaryDataChunkHolder* mChunkHolder;
    ConfigDataCreateChunk* mCreateChunk;
    ConfigDataMii* mMii;
    ConfigDataMisc* mMisc;
    // The user this is the config of.
    s32 mUser;
};

class ConfigDataCreateChunk : public BinaryDataChunkBase {
    friend class ConfigDataHolder;

public:
    ConfigDataCreateChunk();

    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    virtual ChunkRead deserialize(const u8*, u32) override;

private:
    bool mIsCreated;
};
