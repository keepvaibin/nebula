#pragma once

#include "nebula_types.h"

namespace OstStreamPlayer {
    bool startStream(const char* pVirtualPath, f32 volume, s32 fadeFrames);
    void stopStream(s32 fadeFrames);
    bool isPlaying();
    void updateFade();
}  // namespace OstStreamPlayer
