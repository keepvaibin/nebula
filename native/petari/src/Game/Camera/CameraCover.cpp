#include "Game/Camera/CameraCover.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/System/LumaCore.hpp"

CameraCover::CameraCover(const char* pName) : NameObj(pName), mCutStepsLeft(0), mIsCoverRequested(false), mCoverFrames(1) {
    lumacore::setClass(this, lumacore::kClassId< CameraCover >);
    MR::connectToScene(this, MR::MovementType_CameraCover, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_None);
    MR::joinToNameObjGroup(this, "IgnorePauseNameObj");
}

// The last movement of the step (SceneExecutor), so a request made anywhere in the step states its cut in that step's
// list. A request while cuts are still owed starts the count again (the console dropped it, its capture already over the
// screen): the later request's steps are cuts too.
void CameraCover::movement() {
    if (mIsCoverRequested) {
        mCutStepsLeft = mCoverFrames + 1;
    }

    if (mCutStepsLeft != 0) {
        MotionSignal::cameraCut();
        mCutStepsLeft--;
    }

    mIsCoverRequested = false;
}

void CameraCover::cover(u32 frames) {
    mCoverFrames = frames;
    mIsCoverRequested = true;
}
