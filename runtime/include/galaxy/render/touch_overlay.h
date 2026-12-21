// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The platform's overlay over the game's picture (G10.12): on Android the touch controls, drawn by the activity's view
// (TouchControlsView) into pieces and handed over whenever they change, and drawn by the renderer into the swap chain image
// over the picture. The game owns the window's only surface (one layer for SurfaceFlinger), so nothing the player sees is
// drawn by a window above it.
//
// A piece is a rectangle of the view in its pixels, its RGBA8 pixels straight alpha (the view draws premultiplied: publish
// takes them back). Pieces never overlap (the view merges overlapping rectangles), so each pixel is blended once. The
// renderer packs each publication's pieces into one texture (pack: shelves, a few MB where the view's size would be 19 MB at
// 2800x1752, 2A) and draws each piece's rectangle of the view from its place there.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace galaxy::render::touch_overlay {

struct Piece {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    std::size_t offset = 0;  // into Picture::pixels: width * height * 4 bytes, rows tight
};

struct Picture {
    int view_width = 0;
    int view_height = 0;
    std::vector<Piece> pieces;
    std::vector<std::uint8_t> pixels;
    std::uint64_t version = 0;  // 0: nothing published yet
};

// A premultiplied RGBA8 pixel back to straight alpha (rounded to nearest; a transparent pixel is all zero).
inline void unpremultiply(const std::uint8_t* in, std::uint8_t* out) noexcept {
    const unsigned a = in[3];
    if (a == 0u) {
        out[0] = out[1] = out[2] = out[3] = 0u;
        return;
    }
    for (int c = 0; c < 3; ++c) {
        out[c] = static_cast<std::uint8_t>(std::min(255u, (in[c] * 255u + a / 2u) / a));
    }
    out[3] = static_cast<std::uint8_t>(a);
}

// One publication as the view hands it: a sheet of premultiplied RGBA8 (`stride` bytes a row) holding the pieces, and per
// piece six ints: its place in the sheet (x, y), its size (w, h) and its place in the view (x, y). A piece outside the sheet
// or reaching outside the view is cut to what lies inside both; an empty one is left out.
inline Picture make_picture(int view_width, int view_height, const std::uint8_t* sheet, int sheet_width, int sheet_height,
                            std::size_t stride, const int* meta, int count) {
    Picture picture;
    picture.view_width = std::max(0, view_width);
    picture.view_height = std::max(0, view_height);
    for (int i = 0; i < count && sheet != nullptr && meta != nullptr; ++i) {
        const int* m = meta + i * 6;
        int sx = m[0], sy = m[1], w = m[2], h = m[3], dx = m[4], dy = m[5];
        // Cut to the view (moving the sheet's corner with the place) and to the sheet.
        if (dx < 0) { sx -= dx; w += dx; dx = 0; }
        if (dy < 0) { sy -= dy; h += dy; dy = 0; }
        w = std::min({w, picture.view_width - dx, sheet_width - sx});
        h = std::min({h, picture.view_height - dy, sheet_height - sy});
        if (w <= 0 || h <= 0 || sx < 0 || sy < 0) {
            continue;
        }
        Piece piece{dx, dy, w, h, picture.pixels.size()};
        picture.pixels.resize(piece.offset + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
        std::uint8_t* out = picture.pixels.data() + piece.offset;
        for (int row = 0; row < h; ++row) {
            const std::uint8_t* in = sheet + static_cast<std::size_t>(sy + row) * stride + static_cast<std::size_t>(sx) * 4u;
            for (int col = 0; col < w; ++col, in += 4, out += 4) {
                unpremultiply(in, out);
            }
        }
        picture.pieces.push_back(piece);
    }
    return picture;
}

// Where a publication's pieces lie in the renderer's texture: piece i's top left at places[i], the whole `width` by `height`.
struct Place {
    int x = 0;
    int y = 0;
};
struct Sheet {
    int width = 0;
    int height = 0;
    std::vector<Place> places;
};

// The pieces packed on shelves, tallest first: the shelves as wide as the widest piece or the side of the square the
// pieces' area makes, whichever is wider, so the sheet is about square and never much more than the pieces' area.
inline Sheet pack(const std::vector<Piece>& pieces) {
    Sheet sheet;
    if (pieces.empty()) {
        return sheet;
    }
    double area = 0.0;
    int widest = 0;
    for (const Piece& piece : pieces) {
        area += static_cast<double>(piece.width) * static_cast<double>(piece.height);
        widest = std::max(widest, piece.width);
    }
    sheet.width = std::max(widest, static_cast<int>(std::ceil(std::sqrt(area))));
    std::vector<std::size_t> order(pieces.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(),
                     [&pieces](std::size_t a, std::size_t b) { return pieces[a].height > pieces[b].height; });
    sheet.places.resize(pieces.size());
    int x = 0, y = 0, shelf = 0;
    for (const std::size_t i : order) {
        if (x + pieces[i].width > sheet.width) {
            y += shelf;
            x = 0;
            shelf = 0;
        }
        sheet.places[i] = {x, y};
        x += pieces[i].width;
        shelf = std::max(shelf, pieces[i].height);
    }
    sheet.height = y + shelf;
    return sheet;
}

// Whether a texture of `width` by `height` takes the sheet: large enough, and not more than four times its area (one made
// for larger pieces goes once they are gone). A new one is made with each side rounded up to 64 (sheet_side), so pieces
// that grow a little keep it.
inline bool sheet_fits(int width, int height, const Sheet& sheet) {
    return width >= sheet.width && height >= sheet.height &&
           static_cast<double>(width) * height <= 4.0 * static_cast<double>(sheet.width) * sheet.height;
}
inline int sheet_side(int side) {
    return (std::max(side, 1) + 63) / 64 * 64;
}

// The latest publication (the platform's thread writes, the render thread reads).
struct Store {
    std::mutex mutex;
    Picture picture;
};
inline Store g_store;  // constant-initialised: no function-local static (game-module rule)
inline Store& store() { return g_store; }

inline void publish(Picture picture) {
    Store& s = store();
    const std::lock_guard<std::mutex> lock(s.mutex);
    picture.version = s.picture.version + 1u;
    s.picture = std::move(picture);
}

// The latest publication into `out` when it is newer than `seen` (true); `out` untouched otherwise.
inline bool take(std::uint64_t seen, Picture& out) {
    Store& s = store();
    const std::lock_guard<std::mutex> lock(s.mutex);
    if (s.picture.version == seen) {
        return false;
    }
    out = s.picture;
    return true;
}

}  // namespace galaxy::render::touch_overlay
