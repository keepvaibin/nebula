#pragma once

#include "Game/NameObj/NameObj.hpp"

class HitSensor;

class MarioMessenger : NameObj {
public:
    MarioMessenger(HitSensor* pSender);

    virtual ~MarioMessenger();
    virtual void movement();

    void addRequest(HitSensor* pReceiver, u32 msg);

private:
    HitSensor* mSender;
    // The step's requests, sent in order at the messenger's movement; a full queue grows (P-192: a 33rd was dropped).
    HitSensor** mReceiverArray;
    u32* mMsgArray;
    u32 mArraySize;
    u32 mArrayRoom;
};
