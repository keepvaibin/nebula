#pragma once

#include "nebula_types.h"

namespace SoundtrackTable {
    static constexpr s32 cTrackCount = 82;
    static constexpr s32 cToggleFadeFrames = 6;
    static constexpr s32 cExitFadeFrames = 30;

    const char* getStem(s32 index);
    bool formatMessageKey(s32 index, char* pOut, u32 capacity);
    bool formatVirtualPath(s32 index, char* pOut, u32 capacity);
    s32 nextTrackIndex(s32 index);
}  // namespace SoundtrackTable
