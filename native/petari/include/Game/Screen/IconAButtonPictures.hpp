#pragma once

#include <nebula_types.h>

// The IconAButton layout's two pictures of the A button, found by the names its texture list gives them (P-210):
// 0 for the 48-texel picture, 1 for the 40-texel one, -1 for any other texture (NebulaIcons draws its own A in their
// place). Names compare without case, as the archive's do.
inline constexpr const char* cAButtonPictureNames[2] = {"MyIconAButton00.tpl", "MyIconAButton01.tpl"};

inline s32 aButtonPictureOf(const char* pName) {
    if (pName == nullptr) {
        return -1;
    }
    for (s32 k = 0; k < 2; k++) {
        const char* pA = pName;
        const char* pB = cAButtonPictureNames[k];
        for (;; pA++, pB++) {
            const char a = (*pA >= 'A' && *pA <= 'Z') ? static_cast< char >(*pA - 'A' + 'a') : *pA;
            const char b = (*pB >= 'A' && *pB <= 'Z') ? static_cast< char >(*pB - 'A' + 'a') : *pB;
            if (a != b) {
                break;
            }
            if (a == '\0') {
                return k;
            }
        }
    }
    return -1;
}
