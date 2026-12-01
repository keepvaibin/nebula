#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/Render/TypedDraw.hpp"

class OceanBowl;

class OceanBowlBloomDrawer : public NameObj {
public:
    OceanBowlBloomDrawer(OceanBowl* pHost);

    virtual void init(const TableIter& rIter) override;
    virtual void draw() const override;

    OceanBowl* mHost;
    // The grid's bloom strips (R4.2), handed again when the waves move them.
    mutable SiteStateMesh< VertexPCT2 > mStrips;
};