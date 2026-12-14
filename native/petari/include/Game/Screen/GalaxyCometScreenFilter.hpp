#pragma once

#include "Game/Screen/LayoutActor.hpp"

class GalaxyCometScreenFilter : public LayoutActor {
public:
    /// @brief Creates a new `GalaxyCometScreenFilter`.
    GalaxyCometScreenFilter();

    virtual void draw() const override;

    void setCometType(const char*);

private:
    s32 mCometId;  // MR::getCometNameIdFromString's; -1 none
};
