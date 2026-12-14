#pragma once

#include "Game/Ui/IconInk.hpp"
#include <nebula_game_api.h>

// The buttons of every controller and the keyboard's keys as shapes (Ui::IconInk): what NebulaIcons shows for the game's
// own button icons.
namespace IconShapes {
    // How an icon is drawn: in text (its font cell), or as the A bubble's two frames: the button up (a 39-pixel button at
    // (4, 4) of 48, lit from above, its shadow down and right) and pressed (36 of 40, centred, its shading reversed).
    enum Look { LookText, LookUp, LookPressed };

    // The keyboard's cells: a key each (NEBULA_KEY_*), the Control Pad's four keys as one, and for each icon one that shows
    // a key without its own (NEBULA_KEY_OTHER) by its name (NebulaButtonIcons::other): two such keys at once each show theirs.
    const s32 cKeyPad = NEBULA_KEYS;
    const s32 cKeyNamed = NEBULA_KEYS + 1;
    const s32 cKeyCells = cKeyNamed + NEBULA_BUTTON_ICONS;

    // The icon of `glyph` (NEBULA_ICON_*) at `place` in `style`, of `model`'s where that has its own, on an empty icon;
    // false, and nothing made, when the game's own shows (HOME, but for the Steam model's) or the model is another family's.
    bool button(Ui::IconInk& rInk, s32 style, s32 glyph, s32 place, s32 look, s32 model);
    // Keyboard cell `slot` on an empty icon: `pLayout` what the layout's keys print (NebulaButtonIcons::layout; null: a US
    // keyboard's), `pPadKeys` the Control Pad's keys (up, down, left, right), `pName` a named cell's key's name. A named
    // cell without a name stays empty.
    void key(Ui::IconInk& rInk, s32 slot, s32 look, const u16* pLayout, const u8* pPadKeys, const char* pName);

    // The accessibility marks (AssistMarks), on an empty icon cMarkSize wide and tall.
    const f32 cMarkSize = 24.0f;
    // A prankster comet's own shape, white on a black disc with a white rim: a clock (0, Speedy), two runners' circles (1,
    // Cosmic), an exclamation mark (2, Daredevil), two arrowheads (3, Fast Foe) or a coin (4, Purple Coin).
    void comet(Ui::IconInk& rInk, s32 cometId);
    // The star pointer in yellow, edged in black.
    void pointer(Ui::IconInk& rInk);
}  // namespace IconShapes
