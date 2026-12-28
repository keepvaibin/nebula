#pragma once

// The shapes mods give the tracer (draw.native's trace; NEBULA_ITEM_TRACED).

#include <nebula_frame_list.h>

namespace galaxy::render::core {

[[nodiscard]] constexpr bool traced_shape(const NebulaFrameItem& item) noexcept {
    return (item.flags & NEBULA_ITEM_TRACED) != 0u;
}

// Whether the walk draws the item. What a pixel shows is what the raster drew on it, by the visibility buffer, so a shape
// in the traced scene is drawn in the pictures the tracer lights (`traced_picture`: the buffer is written). In every other
// the mod's own commands draw it, so it is left out: exactly one of the two in each picture (LumaDrawNativeFrame::traced).
// Where the scenery ends as the console's did (console_distance) a far item is left out too: the game flags none then,
// and this holds for one it flagged before the setting changed.
[[nodiscard]] constexpr bool item_in_picture(const NebulaFrameItem& item, bool traced_picture, bool console_distance = false) noexcept {
    return traced_picture || (!traced_shape(item) && !(console_distance && (item.flags & NEBULA_ITEM_FAR) != 0u));
}

}  // namespace galaxy::render::core
