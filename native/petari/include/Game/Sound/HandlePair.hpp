#pragma once

// A handle and the sound it names hold each other, and detach as a pair (P-227): a sound that takes a handle over releases the
// handle's old sound first, so that sound's release at its end neither clears the handle the new sound holds nor writes a handle
// freed before it. `HandleOf` is the sound's handle member, `SoundOf` the handle's sound member (AudMe and AudMeHandle, SpkSound
// and SpkSoundHandle).
namespace HandlePair {
    // The sound lets its handle go: neither names the other.
    template < typename Sound, typename Handle >
    void release(Sound* pSound, Handle* Sound::*HandleOf, Sound* Handle::*SoundOf) {
        if (Handle* const pHandle = pSound->*HandleOf) {
            pHandle->*SoundOf = nullptr;
            pSound->*HandleOf = nullptr;
        }
    }

    // The sound takes the handle: its own old handle and the handle's old sound are let go first.
    template < typename Sound, typename Handle >
    void attach(Sound* pSound, Handle* pHandle, Handle* Sound::*HandleOf, Sound* Handle::*SoundOf) {
        release(pSound, HandleOf, SoundOf);
        if (Sound* const pOld = pHandle->*SoundOf) {
            release(pOld, HandleOf, SoundOf);
        }
        pSound->*HandleOf = pHandle;
        pHandle->*SoundOf = pSound;
    }
}  // namespace HandlePair
