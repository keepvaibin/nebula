#pragma once

#include <nebula_types.h>

// A layout's language panes (LayoutManager::removeUnnecessaryPanes): a child whose name ends in a language's four
// characters ("..._usEn" ends "usEn") is that language's. Kept as one mark per child, as many as the pane has (P-200).
namespace LayoutLanguage {
    enum Mark : u8 {
        MARK_NONE = 0,     // not a language's pane
        MARK_OTHER = 1,    // another language's
        MARK_CURRENT = 2,  // the language the game shows
    };

    // Whether the first four characters of two names match (a name shorter than four ends the compare).
    inline bool isSameFirstFour(const char* pA, const char* pB) {
        for (u32 i = 0; i < 4; i++) {
            if (pA[i] != pB[i]) {
                return false;
            }
            if (pA[i] == '\0') {
                return true;
            }
        }
        return true;
    }

    // Whether a pane suffix matches the shown language prefix (mapping TwTradChinese's "TwTr" to Switch's "AsTr").
    inline bool matchesCurrent(const char* pSuffix, const char* pCurrent) {
        if (pCurrent == nullptr) {
            return false;
        }
        if (isSameFirstFour(pSuffix, pCurrent)) {
            return true;
        }
        return isSameFirstFour(pCurrent, "TwTr") && isSameFirstFour(pSuffix, "AsTr");
    }

    // The mark of a child named `pName`, among `prefixCount` languages' prefixes, `pCurrent` the shown one's.
    inline Mark markOf(const char* pName, const char* const* pPrefixes, u32 prefixCount, const char* pCurrent) {
        u32 length = 0;
        while (pName[length] != '\0') {
            length++;
        }
        if (length < 4) {
            return MARK_NONE;
        }
        const char* const pSuffix = pName + (length - 4);
        for (u32 i = 0; i < prefixCount; i++) {
            if (isSameFirstFour(pSuffix, pPrefixes[i])) {
                return matchesCurrent(pSuffix, pCurrent) ? MARK_CURRENT : MARK_OTHER;
            }
        }
        static const char* const cSwitchSuffixes[] = {"KrKo", "CnSi", "AsTr", "UsPo"};
        for (u32 i = 0; i < sizeof(cSwitchSuffixes) / sizeof(cSwitchSuffixes[0]); i++) {
            if (isSameFirstFour(pSuffix, cSwitchSuffixes[i])) {
                return matchesCurrent(pSuffix, pCurrent) ? MARK_CURRENT : MARK_OTHER;
            }
        }
        return MARK_NONE;
    }

    // What becomes of a child: when the pane has a pane of the shown language, that one stays (its name loses the
    // four characters) and every other child goes; otherwise the other languages' panes go and the rest stay.
    inline bool removes(Mark mark, bool anyCurrent) {
        return anyCurrent ? mark != MARK_CURRENT : mark == MARK_OTHER;
    }
}  // namespace LayoutLanguage
