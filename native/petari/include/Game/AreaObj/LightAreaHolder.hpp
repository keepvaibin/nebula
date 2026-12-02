#pragma once

#include "Game/AreaObj/AreaObj.hpp"

class ZoneLightID;

class LightAreaHolder : public AreaObjMgr {
public:
    LightAreaHolder(s32 firstCapacity, const char* pName);

    virtual void initAfterPlacement() override;

    // pMemo: the caller's last find, kept while it holds (AreaObjMgr::find_in); null finds again.
    bool tryFindLightID(const Vec3f& rArea, ZoneLightID* pLightID, AreaFindMemo* pMemo = nullptr) const;
    void sort();
};
