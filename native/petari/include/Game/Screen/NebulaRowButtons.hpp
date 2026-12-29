#pragma once

// A settings row's own buttons (a Log line's OPEN, a profile's buttons): laid right to left from the row's end, each
// as wide as its word and its pads, at least cLeast, cGap apart; and the room they leave the row's label. MODQA-012:
// the label of a row with buttons had the whole row, so a long one ran on under OPEN and looked cut mid-word at its
// edge; it now ends before the buttons with the gap a value has, narrowed and then cut with an ellipsis as any line.
namespace NebulaRowButtons {
    const float cPads = 40.0f;      // a button's word from its ends, both together
    const float cLeast = 76.0f;     // a button's least width
    const float cGap = 8.0f;        // between two buttons
    const float cLabelGap = 24.0f;  // between the label and the first button, as between a label and its value

    // Whether a row's value stands on a button of its own though the host sends a plain value: a key the row changes (the
    // screenshot's). A row of the CONTROLS page is a list of inputs, not a button.
    inline bool isKey(bool binding, bool controlsPage) {
        return binding && !controlsPage;
    }

    // A button for a word `word` wide.
    inline float width(float word) {
        return word + cPads > cLeast ? word + cPads : cLeast;
    }

    // How far a chosen button `width` wide, grown to `grow` from its middle, steps back from the row's end, so that it ends
    // where the least wide one does there and not on the row's ring.
    inline float stepBack(float width, float grow) {
        return (width - cLeast) * 0.5f * (grow - 1.0f);
    }

    // The buttons' span from the row's end so far, `span`, with one more button for a word `word` wide.
    inline float more(float span, float word) {
        return span + (span > 0.0f ? cGap : 0.0f) + width(word);
    }

    // The room the label at `labelX` has before buttons `span` wide that end at `right`; `whole` when there are none.
    inline float labelRoom(float labelX, float right, float span, float whole) {
        if (span <= 0.0f) {
            return whole;
        }
        const float room = right - span - cLabelGap - labelX;
        return room > 0.0f ? room : 0.0f;
    }
}  // namespace NebulaRowButtons
