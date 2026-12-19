#pragma once

#include <nebula_geometry.hpp>

// Where a pressed direction moves the menu highlight: by where the places are on screen (y up), nothing of the menus.
// NebulaMenuFocus holds the highlight; the star select asks isEdge where its pages turn.
namespace MenuFocusSearch {
    // Nothing highlighted: the place farthest in the direction (dx, dy), of those as far the nearest to the middle.
    // -1 with no places.
    inline s32 start(const Vec2f* pPlaces, s32 count, f32 dx, f32 dy) {
        s32 best = -1;
        f32 bestAlong = 0.0f;
        f32 bestAcross = 0.0f;
        for (s32 i = 0; i < count; i++) {
            const f32 along = pPlaces[i].x * dx + pPlaces[i].y * dy;
            const f32 side = pPlaces[i].x * dy - pPlaces[i].y * dx;
            const f32 across = side < 0.0f ? -side : side;
            if (best < 0 || along > bestAlong + 1.0f || (along > bestAlong - 1.0f && across < bestAcross)) {
                best = i;
                bestAlong = along;
                bestAcross = across;
            }
        }
        return best;
    }

    // The nearest place in the direction from place `from`: the distance along it and 1.9 times the distance across it,
    // so one straight ahead wins over a closer one off to the side. None ahead: `from`. Two layouts hold the number: up
    // from the star select's Back is the star over it (under 2, where the one above that ties), and LumaKit's rows in the
    // pause menu go across to each other, not up to Quit (over 1.81).
    constexpr f32 kAcrossWeight = 1.9f;

    inline s32 next(const Vec2f* pPlaces, s32 count, s32 from, f32 dx, f32 dy) {
        s32 best = from;
        f32 bestScore = 0.0f;
        for (s32 i = 0; i < count; i++) {
            const f32 x = pPlaces[i].x - pPlaces[from].x;
            const f32 y = pPlaces[i].y - pPlaces[from].y;
            const f32 along = x * dx + y * dy;
            if (i == from || along <= 1.0f) {
                continue;
            }
            const f32 side = x * dy - y * dx;
            const f32 score = along + kAcrossWeight * (side < 0.0f ? -side : side);
            if (best == from || score < bestScore) {
                best = i;
                bestScore = score;
            }
        }
        return best;
    }

    // No place lies in the direction from `from`.
    inline bool isEdge(const Vec2f* pPlaces, s32 count, s32 from, f32 dx, f32 dy) {
        return next(pPlaces, count, from, dx, dy) == from;
    }
};  // namespace MenuFocusSearch
