#pragma once

#include "Game/NameObj/NameObj.hpp"
#include <nebula_geometry.hpp>

class GravityInfo;
class PlanetGravity;

// Every registered gravity, highest priority first, and the sum of them at a point.
class PlanetGravityManager : public NameObj {
public:
    PlanetGravityManager(const char* pName);

    // Skips the gravities hosted by requester and those outside gravityType (a GravityType mask). pInfo gets the
    // highest priority gravity that applies.
    bool calcTotalGravityVector(Vec3f* pGravity, GravityInfo* pInfo, const Vec3f& rPosition, u32 gravityType, const void* pHost) const;
    void registerGravity(PlanetGravity* pGravity);
    // The registered gravities, highest priority first (the inspect service lists them).
    s32 getGravityNum() const {
        return mNumGravities;
    }
    PlanetGravity* getGravity(s32 index) const {
        return mGravities[index];
    }
#if defined(NEBULA_PLAIN_MODULE)
    // Makes every bound whose range or distance changed since it was made (P-139) again, on the game thread before a
    // pass of worker threads searches the gravities (G3.3): their searches then read the bounds only.
    void refreshStaleBounds();
#endif

private:
    // Moves the newest entry ahead of every lower priority one (the rest are in order).
    void sortGravities();
    // Swaps entry i with entry i - 1.
    void bubbleDown(int i);

    PlanetGravity** mGravities;
    s32 mMaxGravities;
    s32 mNumGravities;
};
