// The button icons as shapes (Game/Screen/IconShapes.cpp, Game/Ui/IconInk.hpp): every controller's and key's icon is made
// whole and inside its cell, holds the shapes it is drawn from, and shows what it names.
#include "Game/Screen/IconShapes.hpp"
#include "Game/System/NebulaArena.hpp"
#include "icon_picture.hpp"

#include <cstdio>
#include <cstdlib>

// What Game/Util/Array.hpp takes from the arenas, which these icons never outgrow.
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
void* operator new[](size_t bytes, NebulaArena*, int) {
    return malloc(bytes);
}

namespace {
    int failures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            failures++;
            printf("FAILED: %s\n", pWhat);
        }
    }

    // An icon being made, off the stack (the game's frames are kept small, and a test makes several).
    class Ink {
    public:
        Ink(f32 width, f32 height) : mInk(new Ui::IconInk(width, height)) {
        }
        ~Ink() {
            delete mInk;
        }
        Ink(const Ink&) = delete;
        Ink& operator=(const Ink&) = delete;
        Ui::IconInk& operator*() const {
            return *mInk;
        }

    private:
        Ui::IconInk* mInk;
    };

    const f32 cWidth = 40.0f;
    const f32 cHeight = 45.0f;
    const u8 cArrows[4] = {NEBULA_KEY_UP, NEBULA_KEY_DOWN, NEBULA_KEY_LEFT, NEBULA_KEY_RIGHT};

    bool near(const icon_picture::Pixel& p, u32 colour, float by) {
        const icon_picture::Pixel c = icon_picture::colour(colour);
        return std::fabs(p.r - c.r) < by && std::fabs(p.g - c.g) < by && std::fabs(p.b - c.b) < by && p.a > 0.99f;
    }

    // The rows as the shader walks them: every layer's strokes are there and the last layer ends at the last row.
    bool walks(const Ui::Icon& rIcon) {
        u32 row = 0;
        for (u32 n = 0; n < rIcon.layerNum; n++) {
            if (row + Ui::IconInk::cLayerRows > rIcon.rowNum) {
                return false;
            }
            row += Ui::IconInk::cLayerRows + static_cast< u32 >(rIcon.pRows[row][3]) * Ui::IconInk::cStrokeRows;
        }
        return row == rIcon.rowNum;
    }

    void testEveryIcon() {
        u32 made = 0;
        u32 most = 0;
        for (s32 style = NEBULA_ICON_STYLE_XBOX; style <= NEBULA_ICON_STYLE_PLAYSTATION; style++) {
            for (s32 model = NEBULA_ICON_MODEL_STANDARD; model <= NEBULA_ICON_MODEL_STEAM; model++) {
                for (s32 glyph = NEBULA_ICON_KEEP; glyph <= NEBULA_ICON_KEY; glyph++) {
                    for (s32 place = 0; place < 8; place++) {
                        for (s32 look = IconShapes::LookText; look <= IconShapes::LookPressed; look++) {
                            const f32 size = look == IconShapes::LookUp ? 48.0f : 40.0f;
                            const Ink made_ink(look == IconShapes::LookText ? cWidth : size, look == IconShapes::LookText ? cHeight : size);
                            Ui::IconInk& ink = *made_ink;
                            if (!IconShapes::button(ink, style, glyph, place, look, model)) {
                                expect(ink.icon().rowNum == 0, "an icon that is not made has no rows");
                                continue;
                            }
                            made++;
                            most = ink.icon().rowNum > most ? ink.icon().rowNum : most;
                            f32 box[4];
                            expect(ink.whole() && walks(ink.icon()), "a button's icon holds all its shapes");
                            expect(ink.icon().bounds(box) && box[0] > 0.0f && box[1] > 0.0f && box[2] < ink.icon().width && box[3] < ink.icon().height,
                                   "a button's icon lies inside its cell");
                        }
                    }
                }
            }
        }
        expect(made > 900, "the controllers' icons are made");
        for (s32 slot = 0; slot < IconShapes::cKeyCells; slot++) {
            if (slot == NEBULA_KEY_OTHER) {
                continue;
            }
            for (s32 look = IconShapes::LookText; look <= IconShapes::LookPressed; look++) {
                const f32 size = look == IconShapes::LookUp ? 48.0f : 40.0f;
                const Ink made_ink(size, size);
                Ui::IconInk& ink = *made_ink;
                // The widest name a key has: each letter of the most strokes.
                IconShapes::key(ink, slot, look, nullptr, cArrows, slot >= IconShapes::cKeyNamed ? "$@$@$@$" : nullptr);
                most = ink.icon().rowNum > most ? ink.icon().rowNum : most;
                expect(ink.icon().rowNum != 0 && ink.whole() && walks(ink.icon()), "a key's icon holds all its shapes");
            }
        }
        printf("icons: %u made, %u rows at most of %u\n", made, most, Ui::IconInk::cMaxRows);
        const Ink none_ink(cWidth, cHeight);
        Ui::IconInk& none = *none_ink;
        IconShapes::key(none, IconShapes::cKeyNamed, IconShapes::LookText, nullptr, nullptr, "");
        expect(none.icon().rowNum == 0, "a key without a name draws nothing");
        // Past its room an icon says so and keeps what it had.
        const Ink full_ink(cWidth, cHeight);
        Ui::IconInk& full = *full_ink;
        for (u32 i = 0; i < 60; i++) {
            full.add(Ui::IconInk::box(10.0f, 10.0f, 5.0f, 5.0f, 1.0f, Ui::IconColour{1.0f, 1.0f, 1.0f, 1.0f}));
        }
        expect(!full.whole() && walks(full.icon()), "an icon past its room is cut at a whole layer");
    }

    void testPictures() {
        // Xbox's A: green, its letter white, its ring dark, clear in the cell's corner.
        const Ink a_ink(cWidth, cHeight);
        Ui::IconInk& a = *a_ink;
        IconShapes::button(a, NEBULA_ICON_STYLE_XBOX, NEBULA_ICON_FACE, 0, IconShapes::LookText, NEBULA_ICON_MODEL_STANDARD);
        const float fine = 1.0f / 16.0f;
        expect(icon_picture::at(a.icon(), 1.0f, 1.0f, fine).a == 0.0f, "a round button leaves its cell's corner clear");
        expect(near(icon_picture::at(a.icon(), 20.0f, 4.5f, fine), 0x262A33FF, 0.01f), "its ring is dark");
        const icon_picture::Pixel face = icon_picture::at(a.icon(), 20.0f, 37.5f, fine);
        expect(face.g > face.r + 0.2f && face.g > face.b + 0.2f && face.a > 0.99f, "its face is green");
        bool white = false;
        for (float y = 18.0f; y < 30.0f; y += 0.25f) {
            white = white || near(icon_picture::at(a.icon(), 20.0f, y, fine), 0xFFFFFFFF, 0.01f);
        }
        expect(white, "its letter is white");

        // A mouse's lit button is blue on its own side, above the line under the buttons, and nowhere else.
        const Ink mouse_ink(40.0f, 40.0f);
        Ui::IconInk& mouse = *mouse_ink;
        IconShapes::key(mouse, NEBULA_KEY_MOUSE_LEFT, IconShapes::LookText, nullptr, nullptr, nullptr);
        const auto blue = [&mouse, fine](float x, float y) {
            const icon_picture::Pixel p = icon_picture::at(mouse.icon(), x, y, fine);
            return p.a > 0.99f && p.b > p.r + 0.2f;
        };
        expect(blue(14.5f, 13.0f), "the left button is lit");
        expect(!blue(25.5f, 13.0f) && !blue(14.5f, 24.0f), "the rest of the mouse is not");

        // The GameCube pad's X is dented toward A, on its left; its Y below.
        const Ink x_ink(cWidth, cHeight), y_ink(cWidth, cHeight);
        Ui::IconInk& x = *x_ink;
        Ui::IconInk& y = *y_ink;
        IconShapes::button(x, NEBULA_ICON_STYLE_NINTENDO, NEBULA_ICON_FACE, 3, IconShapes::LookText, NEBULA_ICON_MODEL_GAMECUBE);
        IconShapes::button(y, NEBULA_ICON_STYLE_NINTENDO, NEBULA_ICON_FACE, 2, IconShapes::LookText, NEBULA_ICON_MODEL_GAMECUBE);
        const float across = 38.0f * 0.27f - 1.0f;
        expect(icon_picture::at(x.icon(), 20.0f - across, 22.5f, fine).a == 0.0f && icon_picture::at(x.icon(), 20.0f + across, 22.5f, fine).a > 0.99f,
               "X is dented on its left");
        expect(icon_picture::at(y.icon(), 20.0f, 22.5f + across, fine).a == 0.0f && icon_picture::at(y.icon(), 20.0f, 22.5f - across, fine).a > 0.99f,
               "Y is dented below");

        // The same icon at another size is the same shapes: its edge stays where it was.
        float worst = 0.0f;
        const std::vector<icon_picture::Pixel> small = icon_picture::picture(a.icon(), 4), large = icon_picture::picture(a.icon(), 16);
        for (int py = 0; py < 45 * 4; py++) {
            for (int px = 0; px < 40 * 4; px++) {
                float mean = 0.0f;
                for (int s = 0; s < 16; s++) {
                    mean += large[static_cast<std::size_t>(py * 4 + s / 4) * 640 + px * 4 + s % 4].a / 16.0f;
                }
                worst = std::max(worst, std::fabs(mean - small[static_cast<std::size_t>(py) * 160 + px].a));
            }
        }
        expect(worst < 0.16f, "an icon four times as large has its edge in the same place");
    }

    void testMarks() {
        const float fine = 1.0f / 16.0f;
        const f32 m = IconShapes::cMarkSize;
        std::vector<std::vector<icon_picture::Pixel>> badges;
        for (s32 comet = 0; comet < 5; comet++) {
            const Ink made(m, m);
            Ui::IconInk& ink = *made;
            IconShapes::comet(ink, comet);
            expect(ink.whole() && walks(ink.icon()), "a comet's badge holds all its shapes");
            badges.push_back(icon_picture::picture(ink.icon(), 2));
        }
        // Told apart without colour: white and black only, and a twentieth of each pair's pixels or more differ.
        for (std::size_t a = 0; a < badges.size(); a++) {
            for (const icon_picture::Pixel& p : badges[a]) {
                expect(std::fabs(p.r - p.g) < 0.01f && std::fabs(p.g - p.b) < 0.01f, "a comet's badge has no colour");
            }
            for (std::size_t b = a + 1; b < badges.size(); b++) {
                u32 differ = 0;
                for (std::size_t i = 0; i < badges[a].size(); i++) {
                    differ += std::fabs(badges[a][i].r - badges[b][i].r) > 0.5f ? 1 : 0;
                }
                printf("comets %zu and %zu: %u of %zu pixels differ\n", a, b, differ, badges[a].size());
                expect(differ * 20 > badges[a].size(), "two comets' badges differ");
            }
        }
        const Ink made(m, m);
        Ui::IconInk& star = *made;
        IconShapes::pointer(star);
        expect(star.whole() && walks(star.icon()), "the pointer holds all its shapes");
        expect(near(icon_picture::at(star.icon(), m * 0.5f, m * 0.5f + 0.8f, fine), 0xFFE000FF, 0.01f), "the pointer is yellow");
        expect(near(icon_picture::at(star.icon(), m * 0.5f, 2.4f, fine), 0x000000FF, 0.01f), "its edge is black");
        expect(icon_picture::at(star.icon(), 1.0f, 1.0f, fine).a == 0.0f, "its corners are clear");
        // No hole in an arm.
        for (float y = 4.0f; y < 14.0f; y += 0.25f) {
            expect(near(icon_picture::at(star.icon(), m * 0.5f, y, fine), 0xFFE000FF, 0.01f), "its arm is filled");
        }
    }
}  // namespace

int main() {
    testEveryIcon();
    testMarks();
    testPictures();
    if (failures == 0) {
        printf("icon shapes: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
