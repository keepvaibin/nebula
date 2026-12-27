#include "Game/Camera/CameraCover.hpp"
#include "Game/Camera/CameraDirector.hpp"
#include "Game/Camera/CutHold.hpp"
#include "Game/Player/MarioHolder.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaDrawView.hpp"

namespace {
    // The steps in a row up to this one that have no picture of their own, and whether the camera's last step was a cut; no
    // fields of the class, whose layout mods read.
    int sHeldInRow;
    bool sTookBefore;
    // The steps in a row the player has had Mario, counted to one past a cutscene's end.
    int sFreeSteps;

    // No cutscene, nothing that carries Mario (a pipe, a launch star), nothing that keeps the controls from the player.
    bool isPlayerFree() {
        return MR::isExistMario() && MR::getMarioHolder()->getMarioActor() != nullptr && !MR::isDemoActive() && !MR::isPlayerInBind() && !MR::isOffPlayerControl();
    }
}  // namespace

CameraCover::CameraCover(const char* pName) : NameObj(pName), mCutStepsLeft(0), mIsCoverRequested(false), mCoverFrames(1) {
    ::sHeldInRow = 0;
    ::sTookBefore = false;
    ::sFreeSteps = 0;
    lumacore::setClass(this, lumacore::kClassId< CameraCover >);
    MR::connectToScene(this, MR::MovementType_CameraCover, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_None);
    MR::joinToNameObjGroup(this, "IgnorePauseNameObj");
}

// The last movement of the step (SceneExecutor), so a request made anywhere in the step states its cut in that step's
// list. A request while cuts are still owed starts the count again (the console dropped it, its capture already over the
// screen): the later request's steps are cuts too.
void CameraCover::movement() {
    const bool covered = mCutStepsLeft != 0 && !mIsCoverRequested;

    if (mIsCoverRequested) {
        mCutStepsLeft = mCoverFrames + 1;
    }

    if (mCutStepsLeft != 0) {
        MotionSignal::cameraCut();
        mCutStepsLeft--;
    } else if (::sHeldInRow != 0) {
        // The first picture after steps that had none: nothing blends from the view of a step nobody saw.
        MotionSignal::cameraCut();
    }

    // Its figures are placed for a view the camera takes in the next step, or the camera's view is of where its target stood
    // before this one: no picture of the step.
    const bool moved = CameraDirector::movedInStep();
    const bool took = CameraDirector::tookCutInStep();
    ::sFreeSteps = !isPlayerFree() ? 0 : ::sFreeSteps <= CutHold::cMostInRow ? ::sFreeSteps + 1 : ::sFreeSteps;
    const CutHold::Step step = {mIsCoverRequested,
                                moved,
                                took,
                                ::sTookBefore,
                                MR::getCameraDirector()->owesCut(),
                                covered,
                                ::sFreeSteps > CutHold::cMostInRow,
                                luma::draw::view::mainWatchPos() != nullptr};
    const bool holds = CutHold::holds(step, ::sHeldInRow);
    ::sHeldInRow = holds ? ::sHeldInRow + 1 : 0;
    if (moved) {
        ::sTookBefore = took;
    }
    MotionSignal::holdPicture(holds);

    mIsCoverRequested = false;
}

void CameraCover::cover(u32 frames) {
    mCoverFrames = frames;
    mIsCoverRequested = true;
}
