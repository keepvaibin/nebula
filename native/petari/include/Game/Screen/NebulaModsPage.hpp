#pragma once

// The MODS page's height: its two lists' frame and the rows of buttons under it, in the room under the tabs. MODQA-071:
// at a large menu text size the buttons took that room and covered the lists. When the frame cannot hold two mods with
// the buttons under it, the page scrolls: the frame fills the room under its head and the buttons follow under it; a
// shift moves it all up, from 0 (the lists in sight) to `over` (the last row of buttons at the room's bottom).
namespace NebulaModsPage {
    struct Layout {
        float frame;  // the lists' frame's height
        float over;   // how far the page scrolls; 0 when it fits
    };

    // `room`: the height under the tabs; `head`: from its top to the frame (a notice, the lists' titles); `buttons`: the
    // rows of buttons together; `least`: a frame that holds two mods; `gap`: between the frame and the buttons.
    inline Layout layout(float room, float head, float buttons, float least, float gap) {
        Layout out;
        const float fits = room - head - gap - buttons;
        if (fits >= least) {
            out.frame = fits;
            out.over = 0.0f;
            return out;
        }
        out.frame = room - head > least ? room - head : least;
        out.over = head + out.frame + gap + buttons - room;
        return out;
    }

    // The shift nearest `shift` that has a row from `top` down `height` (where it is at shift 0) between `roomTop` and
    // `roomBottom`, in 0 .. `over`.
    inline float showRow(float shift, float top, float height, float roomTop, float roomBottom, float over) {
        const float least = roomBottom - (top - height);
        const float most = roomTop - top;
        float out = shift < least ? least : shift;
        out = out > most ? most : out;
        out = out < 0.0f ? 0.0f : out;
        return out > over ? over : out;
    }
}  // namespace NebulaModsPage
