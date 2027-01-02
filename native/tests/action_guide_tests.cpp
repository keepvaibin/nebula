// R4: Action Guide & Help layout rules, 4-button PauseMenu column geometry, and Switch ZZZ_* message fallback lookup.
#include "Game/Screen/ActionGuideLayout.hpp"
#include "Game/Screen/HelpLayout.hpp"
#include "Game/Screen/LayoutLanguage.hpp"
#include "Game/Screen/NebulaPauseSettingsButton.hpp"
#include "Game/System/MessageHolder.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
    int sFailures;

    void check(bool ok, const char* pWhat) {
        if (!ok) {
            std::printf("FAIL: %s\n", pWhat);
            ++sFailures;
        }
    }

    bool textEqualsAscii(const TextRuns& rRuns, const char* pExpected) {
        if (rRuns.isNone() || pExpected == nullptr) {
            return false;
        }
        const u32 expectedLen = static_cast< u32 >(std::strlen(pExpected));
        if (expectedLen == 0) {
            return rRuns.mRunNum == 0;
        }
        if (rRuns.mRunNum != 1 || rRuns.mRuns == nullptr || rRuns.mCodes == nullptr) {
            return false;
        }
        const MessageRun& rRun = rRuns.mRuns[0];
        if (rRun.mKind != MessageRunKind_Text || rRun.mCount != expectedLen) {
            return false;
        }
        for (u32 i = 0; i < expectedLen; ++i) {
            if (rRuns.mCodes[rRun.mFirst + i] != static_cast< char32_t >(static_cast< u8 >(pExpected[i]))) {
                return false;
            }
        }
        return true;
    }

    void testHelpTabs() {
        check(HelpLayout::cTabCount == 3, "HelpLayout has 3 tabs");
        check(HelpLayout::wrapTabIndex(-1) == 2, "wrapTabIndex(-1) wraps to ActionGuide");
        check(HelpLayout::wrapTabIndex(0) == 0, "wrapTabIndex(0) stays 0");
        check(HelpLayout::wrapTabIndex(3) == 0, "wrapTabIndex(3) wraps to 0");
        check(std::strcmp(HelpLayout::tabPaneName(0), "Help1P") == 0, "tab 0 pane is Help1P");
        check(std::strcmp(HelpLayout::tabPaneName(1), "Help2P") == 0, "tab 1 pane is Help2P");
        check(std::strcmp(HelpLayout::tabPaneName(2), "HelpActionGuide") == 0, "tab 2 pane is HelpActionGuide");
        for (s32 t = 0; t < HelpLayout::cTabCount; ++t) {
            const char* pKey = HelpLayout::tabTitleKey(t);
            const TextRuns runs = SwitchMessages::findFallbackWithZzz(pKey);
            check(!runs.isNone() && runs.mRunNum > 0, "Help tab title resolves via ZZZ_ fallback");
        }
    }

    void testActionGuideKeysAndPanes() {
        check(ActionGuideLayout::cEntryCount == 14, "ActionGuide has 14 entries");
        check(ActionGuideLayout::cVisibleRowCount == 10, "ActionGuide shows 10 rows");
        check(ActionGuideLayout::clampScrollOffset(-3) == 0, "clampScrollOffset clamps below 0");
        check(ActionGuideLayout::clampScrollOffset(2) == 2, "clampScrollOffset preserves valid offset");
        check(ActionGuideLayout::clampScrollOffset(4) == 4, "clampScrollOffset allows max offset 4");
        check(ActionGuideLayout::clampScrollOffset(9) == 4, "clampScrollOffset clamps above 4");

        char buf[64];
        check(std::strcmp(ActionGuideLayout::formatActionKey(buf, sizeof(buf), 0), "ZZZ_Layout_ActionGuideItem_Action_01") == 0,
              "formatActionKey clamps 0 -> 01");
        check(std::strcmp(ActionGuideLayout::formatActionKey(buf, sizeof(buf), 15), "ZZZ_Layout_ActionGuideItem_Action_14") == 0,
              "formatActionKey clamps 15 -> 14");
        check(std::strcmp(ActionGuideLayout::formatInstructionKey(buf, sizeof(buf), 9),
                          "ZZZ_Layout_ActionGuideItem_Instruction_09") == 0,
              "formatInstructionKey formats 09");

        for (s32 i = 1; i <= ActionGuideLayout::cEntryCount; ++i) {
            ActionGuideLayout::formatActionKey(buf, sizeof(buf), i);
            const TextRuns action = SwitchMessages::findFallbackWithZzz(buf);
            check(!action.isNone() && action.mRunNum > 0, "every ActionGuide Action_01..14 key has fallback text");

            ActionGuideLayout::formatInstructionKey(buf, sizeof(buf), i);
            const TextRuns instruction = SwitchMessages::findFallbackWithZzz(buf);
            check(!instruction.isNone() && instruction.mRunNum > 0, "every ActionGuide Instruction_01..14 key has fallback text");
        }

        check(std::strcmp(ActionGuideLayout::selectActionPane("UsPortuguese"), "Action") == 0, "Portuguese resolves to Action");
        check(std::strcmp(ActionGuideLayout::selectActionPane("CnSimpChinese"), "Action") == 0,
              "Simplified Chinese resolves to Action");
        check(std::strcmp(ActionGuideLayout::selectActionPane("TwTradChinese"), "Action") == 0,
              "Traditional Chinese resolves to Action");
        check(std::strcmp(ActionGuideLayout::selectActionPane("EuDutch"), "Action") == 0, "Dutch resolves to Action");
        check(std::strcmp(ActionGuideLayout::selectActionPane("JpJapanese"), "Action") == 0, "Japanese resolves to Action");
        check(std::strcmp(ActionGuideLayout::selectActionPane("UsEnglish"), "Action") == 0, "English resolves to Action");
        check(std::strcmp(ActionGuideLayout::selectActionPane(nullptr), "Action") == 0, "null resolves to Action");

        check(std::strcmp(ActionGuideLayout::selectInstructionPane("CnSimpChinese"), "Instruction") == 0,
              "Simplified Chinese resolves to Instruction");
        check(std::strcmp(ActionGuideLayout::selectInstructionPane("TwTradChinese"), "Instruction") == 0,
              "Traditional Chinese resolves to Instruction");
        check(std::strcmp(ActionGuideLayout::selectInstructionPane("JpJapanese"), "Instruction") == 0,
              "Japanese resolves to Instruction");
        check(std::strcmp(ActionGuideLayout::selectInstructionPane("UsPortuguese"), "Instruction") == 0,
              "Portuguese resolves to Instruction");
        check(std::strcmp(ActionGuideLayout::selectInstructionPane("EuDutch"), "Instruction") == 0,
              "Dutch resolves to Instruction");

        for (s32 row = 0; row < ActionGuideLayout::cVisibleRowCount - 1; ++row) {
            const f32 curr = ActionGuideLayout::rowOffsetY(row, 277.0f);
            const f32 next = ActionGuideLayout::rowOffsetY(row + 1, 277.0f);
            check((curr - next) >= 30.0f, "ActionGuide visible rows never overlap (height >= 30px)");
        }
        check(std::fabs(ActionGuideLayout::rowOffsetY(0, 277.0f) - 138.0f) < 1e-4f, "row 0 starts at top +138");
        check(std::fabs(ActionGuideLayout::rowOffsetY(9, 277.0f) + 138.0f) < 1e-4f, "row 9 ends at bottom -138");
    }

    void testPauseColumnGeometry() {
        const f32 cButtonRawHeight = 77.0f;
        const f32 cHoverGrow = 1.15f;
        const f32 cTopBandEdge = 77.0f;
        const f32 cBottomBandEdge = -123.0f;

        const auto g3Pause = NebulaPauseSettingsButton::columnGeometry(false, true);
        const auto g3Settings = NebulaPauseSettingsButton::columnGeometry(false, false);
        check(std::fabs(g3Pause.scale - 0.68f) < 1e-4f && std::fabs(g3Pause.step - 64.0f) < 1e-4f,
              "3-button mode keeps cScale=0.68 and cColumnStep=64.0");
        check(std::fabs(g3Pause.upperSteps - 1.0f) < 1e-4f && std::fabs(g3Pause.lowerSteps + 1.0f) < 1e-4f,
              "3-button PauseMenu stays at +1/-1");
        check(std::fabs(g3Settings.upperSteps) < 1e-4f && std::fabs(g3Settings.lowerSteps) < 1e-4f,
              "3-button Settings stays centered at 0");

        const auto g4Pause = NebulaPauseSettingsButton::columnGeometry(true, true);
        const auto g4Settings = NebulaPauseSettingsButton::columnGeometry(true, false);
        check(std::fabs(g4Pause.scale - 0.56f) < 1e-4f && std::fabs(g4Pause.step - 46.0f) < 1e-4f,
              "4-button mode uses cScale=0.56 and cColumnStep=46.0");
        check(std::fabs(g4Pause.upperSteps - 1.5f) < 1e-4f && std::fabs(g4Pause.lowerSteps + 1.5f) < 1e-4f,
              "4-button PauseMenu steps are +1.5/-1.5");
        check(std::fabs(g4Settings.upperSteps - 0.5f) < 1e-4f && std::fabs(g4Settings.lowerSteps + 0.5f) < 1e-4f,
              "4-button Settings/Help steps are +0.5/-0.5");

        const f32 centers[4] = {
            g4Pause.middle + g4Pause.upperSteps * g4Pause.step,
            g4Settings.middle + g4Settings.upperSteps * g4Settings.step,
            g4Settings.middle + g4Settings.lowerSteps * g4Settings.step,
            g4Pause.middle + g4Pause.lowerSteps * g4Pause.step,
        };
        const f32 halfRest = 0.5f * cButtonRawHeight * g4Pause.scale;
        const f32 halfHover = halfRest * cHoverGrow;
        check(centers[0] + halfHover < cTopBandEdge, "top button clears top PauseMenu band even hovered");
        check(centers[3] - halfHover > cBottomBandEdge, "bottom button clears bottom PauseMenu band even hovered");
        for (int i = 0; i < 3; ++i) {
            check((centers[i] - halfRest) > (centers[i + 1] + halfRest), "4-button rest bounds do not overlap");
        }
    }

    void testSwitchFallbacksAndZzzLookup() {
        const u32 n = SwitchMessages::fallbackCount();
        check(n >= 120, "Switch fallback table covers R1-R4 ZZZ_* keys");
        for (u32 i = 1; i < n; ++i) {
            check(std::strcmp(SwitchMessages::cFallbacks[i - 1].mKey, SwitchMessages::cFallbacks[i].mKey) < 0,
                  "Switch fallback table stays strictly sorted");
        }

        // Cross-check non-ZZZ BRLYT pane keys auto-resolving to ZZZ_* entries.
        check(textEqualsAscii(SwitchMessages::findFallbackWithZzz("Layout_HelpCrouch"), "Crouch"),
              "Layout_HelpCrouch auto-resolves to ZZZ_Layout_HelpCrouch");
        check(textEqualsAscii(SwitchMessages::findFallbackWithZzz("Layout_AssistNotificationTxtAm"), "Assist Mode"),
              "Layout_AssistNotificationTxtAm auto-resolves");
        check(textEqualsAscii(SwitchMessages::findFallbackWithZzz("Layout_ButtonSetting_Help"), "Help"),
              "Layout_ButtonSetting_Help auto-resolves");
        check(textEqualsAscii(SwitchMessages::findFallbackWithZzz("ZZZ_PictureBookChapter10_Page9_001"), "-The End-"),
              "PictureBook Chapter 10 ending resolves");
        check(textEqualsAscii(SwitchMessages::findFallbackWithZzz("ZZZ_Layout_Soundtrack_01"), "Overture"),
              "Soundtrack_01 resolves");
        check(textEqualsAscii(SwitchMessages::findFallbackWithZzz("ZZZ_Layout_Soundtrack_82"), "Good Night"),
              "Soundtrack_82 resolves");

        // Ensure all 82 Soundtrack keys resolve.
        char key[64];
        for (int track = 1; track <= 82; ++track) {
            std::snprintf(key, sizeof(key), "ZZZ_Layout_Soundtrack_%02d", track);
            const TextRuns runs = SwitchMessages::findFallbackWithZzz(key);
            check(!runs.isNone() && runs.mRunNum > 0, "every Soundtrack_01..82 key resolves");
        }
    }

    // Mirrors LayoutManager::removeUnnecessaryPanes + Language.cpp prefix table on real Switch layout pane lists.
    int simulateLanguagePaneFilter(const char* const* pChildren, u32 childCount, const char* pCurrentLang, bool isOwnLang,
                                   char surviving[][32], u32 maxSurviving) {
        const char* prefixes[16] = {
            "JpJapanese", "UsEnglish", "UsSpanish", "UsFrench", "EuEnglish", "EuSpanish",
            "EuFrench",   "EuGerman",  "EuItalian", "EuDutch",
        };
        u32 prefixCount = 10;
        if (!isOwnLang) {
            prefixes[prefixCount++] = pCurrentLang;
        }

        LayoutLanguage::Mark marks[16] = {};
        bool anyCurrent = false;
        for (u32 i = 0; i < childCount; ++i) {
            marks[i] = LayoutLanguage::markOf(pChildren[i], prefixes, prefixCount, pCurrentLang);
            if (marks[i] == LayoutLanguage::MARK_CURRENT) {
                anyCurrent = true;
            }
        }

        u32 out = 0;
        for (u32 i = 0; i < childCount; ++i) {
            if (LayoutLanguage::removes(marks[i], anyCurrent)) {
                continue;
            }
            if (out >= maxSurviving) {
                return -1;
            }
            if (marks[i] == LayoutLanguage::MARK_CURRENT) {
                const u32 len = static_cast< u32 >(std::strlen(pChildren[i])) - 4;
                std::snprintf(surviving[out], 32, "%.*s", static_cast< int >(len), pChildren[i]);
            } else {
                std::snprintf(surviving[out], 32, "%s", pChildren[i]);
            }
            ++out;
        }
        return static_cast< int >(out);
    }

    bool containsPane(const char (*pList)[32], int count, const char* pTarget) {
        for (int i = 0; i < count; ++i) {
            if (std::strcmp(pList[i], pTarget) == 0) {
                return true;
            }
        }
        return false;
    }

    void testSwitchLanguagePaneResolution() {
        // Real Switch romfs/LayoutData/ActionGuideItem.arc child panes under TxtAction and TxtInstruction.
        static const char* const kActionPanes[] = {
            "Action", "ActionJpJa", "ActionCnSi", "ActionAsTr", "ActionUsPo", "ActionEuDu",
        };
        static const char* const kInstructionPanes[] = {
            "Instruction", "InstructionJpJa", "InstructionCnSi", "InstructionAsTr",
        };
        // Real Switch romfs/LayoutData/PictureBook.arc child panes under pan:Text.
        static const char* const kPictureBookTextPanes[] = {
            "ShaText",     "TxtText",     "ShaTextJpJa", "TxtTextJpJa", "ShaTextKrKo",
            "TxtTextKrKo", "ShaTextCnSi", "TxtTextCnSi", "ShaTextAsTr", "TxtTextAsTr",
        };

        struct LangCase {
            const char* pName;
            bool isOwn;
        };
        static const LangCase kLangs[] = {
            {"UsEnglish", true},     {"JpJapanese", true},   {"EuDutch", true},
            {"UsPortuguese", false}, {"CnSimpChinese", false}, {"TwTradChinese", false},
        };

        for (u32 i = 0; i < sizeof(kLangs) / sizeof(kLangs[0]); ++i) {
            const LangCase& lang = kLangs[i];
            char survivingAction[16][32] = {};
            const int actionCount = simulateLanguagePaneFilter(kActionPanes, 6, lang.pName, lang.isOwn, survivingAction, 16);
            check(actionCount == 1, "ActionGuideItem TxtAction leaves exactly 1 active language pane");
            check(containsPane(survivingAction, actionCount, ActionGuideLayout::selectActionPane(lang.pName)),
                  "ActionGuideLayout::selectActionPane resolves to surviving TxtAction child after language strip");

            char survivingInstr[16][32] = {};
            const int instrCount = simulateLanguagePaneFilter(kInstructionPanes, 4, lang.pName, lang.isOwn, survivingInstr, 16);
            check(instrCount == 1, "ActionGuideItem TxtInstruction leaves exactly 1 active language pane");
            check(containsPane(survivingInstr, instrCount, ActionGuideLayout::selectInstructionPane(lang.pName)),
                  "ActionGuideLayout::selectInstructionPane resolves to surviving TxtInstruction child after language strip");

            char survivingBookText[16][32] = {};
            const int bookTextCount =
                simulateLanguagePaneFilter(kPictureBookTextPanes, 10, lang.pName, lang.isOwn, survivingBookText, 16);
            check(bookTextCount == 2, "PictureBook pan:Text leaves exactly ShaText + TxtText (2 panes)");
        }
    }
}  // namespace

int main() {
    testHelpTabs();
    testActionGuideKeysAndPanes();
    testPauseColumnGeometry();
    testSwitchFallbacksAndZzzLookup();
    testSwitchLanguagePaneResolution();
    if (sFailures != 0) {
        std::printf("FAILED: %d check(s)\n", sFailures);
        return 1;
    }
    std::printf("OK: action_guide_tests\n");
    return 0;
}
