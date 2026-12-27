#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/Util/Array.hpp"

class PlacementId;
class TableIter;

// A zone's switches, as many as its numbers reach: off until set.
class ZoneSwitch {
public:
    ZoneSwitch();

    bool get(int index) const;
    void set(int index, bool isOn);
    // The first switch at `from` or above that is on, or -1.
    int next(int from) const;
    // Room for the switch `index` (a placement's), so setting it later never grows the bits in a step (P-240).
    void reserve(int index);

private:
    u32* mFlags;
    u32 mWords;
};

class SwitchIdInfo {
public:
    SwitchIdInfo(s32 switchID, const TableIter& rIter);

    s32 getSwitchNo() const;

    PlacementId* mIDInfo;
    bool mIsGlobal;
    ZoneSwitch* mZoneSwitch;  // the set this switch is in, resolved when it is made (P-240)
};

class StageSwitchContainer : public NameObj {
public:
    struct ContainerSwitch {
        s32 mZoneId;
        ZoneSwitch* mSwitch;
    };

    StageSwitchContainer();

    ZoneSwitch* createAndAddZone(const SwitchIdInfo& rInfo);
    ZoneSwitch* getGlobalSwitches() const {
        return mGlobalSwitches;
    }
    ZoneSwitch* getZoneSwitch(const SwitchIdInfo& rInfo);
    ZoneSwitch* findZoneSwitchFromTable(const SwitchIdInfo& rInfo);
    // For the inspect service: the zones that have switches, and a zone's set (-1: the shared ones), or null.
    s32 getZoneNum() const;
    s32 getZoneId(s32 index) const;
    const ZoneSwitch* findZone(s32 zoneId) const;

private:
    MR::InlineVector< ContainerSwitch, 20 > mSwitches;
    ZoneSwitch* mGlobalSwitches;
};

class StageSwitchFunction {
public:
    static SwitchIdInfo* createSwitchIdInfo(const char* pSwitchName, const TableIter& rIter, bool);
    static void onSwitchBySwitchIdInfo(const SwitchIdInfo& rInfo);
    static void offSwitchBySwitchIdInfo(const SwitchIdInfo& rInfo);
    static bool isOnSwitchBySwitchIdInfo(const SwitchIdInfo& rInfo);
};

class StageSwitchCtrl {
public:
    StageSwitchCtrl(const TableIter& rIter);

    void onSwitchA();
    void offSwitchA();
    bool isOnSwitchA() const;
    bool isValidSwitchA() const;
    void onSwitchB();
    void offSwitchB();
    bool isOnSwitchB() const;
    bool isValidSwitchB() const;
    bool isOnSwitchAppear() const;
    bool isValidSwitchAppear() const;
    void onSwitchDead();
    void offSwitchDead();
    bool isValidSwitchDead() const;
    bool isOnAllSwitchAfterB(int idx) const;
    bool isOnAnyOneSwitchAfterB(int idx) const;

    SwitchIdInfo* mSwitchA;
    SwitchIdInfo* mSwitchB;
    SwitchIdInfo* mSwitchAppear;
    SwitchIdInfo* mSwitchDead;
};

namespace MR {
    StageSwitchCtrl* createStageSwitchCtrl(NameObj* pObj, const TableIter& rIter);
};  // namespace MR
