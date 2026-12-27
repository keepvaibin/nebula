#pragma once

// The bytes svc.state exports: the stage, the scenario and where the player stood and faced. No address, nothing about
// the computer. Checked whole before anything is read out of them. No engine call: the unit tests build it alone.

#include <stdint.h>
#include <string.h>

struct NebulaCheckpoint {
    char mStage[64];
    int32_t mScenario;
    float mPosition[3];
    float mFront[3];
};

namespace NebulaCheckpointBytes {
    const uint32_t cBytes = 160u;
    const uint32_t cVersion = 1u;
    const uint32_t cMagic = 0x5043534Eu;  // "NSCP"
    // Past this from the origin no stage has ground.
    const float cFarthest = 10000000.0f;

    // FNV-1a over all but the last four bytes, which hold it.
    inline uint32_t sum(const uint8_t* pBytes) {
        uint32_t hash = 2166136261u;
        for (uint32_t i = 0; i < cBytes - 4; i++) {
            hash = (hash ^ pBytes[i]) * 16777619u;
        }
        return hash;
    }

    inline void write(const NebulaCheckpoint& rPoint, uint8_t (&rBytes)[cBytes]) {
        memset(rBytes, 0, cBytes);
        memcpy(rBytes, &cMagic, 4);
        memcpy(rBytes + 4, &cVersion, 4);
        memcpy(rBytes + 8, &cBytes, 4);
        memcpy(rBytes + 12, &rPoint.mScenario, 4);
        for (uint32_t i = 0; i < sizeof(rPoint.mStage) - 1 && rPoint.mStage[i] != '\0'; i++) {
            rBytes[16 + i] = static_cast< uint8_t >(rPoint.mStage[i]);
        }
        memcpy(rBytes + 80, rPoint.mPosition, 12);
        memcpy(rBytes + 92, rPoint.mFront, 12);
        const uint32_t check = sum(rBytes);
        memcpy(rBytes + cBytes - 4, &check, 4);
    }

    // False: not such bytes, another version, or changed. *pOut is written only when true.
    inline bool read(const uint8_t* pBytes, uint64_t length, NebulaCheckpoint* pOut) {
        if (pBytes == nullptr || length != cBytes) {
            return false;
        }
        uint32_t magic;
        uint32_t version;
        uint32_t size;
        uint32_t check;
        memcpy(&magic, pBytes, 4);
        memcpy(&version, pBytes + 4, 4);
        memcpy(&size, pBytes + 8, 4);
        memcpy(&check, pBytes + cBytes - 4, 4);
        if (magic != cMagic || version != cVersion || size != cBytes || check != sum(pBytes)) {
            return false;
        }
        NebulaCheckpoint point = {};
        memcpy(&point.mScenario, pBytes + 12, 4);
        uint32_t length16 = 0;
        for (; length16 < 64 && pBytes[16 + length16] != 0; length16++) {
            const uint8_t c = pBytes[16 + length16];
            if (c < 0x20 || c > 0x7E || c == '/' || c == '\\') {
                return false;
            }
            point.mStage[length16] = static_cast< char >(c);
        }
        if (length16 == 0 || length16 == 64 || point.mScenario < 0 || point.mScenario > 255) {
            return false;
        }
        memcpy(point.mPosition, pBytes + 80, 12);
        memcpy(point.mFront, pBytes + 92, 12);
        float front = 0.0f;
        for (int i = 0; i < 3; i++) {
            // False for a NaN and an infinity too.
            if (!(point.mPosition[i] >= -cFarthest && point.mPosition[i] <= cFarthest) || !(point.mFront[i] >= -2.0f && point.mFront[i] <= 2.0f)) {
                return false;
            }
            front += point.mFront[i] * point.mFront[i];
        }
        if (!(front > 0.25f && front < 4.0f)) {
            return false;
        }
        *pOut = point;
        return true;
    }
}  // namespace NebulaCheckpointBytes
