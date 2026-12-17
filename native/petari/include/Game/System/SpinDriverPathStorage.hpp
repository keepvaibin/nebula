#pragma once

#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/SaveKept.hpp"
#include "Game/Util/Array.hpp"

class GalaxyStatusAccessor;

// How far one spin driver's path has been drawn (0 to 1; -1 unused).
class SpinDriverPathStorageOne {
public:
    SpinDriverPathStorageOne();

    void reset();
    f32 registerToUse(int zoneId, int spinDriverId);
    void updateValue(f32 drawRange);
    // An old chunk's entry; its size.
    s32 deserialize(const u8* pData, int zoneId);

    f32 getDrawRange() const {
        return mDrawRange;
    }

    f32 getDrawRangeScale() const {
        return (1.0f / 256.0f);
    }

    s32 mZoneId;
    s32 mSpinDriverId;
    f32 mDrawRange;
};

class SpinDriverPathStorageScenario {
public:
    SpinDriverPathStorageScenario();

    void resetAllData();
    s32 setup(int zoneId, int spinDriverId, f32* pDrawRange);
    void updateValue(int spinDriverIndex, f32 drawRange);
    // The paths the save keeps: those drawn some way.
    s32 countSaved() const;
    // An old chunk's scenario block read: its size, or 0 when the block does not hold together.
    s32 deserialize(const u8* pData, u32 dataSize);
    s32 calcMaxZoneId() const;

    MR::Vector< MR::AssignableArray< SpinDriverPathStorageOne > > mOneStorage;
};

class SpinDriverPathStorageGalaxy {
public:
    SpinDriverPathStorageGalaxy(const GalaxyStatusAccessor& rAccessor);

    void resetAllData();
    void updateValue(int scenarioNo, int spinDriverIndex, f32 drawRange);
    // The scenarios with paths the save keeps.
    s32 countSavedScenarios() const;
    // An old chunk's galaxy block read; false when a scenario's block in it does not hold together.
    bool deserialize(const u8* pData, u32 maxBufferSize);

    // Scenario scenarioNo's storage, or nullptr for a number the galaxy's table doesn't have.
    SpinDriverPathStorageScenario* getScenarioStorage(int scenarioNo) {
        return scenarioNo >= 1 && scenarioNo <= mNumScenarios ? &mScenarioStorage[scenarioNo - 1] : nullptr;
    }

    SpinDriverPathStorageScenario* mScenarioStorage;
    s32 mNumScenarios;
    const char* mGalaxyName;
    SaveKept mKept;  // the file's scenarios this galaxy does not have now, each as the record writes one
};

class SpinDriverPathStorage : public BinaryDataChunkBase {
public:
    SpinDriverPathStorage();

    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    virtual ChunkRead deserialize(const u8* pData, u32 maxBufferSize) override;

    s32 setup(const char* pGalaxyName, int scenarioNo, int zoneId, int spinDriverId, f32* pDrawRange);
    void updateValue(const char* pGalaxyName, int scenarioNo, int spinDriverIndex, f32 drawRange);
    SpinDriverPathStorageGalaxy* findFromGalaxy(const char* pGalaxyName);
    SpinDriverPathStorageGalaxy* findFromHashCode(u16 galaxyNameHash);

    MR::Vector< MR::AssignableArray< SpinDriverPathStorageGalaxy* > > mGalaxyStorage;
    SaveKept mKept;  // the galaxies this game does not have, each as the record writes one
};
