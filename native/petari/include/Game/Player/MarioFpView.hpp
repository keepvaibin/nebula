#pragma once

#include "Game/Player/MarioState.hpp"

class MarioActor;

class MarioFpView : public MarioState {
public:
    MarioFpView(MarioActor*);

    virtual bool start();
    virtual bool update();
    virtual bool close();

    void forceClose();

    u16 mDelay;
    bool mIsActive;
};
