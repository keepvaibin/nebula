#pragma once

// The settings menu's colours (0xRRGGBBAA), and what each kind of text is drawn over. Every text keeps a contrast of at
// least 4.5 to 1 with the darkest of its backgrounds (WCAG 2.2, 1.4.3, level AA); a mark that is no text, 3 to 1 (1.4.11).
// The Accessibility page's HIGH CONTRAST draws the texts and marks with cHighInks instead: every text at least 7 to 1
// (1.4.6, level AAA), every mark at least 4.5 to 1; the surfaces stay. native/tests/settings_layout_tests.cpp works out
// both.

#include <nebula_types.h>

namespace NebulaSettingsPalette {
    const u32 cText = 0x3F4768FF;
    const u32 cSubText = 0x4A5274FF;
    const u32 cAccent = 0x1A4FA8FF;
    const u32 cDisabled = 0x545C7CFF;  // a value that only shows something, a word that does nothing now
    const u32 cWarning = 0xA8281AFF;
    const u32 cButtonText = 0x3C3C3CFF;
    const u32 cButtonOffText = 0x4A5062FF;
    const f32 cOffPlate = 0.35f;  // how much of its art an unavailable button keeps
    const u32 cChanged = 0xB4530AFF;  // a row's mark: changed, not applied
    const u32 cHighlightRing = 0x2474CFFF;  // round what is chosen
    const u32 cHighlightFill = 0xFFFFFFFF;
    const u32 cFrameFill = 0xFFFFFFB4;   // a row's frame, over the window
    const u32 cFrameFixed = 0xFFFFFF5A;  // a row that only shows something
    const u32 cRowButtonFill = 0xE4F6FFFF;
    const u32 cRowButtonLit = 0xFFFFFFFF;
    const u32 cRowButtonOff = 0xEEF1F6FF;
    const u32 cThumb = 0x3F73C4FF;  // the scroll bar's, on its track and on the window
    const u32 cThumbLit = 0x1A4FA8FF;

    // The inks a text or a mark is drawn with: the menu reads them through one set (NebulaSettingsMenu.cpp ink()).
    struct Inks {
        u32 mText, mSubText, mAccent, mDisabled, mWarning, mButtonText, mButtonOffText, mChanged, mHighlightRing, mThumb,
            mThumbLit;
    };
    constexpr Inks cStandardInks = {cText,       cSubText,       cAccent,  cDisabled,      cWarning, cButtonText,
                                    cButtonOffText, cChanged,     cHighlightRing, cThumb,  cThumbLit};
    constexpr Inks cHighInks = {
        0x1C2238FF,  // text
        0x262C46FF,  // a line under the list, a hint
        0x0C2E6CFF,  // a heading, the open page, an arrow
        0x2E3450FF,  // a value that only shows something
        0x6A160DFF,  // a warning
        0x1E1E1EFF,  // a button's word
        0x2A2F40FF,  // an unavailable button's word
        0x6E3205FF,  // a row's changed mark
        0x0C4AA0FF,  // the ring round what is chosen
        0x234F96FF,  // the scroll bar's thumb
        0x0C2E6CFF,  // the thumb under the pointer
    };
    inline const Inks& inks(bool high) { return high ? cHighInks : cStandardInks; }

    // The game's art as it is drawn, measured in a picture of the menu: the window's darkest, and a button's where a
    // word's feet stand (its face darkens toward its foot).
    const u32 cWindowArt = 0xC4D8F4u << 8 | 0xFF;
    const u32 cButtonArt = 0xADD0F7FF;
}  // namespace NebulaSettingsPalette
