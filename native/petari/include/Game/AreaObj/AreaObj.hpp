#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/Util/Array.hpp"
#include <nebula_geometry.hpp>

class AreaForm;
class AreaObjMgr;
class StageSwitchCtrl;

class AreaObj : public NameObj {
public:
    AreaObj(int, const char*);

    virtual void init(const TableIter&) override;

    virtual bool isInVolume(const Vec3f&) const;

    virtual const char* getManagerName() const {
        return mName;
    }

    void onSwitchA();
    void offSwitchA();
    bool isOnSwitchA() const;
    bool isOnSwitchB() const;
    bool isValidSwitchA() const;
    bool isValidSwitchB() const;
    void setFollowMtx(const Pos3f*);
    Pos3f* getFollowMtx() const;

    // What isInVolume answers changes only through these, setFollowMtx and the follower (AreaObjFollower): each tells
    // the area's manager (noteChange), whose finds a caller keeps by AreaFindMemo (P-152).
    void validate() {
        setValidFlag(&mIsValid, true);
    }

    void invalidate() {
        setValidFlag(&mIsValid, false);
    }

    bool isValid() const {
        return mIsValid && mIsFollowValid && mIsAwake;
    }

    void awake() {
        setValidFlag(&mIsAwake, true);
    }

    void sleep() {
        setValidFlag(&mIsAwake, false);
    }

    void setFollowValid(bool valid) {
        setValidFlag(&mIsFollowValid, valid);
    }

    // The manager's finds read this area differently from now on.
    void noteChange();

    template < typename T >
    T* getForm() const {
        return static_cast< T* >(mForm);
    }

    AreaForm* mForm;
    int mFormType;
    bool mIsValid;
    bool mIsFollowValid;
    bool mIsAwake;
    s32 mObjArg0;
    s32 mObjArg1;
    s32 mObjArg2;
    s32 mObjArg3;
    s32 mObjArg4;
    s32 mObjArg5;
    s32 mObjArg6;
    s32 mObjArg7;
    StageSwitchCtrl* mSwitchCtrl;
    AreaObjMgr* mManager;  // the manager it is entered in (AreaObjMgr::entry), or null

private:
    void setValidFlag(bool* pFlag, bool value) {
        if (*pFlag != value) {
            *pFlag = value;
            noteChange();
        }
    }
};

// A caller's last find_in, kept while it holds (P-152): the same position, bit for bit, and no area of the manager
// changed since (AreaObjMgr::mChanges).
struct AreaFindMemo {
    AreaFindMemo() : mFound(nullptr), mChanges(0), mKept(false) {
        mPos[0] = mPos[1] = mPos[2] = 0.0f;
    }

    f32 mPos[3];
    AreaObj* mFound;
    u32 mChanges;
    bool mKept;
};

class AreaObjMgr : public NameObj {
public:
    AreaObjMgr(s32 firstCapacity, const char* pName);

    void entry(AreaObj*);
    // The last area entered (after a sort, the last in order) whose volume holds the position, or null.
    AreaObj* find_in(const Vec3f&) const;
    // find_in for a caller that asks each step: the memo's area while its position and this manager's areas are as they
    // were, else find_in, kept in the memo. With the kept-steps diagnostic every kept answer is checked against find_in.
    AreaObj* find_in(const Vec3f&, AreaFindMemo* pMemo) const;

    AreaObj* getAreaObj(int index) {
        return mArray[index];
    }

    s32 getNumAreaObj() const {
        return mArray.size();
    }

    MR::Vector< MR::AssignableArray< AreaObj* > > mArray;
    s32 mFirstCapacity;  // entry grows past it
    u32 mChanges;        // raised when an area is entered, reordered or changes what its volume holds (AreaObj::noteChange)
};
