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
    // Player 1's remote speaker can be heard: a real remote plays it, or the player gave it a volume.
    bool isRemoteSpeakerHeard();
}  // namespace NebulaSystemSettings
