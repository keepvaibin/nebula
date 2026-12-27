#include "Game/Sound/SoundSystem.hpp"
#include "Game/Sound/SoundEngine.hpp"
#include "Game/Sound/SoundLoss.hpp"
#include "Game/Sound/SoundMemory.hpp"
#include <nebula_module.h>

namespace {
    // The mode last sent (none yet: the engine's own).
    u32 sOutputMode = ~0u;
    // The streams' blocks played as silence as last logged.
    u32 sLateLogged = 0;
    u32 sFailedLogged = 0;

    SoundCommand& next(u16 kind) {
        return SoundEngine::get()->ring().next(kind, nullptr);
    }

    u64 send() {
        return SoundEngine::get()->ring().send();
    }
}  // namespace

void SoundSystem::create(NebulaArena* pArena, f32 outputLevel) {
    SoundMemory::setArena(pArena);
    SoundEngine::create(pArena);
    next(SOUND_OUTPUT_LEVEL).payload< f32 >() = outputLevel;
    send();
}

void SoundSystem::start() {
    SoundEngine::get()->startClock();
}

void SoundSystem::frame() {
    SoundMemory::collect();
    // A stream's block read too late, or not read, plays as silence (P-225): each rise goes to the log, so a run shows none.
    const SoundEngine* engine = SoundEngine::get();
    const u32 late = engine->streamLateBlocks();
    const u32 failed = engine->streamFailedBlocks();
    if (late != sLateLogged || failed != sFailedLogged) {
        nebula_log("audio: stream blocks played as silence: %u read too late, %u not read (since the start)\n", late, failed);
        sLateLogged = late;
        sFailedLogged = failed;
    }
    SoundLoss::report();
}

void SoundSystem::setOutputMode(u32 mode) {
    if (mode == sOutputMode) {
        return;
    }
    next(SOUND_OUTPUT_MODE).mValue = mode;
    send();
    sOutputMode = mode;
    static const char* const cModes[] = {"mono", "stereo", "surround"};
    nebula_log("audio: the game mixes for %s\n", mode < 3 ? cModes[mode] : "surround");
}

SoundReset::SoundReset() {
    next(SOUND_RESET_INIT);
    send();
}

bool SoundReset::start(u32 ticks, bool stopClock) {
    if (!checkDone()) {
        return false;
    }
    ResetCommand reset = {};
    reset.mTime = ticks;
    reset.mStopClock = stopClock;
    next(SOUND_RESET_START).payload< ResetCommand >() = reset;
    mStartSerial = send();
    return true;
}

void SoundReset::resume() {
    next(SOUND_RESET_RESUME);
    send();
}

// Not done from the start until the audio thread has run it and finished.
bool SoundReset::checkDone() const {
    const SoundEngine* engine = SoundEngine::get();
    return engine->applied() >= mStartSerial && engine->resetDone();
}
