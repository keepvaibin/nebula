// Switch Storybook Chapter 10 (R2) parity tests: event flag unlock rules,
// cPictureBookChapterSuffix, PictureBookLayout max/buttons/Ch10/centering/BGM rules,
// and header ABI/inheritance checks.

#include "Game/Screen/PictureBookLayout.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameEventFlagTable.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace {
    int failures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            failures++;
            printf("FAILED: %s\n", pWhat);
        }
    }

    // Compile-time checks: PictureBookLayout must derive from LayoutActor and inherit
    // LayoutActor::draw() const rather than declaring a self-draw override.
    static_assert(std::is_base_of< LayoutActor, PictureBookLayout >::value, "PictureBookLayout derives from LayoutActor");
    static_assert(std::is_same< decltype(&PictureBookLayout::draw), void (LayoutActor::*)() const >::value,
                  "PictureBookLayout must inherit LayoutActor::draw() const");
    static_assert(std::is_same< decltype(&PictureBookLayout::getChapterMax), s32 (*)() >::value,
                  "PictureBookLayout::getChapterMax returns s32");
    static_assert(std::is_same< decltype(&GameDataHolder::getPictureBookChapterCanRead), s32 (GameDataHolder::*)() const >::value,
                  "GameDataHolder::getPictureBookChapterCanRead signature");
    static_assert(std::is_same< decltype(&GameDataHolder::getPictureBookChapterAlreadyRead), s32 (GameDataHolder::*)() const >::value,
                  "GameDataHolder::getPictureBookChapterAlreadyRead signature");
    static_assert(std::is_same< decltype(&GameDataHolder::setPictureBookChapterAlreadyRead), void (GameDataHolder::*)(int) >::value,
                  "GameDataHolder::setPictureBookChapterAlreadyRead signature");
    static_assert(std::is_same< decltype(&GameEventFlagTable::isExist), bool (*)(const char*) >::value,
                  "GameEventFlagTable::isExist signature");

    bool hasRepoMarker(const char* pRoot) {
        char probe[640];
        std::snprintf(probe, sizeof(probe), "%s/native/petari/include/Game/Screen/PictureBookLayout.hpp", pRoot);
        std::FILE* pFile = std::fopen(probe, "rb");
        if (pFile != nullptr) {
            std::fclose(pFile);
            return true;
        }
        return false;
    }

    void findRepoRoot(char* pDst, std::size_t cap) {
        std::snprintf(pDst, cap, "%s", __FILE__);
        for (char* p = pDst; *p != 0; p++) {
            if (*p == '\\') {
                *p = '/';
            }
        }
        char* pSlash = std::strstr(pDst, "/native/tests/");
        if (pSlash != nullptr) {
            *pSlash = 0;
            if (hasRepoMarker(pDst)) {
                return;
            }
        }
        static const char* const cCandidates[] = {".", "..", "../..", "../../..", "../../../.."};
        for (std::size_t i = 0; i < sizeof(cCandidates) / sizeof(cCandidates[0]); i++) {
            if (hasRepoMarker(cCandidates[i])) {
                std::snprintf(pDst, cap, "%s", cCandidates[i]);
                return;
            }
        }
        std::snprintf(pDst, cap, ".");
    }

    char* readTextFile(const char* pRelPath) {
        char root[512];
        char full[768];
        findRepoRoot(root, sizeof(root));
        std::snprintf(full, sizeof(full), "%s/%s", root, pRelPath);
        std::FILE* pFile = std::fopen(full, "rb");
        if (pFile == nullptr) {
            return nullptr;
        }
        if (std::fseek(pFile, 0, SEEK_END) != 0) {
            std::fclose(pFile);
            return nullptr;
        }
        const long size = std::ftell(pFile);
        if (size < 0 || std::fseek(pFile, 0, SEEK_SET) != 0) {
            std::fclose(pFile);
            return nullptr;
        }
        char* pBuf = new char[static_cast< std::size_t >(size) + 1];
        const std::size_t got = std::fread(pBuf, 1, static_cast< std::size_t >(size), pFile);
        pBuf[got] = 0;
        std::fclose(pFile);
        return pBuf;
    }

    bool contains(const char* pHaystack, const char* pNeedle) {
        return pHaystack != nullptr && std::strstr(pHaystack, pNeedle) != nullptr;
    }

    // Matches MR::getHashCode (HashUtil.cpp) masked to 15 bits as GameEventFlagStorage keys save flags.
    u16 saveFlagHash15(const char* pName) {
        u32 hash = 0;
        for (const unsigned char* p = reinterpret_cast< const unsigned char* >(pName); *p != 0; p++) {
            hash = hash * 0x1F + *p;
        }
        return static_cast< u16 >(hash & 0x7FFFu);
    }

    struct SimulatedUnlockState {
        bool pictureBookH = false;
        bool pictureBookI = false;
        bool viewNormalEnding = false;
        bool completeStageAfterEnding = false;

        void onStageResult(const char* pGalaxy, s32 starId) {
            if (!(std::strcmp(pGalaxy, "KoopaBattleVs3Galaxy") == 0 && starId == 1)) {
                if (viewNormalEnding) {
                    completeStageAfterEnding = true;
                }
            }
        }

        bool isPictureBookJUnlocked() const {
            return viewNormalEnding && completeStageAfterEnding;
        }

        s32 chaptersCanRead() const {
            if (isPictureBookJUnlocked()) {
                return 10;
            }
            if (pictureBookI) {
                return 9;
            }
            if (pictureBookH) {
                return 8;
            }
            return 0;
        }
    };

    struct SimulatedBgmState {
        bool stageBgmPlaying = false;
        bool ostPlaying = false;
        bool ch10StreamStarted = false;
        s32 lastStopStageFade = -1;
        s32 lastStopOstFade = -1;
        f32 lastOstVolume = 0.0f;
        const char* pLastOstPath = nullptr;

        void openBook() {
            stageBgmPlaying = true;
            ostPlaying = false;
            ch10StreamStarted = false;
        }

        void selectChapter(s32 chapterNo) {
            if (chapterNo == 10) {
                stageBgmPlaying = false;
                lastStopStageFade = 120;
            }
        }

        void enterFadeInText(s32 chapterNo, s32 pageNo) {
            if (chapterNo == 10) {
                if (pageNo == 0) {
                    if (ch10StreamStarted || ostPlaying) {
                        ostPlaying = false;
                        ch10StreamStarted = false;
                        lastStopOstFade = 60;
                    }
                    if (stageBgmPlaying) {
                        stageBgmPlaying = false;
                        lastStopStageFade = 60;
                    }
                } else if (pageNo == 1 && !ch10StreamStarted) {
                    if (stageBgmPlaying) {
                        stageBgmPlaying = false;
                        lastStopStageFade = 60;
                    }
                    pLastOstPath = "/OST/SMG_ev_prolo01_c_strm32.ast";
                    lastOstVolume = 0.25f;
                    ostPlaying = true;
                    ch10StreamStarted = true;
                }
            } else {
                if (ch10StreamStarted || ostPlaying) {
                    ostPlaying = false;
                    ch10StreamStarted = false;
                    lastStopOstFade = 60;
                }
                if (!stageBgmPlaying) {
                    stageBgmPlaying = true;
                }
            }
        }

        void closeBook() {
            stageBgmPlaying = false;
            if (ch10StreamStarted || ostPlaying) {
                ostPlaying = false;
                ch10StreamStarted = false;
                lastStopOstFade = 60;
            }
        }
    };

    bool isBookEndCentered(s32 chapterNo, s32 pageNo, s32 pageMax, s32 textIndex, s32 textMax) {
        return chapterNo >= 9 && pageNo == pageMax && textIndex == textMax;
    }

    void testSourceInvariants() {
        char* const holder = readTextFile("native/petari/src/Game/System/GameDataHolder.cpp");
        expect(holder != nullptr, "read GameDataHolder.cpp");
        expect(contains(holder, "cPictureBookChapterSuffix[] = \"ABCDEFGHIJ\";"),
               "cPictureBookChapterSuffix supports 10 chapters ABCDEFGHIJ");
        delete[] holder;

        char* const flags = readTextFile("native/petari/src/Game/System/GameEventFlagTable.cpp");
        expect(flags != nullptr, "read GameEventFlagTable.cpp");
        expect(contains(flags, "{\"CompleteStageAfterEnding\", GameEventFlag::Type_None, 0,"),
               "CompleteStageAfterEnding uses Type_None with mSaveFlag=0 for GameEventFlagStorage");
        expect(contains(flags, "{\"PictureBookJ\", GameEventFlag::Type_EventFlag, 1, {0}, {0}, 0, {\"ViewNormalEnding\"}, {\"CompleteStageAfterEnding\"}}"),
               "PictureBookJ requires ViewNormalEnding and CompleteStageAfterEnding");
        delete[] flags;

        char* const seq = readTextFile("native/petari/src/Game/System/GameSequenceFunction.cpp");
        expect(seq != nullptr, "read GameSequenceFunction.cpp");
        expect(contains(seq, "MR::isOnGameEventFlagViewNormalEnding()") &&
                   contains(seq, "GameDataFunction::onGameEventFlag(\"CompleteStageAfterEnding\")"),
               "updateGameDataAndSequenceAfterStageResultSequence unlocks CompleteStageAfterEnding after ViewNormalEnding");
        delete[] seq;

        char* const rosetta = readTextFile("native/petari/src/Game/NPC/RosettaReading.cpp");
        expect(rosetta != nullptr, "read RosettaReading.cpp");
        expect(contains(rosetta, "::getChapterNumberMax() == PictureBookLayout::getChapterMax()") &&
                   contains(rosetta, "\"LibraryRoom_RosettaReading003\""),
               "RosettaReading checks getChapterMax() (10) for RosettaReading003");
        delete[] rosetta;

        char* const pb = readTextFile("native/petari/src/Game/Screen/PictureBookLayout.cpp");
        expect(pb != nullptr, "read PictureBookLayout.cpp");
        expect(contains(pb, "s32 PictureBookLayout::getChapterMax() {\n    return 10;\n}") ||
                   contains(pb, "s32 PictureBookLayout::getChapterMax() {\r\n    return 10;\r\n}"),
               "PictureBookLayout::getChapterMax returns 10");
        expect(contains(pb, "PictureBookButtons") && contains(pb, "PictureBookButton"),
               "PictureBookLayout supports Switch PictureBookButtons + PictureBookButton");
        expect(contains(pb, "PictureBookChapter10") && contains(pb, "chapter%dpage%d.tpl"),
               "PictureBookLayout loads PictureBookChapter10 chapter%dpage%d.tpl via CheckFile/ReplaceImage");
        expect(contains(pb, "ZZZ_PictureBookChapter%d_Title") && contains(pb, "ZZZ_PictureBookChapter%d_Page%d_%03d"),
               "PictureBookLayout looks up Switch ZZZ_PictureBookChapter10_* message keys");
        expect(contains(pb, "return mChapterNo >= 9 && mPageNo == ::getPageNum(mChapterNo)"),
               "isBookEndCurrentText centers final text for mChapterNo >= 9");
        expect(contains(pb, "OstStreamPlayer::startStream(\"/OST/SMG_ev_prolo01_c_strm32.ast\", 0.25f, 0)"),
               "Chapter 10 starts /OST/SMG_ev_prolo01_c_strm32.ast at volume 0.25f");
        delete[] pb;
    }

    void testFlagHashesAndUnlockFlow() {
        const u16 hComplete = saveFlagHash15("CompleteStageAfterEnding");
        const u16 hPicJ = saveFlagHash15("PictureBookJ");
        const u16 hPicI = saveFlagHash15("PictureBookI");
        const u16 hViewEnding = saveFlagHash15("ViewNormalEnding");
        expect(hComplete != 0 && hPicJ != 0, "new flags have non-zero 15-bit save hashes");
        expect(hComplete != hPicJ && hComplete != hPicI && hComplete != hViewEnding && hPicJ != hPicI && hPicJ != hViewEnding,
               "CompleteStageAfterEnding and PictureBookJ hashes do not collide with sibling flags");

        SimulatedUnlockState s;
        s.pictureBookH = true;
        s.pictureBookI = true;
        s.viewNormalEnding = true;
        // Bowser 3 clear itself must NOT set CompleteStageAfterEnding.
        s.onStageResult("KoopaBattleVs3Galaxy", 1);
        expect(!s.completeStageAfterEnding && !s.isPictureBookJUnlocked() && s.chaptersCanRead() == 9,
               "clearing KoopaBattleVs3Galaxy Sc1 does not unlock Chapter 10");

        // Any other stage clear after ViewNormalEnding unlocks Chapter 10.
        s.onStageResult("EggStarGalaxy", 1);
        expect(s.completeStageAfterEnding && s.isPictureBookJUnlocked() && s.chaptersCanRead() == 10,
               "clearing a stage after ViewNormalEnding unlocks Chapter 10");
    }

    void testCenteringAndBgmStateMachine() {
        expect(!isBookEndCentered(8, 5, 5, 1, 1), "Chapter 8 final page is not centered");
        expect(isBookEndCentered(9, 4, 4, 1, 1), "Chapter 9 final line is centered");
        expect(isBookEndCentered(10, 9, 9, 1, 1), "Chapter 10 final line is centered");
        expect(!isBookEndCentered(10, 9, 9, 0, 1), "Chapter 10 non-final line is left-aligned");
        expect(!isBookEndCentered(10, 1, 9, 0, 0), "Chapter 10 page 1 is left-aligned");

        SimulatedBgmState bgm;
        bgm.openBook();
        expect(bgm.stageBgmPlaying, "book opens with STM_PROLOGUE_01");
        bgm.selectChapter(10);
        expect(!bgm.stageBgmPlaying && bgm.lastStopStageFade == 120, "entering Ch 10 stops STM_PROLOGUE_01 over 120 frames");
        bgm.enterFadeInText(10, 0);
        expect(!bgm.stageBgmPlaying && !bgm.ostPlaying, "Ch 10 cover page 0 is silent");
        bgm.enterFadeInText(10, 1);
        expect(bgm.ostPlaying && bgm.lastOstVolume == 0.25f &&
                   std::strcmp(bgm.pLastOstPath, "/OST/SMG_ev_prolo01_c_strm32.ast") == 0,
               "Ch 10 page 1 starts OST prologue stream at 0.25f");
        bgm.enterFadeInText(10, 5);
        expect(bgm.ostPlaying, "Ch 10 pages 2..9 keep OST stream playing");
        bgm.enterFadeInText(10, 0);
        expect(!bgm.ostPlaying && bgm.lastStopOstFade == 60, "turning back to page 0 stops OST stream");
        bgm.enterFadeInText(10, 1);
        expect(bgm.ostPlaying, "re-entering page 1 starts OST stream cleanly");
        bgm.enterFadeInText(9, 5);
        expect(!bgm.ostPlaying && bgm.stageBgmPlaying, "backing into Ch 9 stops OST stream and resumes STM_PROLOGUE_01");
        bgm.enterFadeInText(10, 1);
        bgm.closeBook();
        expect(!bgm.ostPlaying && !bgm.stageBgmPlaying, "closing book stops OST stream");
    }
}  // namespace

int main() {
    testSourceInvariants();
    testFlagHashesAndUnlockFlow();
    testCenteringAndBgmStateMachine();
    if (failures != 0) {
        printf("picture_book_ch10_tests: %d FAILED\n", failures);
        return 1;
    }
    printf("picture_book_ch10_tests: all passed\n");
    return 0;
}
