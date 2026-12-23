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
    // The published record is read while it is written (the sequence tells the reader to throw that copy away), so both
    // sides move it in relaxed atomic 32-bit words: no data race in the language's terms, and plain moves in the machine
    // code. Every part moved is 4-byte aligned and a whole number of words (RtSignals.h's static_asserts); the words
    // alias the record's floats. A loop of its own: the game module has no C library to rely on here.
#if defined(__clang__) || defined(__GNUC__)
    typedef uint32_t __attribute__((__may_alias__)) Word;
#else
    typedef uint32_t Word;
#endif

    inline void storeWord(Word* pDst, uint32_t value) {
#if defined(__clang__) || defined(__GNUC__)
        __atomic_store_n(pDst, value, __ATOMIC_RELAXED);
#else
        std::atomic_ref< uint32_t >(*pDst).store(value, std::memory_order_relaxed);
#endif
    }

    inline uint32_t loadWord(const Word* pSrc) {
#if defined(__clang__) || defined(__GNUC__)
        return __atomic_load_n(pSrc, __ATOMIC_RELAXED);
#else
        return std::atomic_ref< uint32_t >(const_cast< Word& >(*pSrc)).load(std::memory_order_relaxed);
#endif
    }

    // The writer's side: a private record into the published one.
    inline void storeWords(void* pDst, const void* pSrc, size_t size) {
        Word* d = static_cast< Word* >(pDst);
        const Word* s = static_cast< const Word* >(pSrc);
        for (size_t i = 0; i < size / sizeof(Word); i++) {
            storeWord(&d[i], s[i]);
        }
    }

    // The reader's side: the published record into a private one.
    inline void loadWords(void* pDst, const void* pSrc, size_t size) {
        Word* d = static_cast< Word* >(pDst);
        const Word* s = static_cast< const Word* >(pSrc);
        for (size_t i = 0; i < size / sizeof(Word); i++) {
            d[i] = loadWord(&s[i]);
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
        rWork.dark_part_count = 0;
        rWork.dark_part_overflow = 0;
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

    inline bool addDarkPart(NebulaRtSignals& rWork, const NebulaRtDarkPart& rPart) {
        if (rWork.dark_part_count >= NEBULA_RT_MAX_DARK_PARTS) {
            rWork.dark_part_overflow++;
            return false;
        }
        rWork.dark_parts[rWork.dark_part_count++] = rPart;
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
        storeWords(&rOut.frame, &rWork.frame, offsetof(NebulaRtSignals, lights) - offsetof(NebulaRtSignals, frame));
        storeWord(&rOut.frame, frame);
        storeWords(rOut.lights, rWork.lights, sizeof(NebulaRtLight) * rWork.light_count);
        storeWords(rOut.drop_shadows, rWork.drop_shadows, sizeof(NebulaRtDropShadow) * rWork.drop_shadow_count);
        storeWords(rOut.dark_parts, rWork.dark_parts, sizeof(NebulaRtDarkPart) * rWork.dark_part_count);
        storeSequence(rOut, sequence + 2u, true);
    }
};  // namespace RtRecord
