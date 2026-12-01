#pragma once

#include "Game/Sound/SoundID.hpp"

#include <NebulaGpu.h>
#include <nebula_math.h>

namespace AudStageBgmTable {
    SoundID getBgmId(const char*, s32);

    u32 getBgmState(const char*, s32);
};  // namespace AudStageBgmTable
