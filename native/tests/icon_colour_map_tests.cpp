// SPDX-License-Identifier: GPL-3.0-only
// A button icon in a text box's colour mapping (Ui::mapIconColours, Game/Ui/IconInk.hpp): with none (0 and 1) its rows stay
// as they are; in a shadow's box (both colours the shadow's, its alpha in the second) every layer is the shadow, each
// layer's own alpha kept by the mapping, and strokes between layers are stepped over.
#include "Game/Ui/IconInk.hpp"

#include <initializer_list>
#include <stdio.h>
#include <string.h>

namespace {
    int sFailures;
    void expect(bool ok, const char* pWhat) {
        printf("%s: %s\n", ok ? "ok" : "FAIL", pWhat);
        sFailures += ok ? 0 : 1;
    }
    u32 colourWord(const Ui::Icon& rIcon, u32 layerAt, u32 which) {
        u32 words[4];
        memcpy(words, rIcon.pRows[layerAt + 4], sizeof(words));
        return words[which];
    }
}  // namespace

int main() {
    static Ui::IconInk ink(32.0f, 32.0f);  // static: its rows are larger than a test's stack frame may be
    ink.add(Ui::IconInk::box(16.0f, 16.0f, 12.0f, 12.0f, 12.0f, Ui::IconColour{0.9f, 0.2f, 0.2f, 1.0f}));  // the red button
    ink.addStrokes(1.5f, Ui::IconColour{1.0f, 1.0f, 1.0f, 1.0f});                                          // its letter
    ink.segment(10.0f, 8.0f, 10.0f, 24.0f);
    ink.segment(10.0f, 8.0f, 18.0f, 8.0f);
    ink.add(Ui::IconInk::box(16.0f, 16.0f, 2.0f, 2.0f, 2.0f, Ui::IconColour{0.0f, 0.0f, 1.0f, 0.5f}));
    const Ui::Icon& icon = ink.icon();
    static f32 rows[Ui::IconInk::cMaxRows][4];
    const u32 secondLayer = Ui::IconInk::cLayerRows;
    const u32 thirdLayer = 2 * Ui::IconInk::cLayerRows + 2 * Ui::IconInk::cStrokeRows;

    memcpy(rows, icon.pRows, icon.rowNum * sizeof(rows[0]));
    const f32 none0[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const f32 none1[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    expect(!Ui::mapIconColours(rows, icon.rowNum, icon.layerNum, none0, none1) &&
               memcmp(rows, icon.pRows, icon.rowNum * sizeof(rows[0])) == 0,
           "no mapping: the icon as it is");

    // A shadow: grey, half seen.
    const f32 shadow0[4] = {0.2f, 0.2f, 0.2f, 0.0f};
    const f32 shadow1[4] = {0.2f, 0.2f, 0.2f, 0.5f};
    expect(Ui::mapIconColours(rows, icon.rowNum, icon.layerNum, shadow0, shadow1), "a shadow's mapping is applied");
    const u32 grey = 51u;  // 0.2 of 255
    bool allGrey = true;
    for (u32 at : {0u, secondLayer, thirdLayer}) {
        for (u32 w = 0; w < 3; w++) {
            const u32 word = colourWord(Ui::Icon{rows, icon.rowNum, icon.layerNum, 32.0f, 32.0f}, at, w);
            allGrey &= (word >> 24) == grey && ((word >> 16) & 255u) == grey && ((word >> 8) & 255u) == grey;
        }
    }
    expect(allGrey, "every layer, the letter's strokes and the one after them, is the shadow's colour");
    const u32 redFace = colourWord(Ui::Icon{rows, icon.rowNum, icon.layerNum, 32.0f, 32.0f}, 0, 1);
    const u32 halfFace = colourWord(Ui::Icon{rows, icon.rowNum, icon.layerNum, 32.0f, 32.0f}, thirdLayer, 1);
    expect((redFace & 255u) == 128u && (halfFace & 255u) == 64u, "each layer's alpha times the shadow's");
    expect(memcmp(rows[secondLayer + Ui::IconInk::cLayerRows], icon.pRows[secondLayer + Ui::IconInk::cLayerRows],
                  2 * Ui::IconInk::cStrokeRows * sizeof(rows[0])) == 0,
           "the strokes' own rows are not touched");
    return sFailures == 0 ? 0 : 1;
}
