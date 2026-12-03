#pragma once

// A lock over state that only the game thread uses, except while a pass shares it with the workers (G3.6 part 2c-3: the
// frame list's category runs recorded on the workers): taken then, and at every other time not taken at all (one load).
// A spin, as each holding is short. share() is the game thread's, outside the pass. Plain fields under the compiler's
// atomic operations (the game's headers hold no std::atomic: the Luma type table reads every type they name).
class SharedSpin {
public:
    void share(bool shared) {
        __atomic_store_n(&mShared, shared, __ATOMIC_RELEASE);
    }

    // Holds the lock for its scope while the state is shared.
    class Held {
    public:
        explicit Held(SharedSpin& rSpin) : mpSpin(__atomic_load_n(&rSpin.mShared, __ATOMIC_ACQUIRE) ? &rSpin : nullptr) {
            if (mpSpin != nullptr) {
                mpSpin->lock();
            }
        }

        ~Held() {
            if (mpSpin != nullptr) {
                __atomic_store_n(&mpSpin->mLocked, false, __ATOMIC_RELEASE);
            }
        }

        Held(const Held&) = delete;
        Held& operator=(const Held&) = delete;

    private:
        SharedSpin* mpSpin;
    };

private:
    void lock() {
        while (__atomic_exchange_n(&mLocked, true, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&mLocked, __ATOMIC_RELAXED)) {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
                __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
                __asm__ __volatile__("yield");
#endif
            }
        }
    }

    bool mShared = false;
    bool mLocked = false;
};
