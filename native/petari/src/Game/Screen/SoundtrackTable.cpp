#include "Game/Screen/SoundtrackTable.hpp"
#ifdef NEBULA_GAME_MODULE
#include <nebula_format.h>
#else
#include <cstdio>
#endif

namespace {
    const char* const sTrackStems[SoundtrackTable::cTrackCount] = {
        "01_SMG_CD1",
        "02_SMG_CD1",
        "03_SMG_CD1",
        "04_SMG_CD1",
        "05_SMG_CD1",
        "06_SMG_CD1",
        "07_SMG_CD1",
        "08_SMG_CD1",
        "09_SMG_CD1",
        "10_SMG_CD1",
        "11_SMG_CD1",
        "12_SMG_CD1",
        "13_SMG_CD1",
        "14_SMG_CD1",
        "15_SMG_CD1",
        "16_SMG_CD1",
        "17_SMG_CD1",
        "18_SMG_CD1",
        "19_SMG_CD1",
        "20_SMG_CD1",
        "21_SMG_CD1",
        "22_SMG_CD1",
        "23_SMG_CD1",
        "24_SMG_CD1",
        "25_SMG_CD1",
        "26_SMG_CD1",
        "27_SMG_CD1",
        "28_SMG_CD1",
        "01_SMG_CD2",
        "02_SMG_CD2",
        "03_SMG_CD2",
        "04_SMG_CD2",
        "05_SMG_CD2",
        "06_SMG_CD2",
        "07_SMG_CD2",
        "08_SMG_CD2",
        "09_SMG_CD2",
        "10_SMG_CD2",
        "11_SMG_CD2",
        "12_SMG_CD2",
        "13_SMG_CD2",
        "14_SMG_CD2",
        "15_SMG_CD2",
        "16_SMG_CD2",
        "17_SMG_CD2",
        "18_SMG_CD2",
        "19_SMG_CD2",
        "20_SMG_CD2",
        "21_SMG_CD2",
        "22_SMG_CD2",
        "23_SMG_CD2",
        "24_SMG_CD2",
        "25_SMG_CD2",
        "26_SMG_CD2",
        "27_SMG_CD2",
        "28_SMG_CD2",
        "29_SMG_CD2",
        "30_SMG_CD2",
        "31_SMG_CD2",
        "32_SMG_CD2",
        "33_SMG_CD2",
        "34_SMG_CD2",
        "35_SMG_CD2",
        "36_SMG_CD2",
        "37_SMG_CD2",
        "38_SMG_CD2",
        "39_SMG_CD2",
        "40_SMG_CD2",
        "41_SMG_CD2",
        "42_SMG_CD2",
        "43_SMG_CD2",
        "44_SMG_CD2",
        "45_SMG_CD2",
        "46_SMG_CD2",
        "47_SMG_CD2",
        "48_SMG_CD2",
        "49_SMG_CD2",
        "50_SMG_CD2",
        "51_SMG_CD2",
        "52_SMG_CD2",
        "53_SMG_CD2",
        "54_SMG_CD2_02",
    };
}  // namespace

namespace SoundtrackTable {
    const char* getStem(s32 index) {
        if (index < 0 || index >= cTrackCount) {
            return nullptr;
        }
        return sTrackStems[index];
    }

    bool formatMessageKey(s32 index, char* pOut, u32 capacity) {
        if (pOut == nullptr || capacity == 0 || index < 0 || index >= cTrackCount) {
            return false;
        }
#ifdef NEBULA_GAME_MODULE
        const s32 written = nebula_snprintf(pOut, capacity, "ZZZ_Layout_Soundtrack_%02d", index + 1);
#else
        const s32 written = std::snprintf(pOut, capacity, "ZZZ_Layout_Soundtrack_%02d", index + 1);
#endif
        return written > 0 && static_cast< u32 >(written) < capacity;
    }

    bool formatVirtualPath(s32 index, char* pOut, u32 capacity) {
        const char* pStem = getStem(index);
        if (pStem == nullptr || pOut == nullptr || capacity == 0) {
            return false;
        }
#ifdef NEBULA_GAME_MODULE
        const s32 written = nebula_snprintf(pOut, capacity, "/OST/%s.ast", pStem);
#else
        const s32 written = std::snprintf(pOut, capacity, "/OST/%s.ast", pStem);
#endif
        return written > 0 && static_cast< u32 >(written) < capacity;
    }

    s32 nextTrackIndex(s32 index) {
        if (index < 0 || index >= cTrackCount) {
            return 0;
        }
        return (index + 1) % cTrackCount;
    }
}  // namespace SoundtrackTable
