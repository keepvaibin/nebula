// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The platform overlay's pieces (galaxy/render/touch_overlay.h, G10.12): straight alpha back from the view's premultiplied
// pixels, pieces cut to the view and the sheet, the store's versions.
#include "galaxy/render/touch_overlay.h"

#include <cstdio>
#include <vector>

namespace {
bool expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
    }
    return ok;
}
}  // namespace

int main() {
    using namespace galaxy::render::touch_overlay;
    bool ok = true;
    std::uint8_t out[4]{};
    const std::uint8_t clear[4]{0, 0, 0, 0};
    unpremultiply(clear, out);
    ok &= expect(out[0] == 0 && out[3] == 0, "a transparent pixel stays all zero");
    const std::uint8_t half[4]{64, 32, 0, 128};  // white-ish at half alpha, premultiplied
    unpremultiply(half, out);
    ok &= expect(out[0] == 128 && out[1] == 64 && out[2] == 0 && out[3] == 128, "half alpha: the colour doubled back");
    const std::uint8_t opaque[4]{10, 20, 30, 255};
    unpremultiply(opaque, out);
    ok &= expect(out[0] == 10 && out[1] == 20 && out[2] == 30 && out[3] == 255, "an opaque pixel is as it was");
    const std::uint8_t over[4]{200, 0, 0, 100};  // a colour above its alpha (rounding in the view): held at 255
    unpremultiply(over, out);
    ok &= expect(out[0] == 255, "a colour above its alpha is held at 255");

    // A 4x2 sheet, two pieces: one whole, one reaching past the view's right edge and one left of it.
    std::vector<std::uint8_t> sheet(4 * 2 * 4, 0);
    for (std::size_t i = 0; i < sheet.size(); i += 4) {
        sheet[i] = static_cast<std::uint8_t>(i / 4);
        sheet[i + 3] = 255;
    }
    const int meta[] = {0, 0, 2, 2, 5, 5,     // 2x2 at (5, 5)
                        2, 0, 2, 2, 9, 0,     // 2x2 at (9, 0): the view is 10 wide, so 1 column
                        0, 0, 2, 2, -1, 3,    // 2x2 at (-1, 3): 1 column, from the sheet's second
                        0, 0, 0, 2, 0, 0};    // empty: left out
    const Picture p = make_picture(10, 8, sheet.data(), 4, 2, 16, meta, 4);
    ok &= expect(p.pieces.size() == 3, "the empty piece is left out");
    ok &= expect(p.pieces[0].x == 5 && p.pieces[0].width == 2 && p.pixels[p.pieces[0].offset] == 0 &&
                     p.pixels[p.pieces[0].offset + 4] == 1 && p.pixels[p.pieces[0].offset + 8] == 4,
                 "a whole piece keeps its rows");
    ok &= expect(p.pieces[1].x == 9 && p.pieces[1].width == 1 && p.pixels[p.pieces[1].offset] == 2,
                 "a piece past the view's edge is cut");
    ok &= expect(p.pieces[2].x == 0 && p.pieces[2].width == 1 && p.pixels[p.pieces[2].offset] == 1,
                 "a piece left of the view starts at its first column inside");
    ok &= expect(p.pixels.size() == (4u + 2u + 2u) * 4u, "pixels tight, piece after piece");

    Picture seen;
    ok &= expect(!take(0, seen), "nothing published: nothing taken");
    publish(p);
    ok &= expect(take(0, seen) && seen.version == 1 && seen.pieces.size() == 3, "the first publication");
    ok &= expect(!take(seen.version, seen), "the same version is not taken twice");
    publish(Picture{});
    ok &= expect(take(1, seen) && seen.version == 2 && seen.pieces.empty(), "an empty publication hides the overlay");

    // The sheet: every piece inside it, none overlapping another, the area not much over the pieces'.
    {
        std::vector<Piece> pieces;
        const int sizes[][2] = {{700, 650}, {500, 420}, {160, 160}, {160, 160}, {300, 90}, {1, 1}};
        double area = 0.0;
        for (const auto& s : sizes) {
            Piece piece;
            piece.width = s[0];
            piece.height = s[1];
            pieces.push_back(piece);
            area += static_cast<double>(s[0]) * s[1];
        }
        const Sheet packed = pack(pieces);
        bool inside = packed.places.size() == pieces.size();
        bool apart = true;
        for (std::size_t i = 0; i < pieces.size() && inside; ++i) {
            const Place& a = packed.places[i];
            inside &= a.x >= 0 && a.y >= 0 && a.x + pieces[i].width <= packed.width && a.y + pieces[i].height <= packed.height;
            for (std::size_t j = i + 1; j < pieces.size(); ++j) {
                const Place& b = packed.places[j];
                apart &= a.x + pieces[i].width <= b.x || b.x + pieces[j].width <= a.x || a.y + pieces[i].height <= b.y ||
                         b.y + pieces[j].height <= a.y;
            }
        }
        ok &= expect(inside, "every piece inside the sheet");
        ok &= expect(apart, "no two pieces overlap in the sheet");
        ok &= expect(static_cast<double>(packed.width) * packed.height <= 2.0 * area, "the sheet at most twice the pieces' area");
        ok &= expect(pack({}).width == 0 && pack({}).places.empty(), "no pieces: an empty sheet");
        ok &= expect(sheet_fits(sheet_side(packed.width), sheet_side(packed.height), packed), "a texture of the rounded sides fits");
        ok &= expect(!sheet_fits(packed.width - 1, packed.height, packed), "a narrower texture does not");
        Sheet small;
        small.width = 64;
        small.height = 64;
        ok &= expect(!sheet_fits(256, 256, small), "a texture over four times the sheet goes");
    }

    std::printf("touch_overlay_tests: %s\n", ok ? "pass" : "FAIL");
    return ok ? 0 : 1;
}
