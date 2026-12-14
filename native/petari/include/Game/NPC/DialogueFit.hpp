#pragma once

#include <nebula_types.h>

// DIALOGUE SIZE: how large a balloon or its letters are drawn. Header only, for the tests.
namespace DialogueFit {
    // How much taller a text box is made for a text `textHeight` tall; its own height where the text fits.
    inline f32 grown(f32 textHeight, f32 boxHeight) {
        return textHeight > boxHeight ? textHeight - boxHeight : 0.0f;
    }

    // A short balloon is drawn whole at `wish` times its size, as far as `room` is wide; never smaller than its own size
    // because of the room.
    inline f32 balloonScale(f32 wish, f32 width, f32 room) {
        if (wish <= 1.0f || width <= 0.0f) {
            return wish;
        }
        const f32 most = room / width;
        return wish <= most ? wish : most > 1.0f ? most : 1.0f;
    }
}  // namespace DialogueFit
