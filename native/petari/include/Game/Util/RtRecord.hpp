#pragma once

// The record's own rules, apart from the game: how a frame's lights and drop shadows are added (fixed capacity, the rest
// counted), and how the working record is published to the one the renderer reads (a sequence number around the copy).
// Header only and free of the game's types, so the game module (GameLightSignal.cpp) and the unit tests
// (runtime/src/rt_game_bridge_tests.cpp) run the same code. The reader's side is rt_game_bridge.cpp.

#include "RtSignals.h"

#include <stddef.h>

#if !defined(__clang__) && !defined(__GNUC__)
#include <atomic>
#endif

namespace RtRecord {
    inline void copy(void* pDst, const void* pSrc, size_t size) {
        // Plain byte loop: the game module has no C library of its own to rely on here, and the sizes are small.
        unsigned char* d = static_cast< unsigned char* >(pDst);
        const unsigned char* s = static_cast< const unsigned char* >(pSrc);
        for (size_t i = 0; i < size; i++) {
            d[i] = s[i];
        }
    }

    inline uint32_t loadSequence(const NebulaRtSignals& rRecord) {
#if defined(__clang__) || defined(__GNUC__)
        return __atomic_load_n(&rRecord.sequence, __ATOMIC_RELAXED);
#else
        return std::atomic_ref< uint32_t >(const_cast< uint32_t& >(rRecord.sequence)).load(std::memory_order_relaxed);
#endif
    }

    inline void storeSequence(NebulaRtSignals& rRecord, uint32_t value, bool release) {
#if defined(__clang__) || defined(__GNUC__)
        __atomic_store_n(&rRecord.sequence, value, release ? __ATOMIC_RELEASE : __ATOMIC_RELAXED);
#else
        std::atomic_ref< uint32_t >(rRecord.sequence).store(value, release ? std::memory_order_release : std::memory_order_relaxed);
#endif
    }

    inline void fence(bool release) {
#if defined(__clang__) || defined(__GNUC__)
        __atomic_thread_fence(release ? __ATOMIC_RELEASE : __ATOMIC_ACQUIRE);
#else
        std::atomic_thread_fence(release ? std::memory_order_release : std::memory_order_acquire);
#endif
    }

    // A new frame's working record: no light, no drop shadow, nothing overflowed (the rest of the header is the caller's).
    inline void beginFrame(NebulaRtSignals& rWork) {
        rWork.light_count = 0;
        rWork.light_overflow = 0;
        rWork.drop_shadow_count = 0;
        rWork.drop_shadow_overflow = 0;
    }

    // One light; false (and counted) when the record is full.
    inline bool addLight(NebulaRtSignals& rWork, const NebulaRtLight& rLight) {
        if (rWork.light_count >= NEBULA_RT_MAX_LIGHTS) {
            rWork.light_overflow++;
            return false;
        }
        rWork.lights[rWork.light_count++] = rLight;
        return true;
    }

    inline bool addDropShadow(NebulaRtSignals& rWork, const NebulaRtDropShadow& rDrop) {
        if (rWork.drop_shadow_count >= NEBULA_RT_MAX_DROP_SHADOWS) {
            rWork.drop_shadow_overflow++;
            return false;
        }
        rWork.drop_shadows[rWork.drop_shadow_count++] = rDrop;
        return true;
    }

    // The working record becomes the published one: its header from `frame` on (not the sequence, version and size), and
    // the used part of each array, between an odd sequence and the next even one, so a reader that sees the same even
    // number before and after its copy has a whole record. One writer.
    inline void publish(NebulaRtSignals& rOut, const NebulaRtSignals& rWork) {
        const uint32_t sequence = loadSequence(rOut);
        const uint32_t frame = rOut.frame + 1u;
        storeSequence(rOut, sequence + 1u, false);
        fence(true);
        copy(&rOut.frame, &rWork.frame, offsetof(NebulaRtSignals, lights) - offsetof(NebulaRtSignals, frame));
        rOut.frame = frame;
        copy(rOut.lights, rWork.lights, sizeof(NebulaRtLight) * rWork.light_count);
        copy(rOut.drop_shadows, rWork.drop_shadows, sizeof(NebulaRtDropShadow) * rWork.drop_shadow_count);
        storeSequence(rOut, sequence + 2u, true);
    }
};  // namespace RtRecord
