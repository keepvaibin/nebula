#pragma once

// The system settings the game reads (the host's settings).


namespace NebulaSystemSettings {
    enum SoundMode {
        SoundModeMono = 0,
        SoundModeStereo = 1,
        SoundModeSurround = 2,
    };

    SoundMode soundMode();
    bool isWidescreen();
}  // namespace NebulaSystemSettings
