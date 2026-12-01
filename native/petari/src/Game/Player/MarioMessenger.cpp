#include "Game/Player/MarioMessenger.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/ActorSensorUtil.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/ObjUtil.hpp"

namespace {
    // The room made at the start; it doubles when full.
    const u32 cMessageRoom = 32;
};  // namespace

MarioMessenger::MarioMessenger(HitSensor* pSender) : NameObj("マリオメッセンジャー"), mSender(pSender) {
    mReceiverArray = new HitSensor*[::cMessageRoom];
    mMsgArray = new u32[::cMessageRoom];
    mArraySize = 0;
    mArrayRoom = ::cMessageRoom;

    MR::connectToScene(this, MR::MovementType_PlayerMessenger, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_None);
}

void MarioMessenger::movement() {
    for (int i = 0; i < mArraySize; i++) {
        MR::sendArbitraryMsg(mMsgArray[i], mReceiverArray[i], mSender);
    }

    mArraySize = 0;
}

void MarioMessenger::addRequest(HitSensor* pReceiver, u32 msg) {
    if (mArraySize == mArrayRoom) {
        mReceiverArray = MR::growArray(mReceiverArray, static_cast< s32 >(mArrayRoom));
        mMsgArray = MR::growArray(mMsgArray, static_cast< s32 >(mArrayRoom));
        mArrayRoom *= 2;
    }

    mReceiverArray[mArraySize] = pReceiver;
    mMsgArray[mArraySize] = msg;
    mArraySize++;
}

MarioMessenger::~MarioMessenger() {
    delete[] mReceiverArray;
    delete[] mMsgArray;
}
