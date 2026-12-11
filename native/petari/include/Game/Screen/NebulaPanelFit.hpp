#pragma once

// A mods' corner panel row's texts in the panel's width (NebulaModPanels, MODQA-026): what each text may take, and how
// a text wider than its room is drawn. Nothing of a row is drawn past the panel's inner edges: a text is narrowed down
// to cLeastSqueeze, as the settings menu's lines are, and past that cut short with an ellipsis; keycaps are narrowed
// alike, and those still past the edge are not drawn.
namespace NebulaPanelFit {
    const float cLeastSqueeze = 0.6f;

    // A text `full` wide in `room`: drawn at `scale` across (1 when it fits), or `cut` when even cLeastSqueeze is too
    // wide (cut it to its longest start that fits at cLeastSqueeze, then ask again with the cut width).
    struct Squeeze {
        float scale;
        bool cut;
    };
    inline Squeeze squeeze(float full, float room) {
        if (full <= room || full <= 0.0f) {
            return {1.0f, false};
        }
        if (room <= 0.0f || full * cLeastSqueeze > room) {
            return {cLeastSqueeze, true};
        }
        return {room / full, false};
    }

    // The rooms of a row's left text (its label) and right text (its value, 0 wide for none) in `inner`, `gap` apart,
    // with `middle` between them (a bar's least track; 0 for none, then no second gap). Both whole when they fit. Else
    // the value keeps its width up to `valueShare` of `inner` (or what the whole label leaves it, when that is more),
    // and the label has the rest. label + value + the gaps and middle never pass `inner`; a room may be 0 (not drawn).
    struct Rooms {
        float label;
        float value;
    };
    inline Rooms rooms(float inner, float labelFull, float valueFull, float gap, float middle, float valueShare) {
        const float middleSpan = middle > 0.0f ? middle + gap : 0.0f;
        float space = inner - middleSpan;
        if (space < 0.0f) {
            space = 0.0f;
        }
        if (valueFull <= 0.0f) {
            return {space, 0.0f};
        }
        float value = valueFull;
        if (labelFull + gap + valueFull > space) {
            float most = inner * valueShare;
            const float leftOver = space - gap - labelFull;
            if (leftOver > most) {
                most = leftOver;
            }
            if (value > most) {
                value = most;
            }
        }
        if (value > space - gap) {
            value = space - gap > 0.0f ? space - gap : 0.0f;
        }
        float label = space - gap - value;
        if (label < 0.0f) {
            label = 0.0f;
        }
        return {label, value};
    }

    // Keycaps `capsFull` wide in all (each with its gap) in `inner`: the scale they are drawn at (1 when they fit, down
    // to cLeastSqueeze); those still past the inner edge at that scale are not drawn.
    inline float capsScale(float capsFull, float inner) {
        if (capsFull <= inner || capsFull <= 0.0f) {
            return 1.0f;
        }
        const float scale = inner / capsFull;
        return scale < cLeastSqueeze ? cLeastSqueeze : scale;
    }
}  // namespace NebulaPanelFit
