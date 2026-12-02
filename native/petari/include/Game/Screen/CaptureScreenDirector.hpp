#pragma once

#include "Game/NameObj/NameObj.hpp"

class GameTexture;
struct ResTIMG;

struct TimingInfo {
    const char* mName;
    s32 mTiming;
    u32 mRequestOnly;
};

class CaptureScreenDirector : public NameObj {
public:
    /// @brief Creates a new `CaptureScreenDirector`.
    CaptureScreenDirector();

    bool isAllow(const char* pName) const;
    void captureIfAllow(const char* pName);
    void capture();
    // A view drawn into the capture's target in place of the frame's copy (the mirror, FRAME-MODEL 2.15): the capture is
    // made by the draws between the two.
    void beginTarget();
    void endTarget();
    void requestCaptureTiming(const char* pName);
    void invalidateCaptureTiming(const char* pName);
    const ResTIMG* getResTIMG() const;
    // The copy of the screen as the target it is (P-155, R4.0): a draw names it by its id, not by a texture header.
    const GameTexture& texture() const {
        return *mTexture;
    }
    const TimingInfo* getUsingTiming() const;
    const TimingInfo* getCurrentTiming() const;
    const TimingInfo* findFromName(const char* pName) const;

private:
    const char* mRequestedTiming;
    const char* mTimingType;
    GameTexture* mTexture;
    bool mIsCaptureRequested;
    // The entries mRequestedTiming and mTimingType name, found when those are set.
    const TimingInfo* mRequestedInfo;
    const TimingInfo* mTimingInfo;
};

class CaptureScreenActor : public NameObj {
public:
    /// @brief Creates a new `CaptureScreenActor`.
    /// @param drawType The draw order slot the capture is made in.
    /// @param pCameraName The camera whose picture is captured.
    CaptureScreenActor(u32 drawType, const char* pCameraName);

    /// @brief Draws the `CaptureScreenActor` to the screen.
    virtual void draw() const override;

private:
    const char* mCameraName;
};
