#pragma once

#include <nebula_types.h>

// Hold-A cutscene and dialogue skip state machine (ported from GalaxyQuest's cutscene_skip.cpp).
//
// Holding A during any skippable context (movie, galaxy opening camera, galaxy fly-in, any in-engine demo, or any NPC
// dialogue) fills progress over cDefaultHoldNs (1.0 s). When full:
// - Movies, opening camera tours, and galaxy fly-ins set a one-shot pending skip that their own skip paths consume via
//   takePending().
// - In-engine demos and NPC dialogues request fast-forward (the caller runs extra game steps unseen and muted until the
//   cutscene or dialogue ends, or until a Yes/No choice, save prompt, or scene change interrupts it).
//
// A hold that began before the cutscene/dialogue does not count (mNeedRelease). After a skip, A is masked until
// released so the held button never reaches the game as a jump; a follow-up demo or dialogue that starts within 1 s
// while A is still continuously held resumes skipping immediately.
class NebulaCutsceneSkipHold {
public:
    enum Kind {
        Kind_None = 0,
        Kind_Movie = 1,
        Kind_Opening = 2,
        Kind_Starter = 3,
        Kind_Demo = 4,
        Kind_Talk = 5,
    };

    enum Action {
        Action_None = 0,
        Action_PendingReady = 1,   // movie / opening / starter skip armed for takePending()
        Action_StartForward = 2,   // demo / dialogue fast-forward should start now
    };

    static constexpr s64 cDefaultHoldNs = 1000000000ll;   // 1.0 s hold to skip
    static constexpr s64 cChainWindowNs = 1000000000ll;   // 1.0 s window for chained cutscenes while A stays held
    static constexpr s64 cPendingTimeoutNs = 1000000000ll;
    static constexpr s64 cBlockWindowNs = 100000000ll;    // 0.1 s hold block while a Yes/No choice is active
    static constexpr f32 cRingShowThreshold = 0.15f;      // brief grace period so normal A taps never flash the ring

    static bool isFastForwardKind(Kind kind) {
        return kind == Kind_Demo || kind == Kind_Talk;
    }

    void reset() {
        mKind = Kind_None;
        mHoldStartNs = 0;
        mNeedRelease = false;
        mMaskA = false;
        mPending = Kind_None;
        mPendingAtNs = 0;
        mBlockedAtNs = 0;
        mForwardEndAtNs = 0;
        mInjectPhase = 2;
        mProgress = 0.0f;
    }

    void setHoldNs(s64 holdNs) {
        mHoldNs = holdNs;
    }

    // Called once per game step when the scene is running and not held by a prompt/menu.
    Action update(Kind kind, bool realAHeld, bool isFastForwarding, s64 nowNs) {
        if (isFastForwarding) {
            mProgress = 0.0f;
            mHoldStartNs = 0;
            return Action_None;
        }

        // Chained part of the scene just skipped while A is still continuously held (masked since the skip).
        if (isFastForwardKind(kind) && realAHeld && mMaskA && mForwardEndAtNs != 0 &&
            nowNs - mForwardEndAtNs < cChainWindowNs) {
            mKind = kind;
            mForwardEndAtNs = 0;
            mNeedRelease = true;
            mMaskA = true;
            mInjectPhase = 2;
            mProgress = 0.0f;
            mHoldStartNs = 0;
            return Action_StartForward;
        }

        if (kind != mKind) {
            mKind = kind;
            mHoldStartNs = 0;
            mNeedRelease = realAHeld;  // a hold from before the cutscene does not count
        }

        if (mPending != Kind_None && nowNs - mPendingAtNs > cPendingTimeoutNs) {
            mPending = Kind_None;  // the game never took it (not skippable just then)
        }

        if (!realAHeld) {
            mNeedRelease = false;
        }

        const bool blocked = mBlockedAtNs != 0 && (nowNs - mBlockedAtNs < cBlockWindowNs);
        if (kind == Kind_None || mHoldNs <= 0 || !realAHeld || mNeedRelease || blocked) {
            mHoldStartNs = 0;
            mProgress = 0.0f;
            return Action_None;
        }

        if (mHoldStartNs == 0) {
            mHoldStartNs = nowNs;
        }

        const f32 p = static_cast< f32 >(nowNs - mHoldStartNs) / static_cast< f32 >(mHoldNs);
        mProgress = p < 1.0f ? p : 1.0f;
        if (p < 1.0f) {
            return Action_None;
        }

        mHoldStartNs = 0;
        mNeedRelease = true;
        mProgress = 0.0f;
        mMaskA = true;
        if (isFastForwardKind(kind)) {
            mInjectPhase = 2;  // released first so the next step presses A anew
            return Action_StartForward;
        }

        mPending = kind;
        mPendingAtNs = nowNs;
        return Action_PendingReady;
    }

    // Called when a fast-forward ends. `completedNaturally` is true only when the cutscene/dialogue ended on its own
    // (allowing a follow-up scene within cChainWindowNs to keep skipping while A remains held).
    void onFastForwardEnded(s64 nowNs, bool completedNaturally) {
        mProgress = 0.0f;
        mHoldStartNs = 0;
        mNeedRelease = true;
        mForwardEndAtNs = completedNaturally ? nowNs : 0;
    }

    // Consumes a pending one-shot skip (movie, opening camera, or galaxy fly-in).
    bool takePending(Kind kind) {
        if (mPending != kind) {
            return false;
        }
        mPending = Kind_None;
        return true;
    }

    // Called when a Yes/No choice is active on screen: blocks Hold-A while the choice is up.
    void blockForChoice(s64 nowNs) {
        mBlockedAtNs = nowNs;
        mHoldStartNs = 0;
        mProgress = 0.0f;
        mForwardEndAtNs = 0;
    }

    // Filters PLAYER_1's A button as read by PlayerInputReader:
    // - During a fast-forward: cycles held, held, released (phases 0, 1, 2) so both edge-triggered prompts and
    //   TalkStateEvent advance.
    // - After a skip while A is still held: masks A as released until the player lets go.
    bool filterButtonA(bool realAHeld, bool isFastForwarding) {
        if (isFastForwarding) {
            mInjectPhase = (mInjectPhase + 1u) % 3u;
            return mInjectPhase != 2u;
        }
        if (mMaskA) {
            if (realAHeld) {
                return false;
            }
            mMaskA = false;
        }
        return realAHeld;
    }

    // Visual hold progress in [0, 1], with 0 during the brief initial tap grace window.
    f32 visibleProgress() const {
        if (mProgress <= cRingShowThreshold) {
            return 0.0f;
        }
        const f32 scaled = (mProgress - cRingShowThreshold) / (1.0f - cRingShowThreshold);
        return scaled > 1.0f ? 1.0f : scaled;
    }

    f32 rawProgress() const { return mProgress; }
    bool isMaskingA() const { return mMaskA; }
    Kind pending() const { return mPending; }

private:
    s64 mHoldNs = cDefaultHoldNs;
    Kind mKind = Kind_None;
    s64 mHoldStartNs = 0;
    bool mNeedRelease = false;
    bool mMaskA = false;
    Kind mPending = Kind_None;
    s64 mPendingAtNs = 0;
    s64 mBlockedAtNs = 0;
    s64 mForwardEndAtNs = 0;
    u32 mInjectPhase = 2;
    f32 mProgress = 0.0f;
};
