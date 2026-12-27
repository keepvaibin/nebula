#include "Game/Util/ScreenUtil.hpp"
#include "Game/System/GameFrame.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/MotionSignal.hpp"
#include <NebulaGpu.h>
#include <nebula_math.h>

namespace {
    // The frame cleared to opaque black and the far depth, with the view and pixel state its first draws start from.
    void clearFrame() {
        const f32 frameWidth = MR::getScreenWidth();
        const f32 frameHeight = NebulaFrameClock::cScreenLines;
        Mtx44 proj;
        NebulaMtxOrtho(proj, 0.0f, frameHeight, 0.0f, frameWidth, 0.0f, 1.0f);
        Frame::View view = Frame::View::whole();
        view.orthographic(proj);
        Frame::useView(view);
        Frame::clearFrame(0x000000FFu, NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH);
    }
}  // namespace

namespace GameFrame {
    void begin() {
        Frame::begin();
        clearFrame();
    }

    void end() {
        // A camera cut's steps have no picture of their own (Game/Camera/CutHold.hpp): a list that shows none leaves the
        // picture before it on the screen (RenderCore::render_frame_on_thread).
        if (!MotionSignal::takeHeldPicture()) {
            Frame::show();
        }
        Frame::end();
    }

}  // namespace GameFrame
