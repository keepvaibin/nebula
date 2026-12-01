#pragma once

#include "Game/NameObj/NameObj.hpp"

class WipeLayoutBase;

class WipeHolderBase : public NameObj {
public:
    // `num`: the wipes it has room for at first; the room grows with the wipes added (P-208).
    WipeHolderBase(u32 num, const char*);

    virtual void setCurrent(const char*);
    virtual void wipe(const char*, s32);
    virtual void forceClose(const char*);
    virtual void forceOpen(const char*);
    virtual bool isOpen() const;
    virtual bool isClose() const;
    virtual bool isWipeIn() const;
    virtual bool isWipeOut() const;
    virtual bool isCurrent(const char*) const;
    virtual void addWipeLayout(WipeLayoutBase*);
    virtual WipeLayoutBase* getCurrent() const {
        return mCurrentWipeLayout;
    };
    virtual void updateWipe(const char*);

    WipeLayoutBase* findWipe(const char*) const;

private:
    WipeLayoutBase* mCurrentWipeLayout;
    WipeLayoutBase** mWipeLayoutArray;
    u32 mWipeLayoutCount;
    u32 mWipeLayoutRoom;
};
