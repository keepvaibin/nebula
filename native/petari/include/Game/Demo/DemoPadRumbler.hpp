#pragma once


class PadRumbleInfo {
public:
    s32 mStartFrame;
    const char* mName;
};

class DemoPadRumbler {
public:
    DemoPadRumbler(const char*);
    // Starts each rumble whose start frame the movie passed from `from` (exclusive) to `to` (P-203): one passed over
    // by a late step still rumbles.
    void update(s32 from, s32 to);

    s32 mNumPadRumbleEntries;
    PadRumbleInfo* mPadRumbleEntries;
};
