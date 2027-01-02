// SPDX-License-Identifier: GPL-3.0-only
#include "Game/Screen/SoundtrackTable.hpp"

#include <cstdio>
#include <cstring>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            std::printf("FAIL: %s\n", pWhat);
            ++sFailures;
        }
    }
}  // namespace

int main() {
    expect(SoundtrackTable::cTrackCount == 82, "cTrackCount == 82");
    expect(SoundtrackTable::cToggleFadeFrames == 6, "cToggleFadeFrames == 6");
    expect(SoundtrackTable::cExitFadeFrames == 30, "cExitFadeFrames == 30");

    expect(SoundtrackTable::getStem(-1) == nullptr, "getStem(-1) is null");
    expect(SoundtrackTable::getStem(82) == nullptr, "getStem(82) is null");

    expect(SoundtrackTable::getStem(0) != nullptr && std::strcmp(SoundtrackTable::getStem(0), "01_SMG_CD1") == 0, "track 0 == 01_SMG_CD1");
    expect(SoundtrackTable::getStem(27) != nullptr && std::strcmp(SoundtrackTable::getStem(27), "28_SMG_CD1") == 0, "track 27 == 28_SMG_CD1");
    expect(SoundtrackTable::getStem(28) != nullptr && std::strcmp(SoundtrackTable::getStem(28), "01_SMG_CD2") == 0, "track 28 == 01_SMG_CD2");
    expect(SoundtrackTable::getStem(80) != nullptr && std::strcmp(SoundtrackTable::getStem(80), "53_SMG_CD2") == 0, "track 80 == 53_SMG_CD2");
    expect(SoundtrackTable::getStem(81) != nullptr && std::strcmp(SoundtrackTable::getStem(81), "54_SMG_CD2_02") == 0, "track 81 == 54_SMG_CD2_02");

    for (s32 i = 0; i < SoundtrackTable::cTrackCount; ++i) {
        const char* pStem = SoundtrackTable::getStem(i);
        expect(pStem != nullptr && pStem[0] != '\0', "non-empty stem");

        char expectedStem[32];
        if (i < 28) {
            std::snprintf(expectedStem, sizeof(expectedStem), "%02d_SMG_CD1", i + 1);
        } else if (i < 81) {
            std::snprintf(expectedStem, sizeof(expectedStem), "%02d_SMG_CD2", (i - 28) + 1);
        } else {
            std::snprintf(expectedStem, sizeof(expectedStem), "54_SMG_CD2_02");
        }
        expect(pStem != nullptr && std::strcmp(pStem, expectedStem) == 0, "stem matches Switch table");

        for (s32 j = i + 1; j < SoundtrackTable::cTrackCount; ++j) {
            const char* pOther = SoundtrackTable::getStem(j);
            expect(pStem != nullptr && pOther != nullptr && std::strcmp(pStem, pOther) != 0, "unique stem");
        }

        char msgKey[48];
        char expectedKey[48];
        std::snprintf(expectedKey, sizeof(expectedKey), "ZZZ_Layout_Soundtrack_%02d", i + 1);
        expect(SoundtrackTable::formatMessageKey(i, msgKey, sizeof(msgKey)), "formatMessageKey succeeds");
        expect(std::strcmp(msgKey, expectedKey) == 0, "message key matches ZZZ_Layout_Soundtrack_XX");

        char vpath[96];
        char expectedPath[96];
        std::snprintf(expectedPath, sizeof(expectedPath), "/OST/%s.ast", expectedStem);
        expect(SoundtrackTable::formatVirtualPath(i, vpath, sizeof(vpath)), "formatVirtualPath succeeds");
        expect(std::strcmp(vpath, expectedPath) == 0, "virtual path matches /OST/<stem>.ast");
    }

    char tiny[8];
    expect(!SoundtrackTable::formatMessageKey(0, tiny, sizeof(tiny)), "tiny message key buffer rejected");
    expect(!SoundtrackTable::formatVirtualPath(0, tiny, sizeof(tiny)), "tiny virtual path buffer rejected");
    expect(!SoundtrackTable::formatMessageKey(-1, tiny, sizeof(tiny)), "negative message key rejected");
    expect(!SoundtrackTable::formatVirtualPath(82, tiny, sizeof(tiny)), "out-of-range virtual path rejected");

    expect(SoundtrackTable::nextTrackIndex(0) == 1, "nextTrackIndex(0) == 1");
    expect(SoundtrackTable::nextTrackIndex(80) == 81, "nextTrackIndex(80) == 81");
    expect(SoundtrackTable::nextTrackIndex(81) == 0, "nextTrackIndex(81) wraps to 0");
    expect(SoundtrackTable::nextTrackIndex(-1) == 0, "nextTrackIndex(-1) == 0");
    expect(SoundtrackTable::nextTrackIndex(82) == 0, "nextTrackIndex(82) == 0");

    if (sFailures != 0) {
        std::printf("%d failures\n", sFailures);
        return 1;
    }
    std::printf("ost_table_tests: all checks passed\n");
    return 0;
}
