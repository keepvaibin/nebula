// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The platform's overlay over the game's picture (G10.12): on Android the touch controls, drawn by the activity's view
// (TouchControlsView) into pieces and handed over whenever they change, and drawn by the renderer into the swap chain image
// over the picture. The game owns the window's only surface (one layer for SurfaceFlinger), so nothing the player sees is
// drawn by a window above it.
//
// A piece is a rectangle of the view in its pixels, its RGBA8 pixels straight alpha (the view draws premultiplied: publish
// takes them back). Pieces never overlap (the view merges overlapping rectangles), so each pixel is blended once. The
// renderer keeps one texture of the view's size and writes each piece at its place; it draws each piece's rectangle only,
// so what an older piece left elsewhere in the texture is never shown.
#include <algorithm>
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
