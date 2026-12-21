#pragma once

#include <nebula_types.h>
#include <string.h>

// A button icon as the shapes it is made of, for the glyph writer's material to draw (font_text.hlsl, form 2): the pixel
// stage takes each shape's distance, so an icon is sharp at any size and showing another one paints nothing.
//
// An icon is layers, each over the ones before it, in rows of four floats. Lengths are in the icon's own pixels, its top
// left 0, 0. A layer is cLayerRows rows:
//   0  kind, the ring's width inside the edge, half the line drawn along the edge (0: the shape is filled), its strokes
//   1  the middle x and y, half the width, half the height
//   2  the corners' radius (strokes: half their width), a bean's dent (+1 or -1), 1 a bean standing, how far its edge is
//      soft (0: one pixel of the screen)
//   3  what it is cut to: left, top, right, bottom
//   4  the ring's colour, the face's at its top and at its foot, R << 24 | G << 16 | B << 8 | A
// and a layer of strokes is followed by cStrokeRows rows a stroke: 0 a segment (x0, y0, x1, y1) or 1 an arc (centre,
// radius, the directions of its start and end), as IconShapes.cpp's letters are.
namespace Ui {
    struct IconColour {
        f32 r, g, b, a;

        u32 word() const {
            const f32 values[4] = {r, g, b, a};
            u32 packed = 0;
            for (u32 i = 0; i < 4; i++) {
                const f32 v = values[i] < 0.0f ? 0.0f : values[i] > 1.0f ? 1.0f : values[i];
                packed = packed << 8 | static_cast< u32 >(v * 255.0f + 0.5f);
            }
            return packed;
        }
    };

    // An icon's rows where they are kept; `rowNum` 0: no icon.
    struct Icon {
        const f32 (*pRows)[4] = nullptr;
        u16 rowNum = 0;
        u16 layerNum = 0;
        f32 width = 0.0f;
        f32 height = 0.0f;

        // The box its shapes reach, in its pixels; false for an icon of none.
        bool bounds(f32 (&rBox)[4]) const;
    };

    class IconInk {
    public:
        enum Kind { KindBox, KindCross, KindBean, KindStrokes };
        static const u32 cLayerRows = 5;
        static const u32 cStrokeRows = 2;
        // The largest: a key named with the most letters a name has, each of the most strokes a letter has.
        static const u32 cMaxRows = 192;

        struct Layer {
            Kind kind;
            f32 ring;
            f32 outline;
            f32 x, y, halfWidth, halfHeight;
            f32 radius;
            f32 dent;
            f32 upright;
            f32 soft;
            f32 clip[4];
            IconColour edge, top, bottom;
        };

        IconInk(f32 width, f32 height) {
            mIcon.pRows = mRows;
            mIcon.width = width;
            mIcon.height = height;
        }
        IconInk(const IconInk&) = delete;
        IconInk& operator=(const IconInk&) = delete;

        // A filled box with round corners (a circle: all three the same), not cut.
        static Layer box(f32 x, f32 y, f32 halfWidth, f32 halfHeight, f32 radius, const IconColour& rColour) {
            return Layer{KindBox, 0.0f, 0.0f, x,    y,    halfWidth,                   halfHeight, radius, 0.0f,
                         0.0f,    0.0f, {-1e6f, -1e6f, 1e6f, 1e6f}, rColour, rColour, rColour};
        }

        void add(const Layer& rLayer) {
            f32* const pRow = room(cLayerRows);
            if (pRow == nullptr) {
                return;
            }
            const f32 values[16] = {static_cast< f32 >(rLayer.kind), rLayer.ring, rLayer.outline, 0.0f, rLayer.x, rLayer.y,
                                    rLayer.halfWidth, rLayer.halfHeight, rLayer.radius, rLayer.dent, rLayer.upright, rLayer.soft,
                                    rLayer.clip[0], rLayer.clip[1], rLayer.clip[2], rLayer.clip[3]};
            const u32 colours[4] = {rLayer.edge.word(), rLayer.top.word(), rLayer.bottom.word(), 0};
            memcpy(pRow, values, sizeof(values));
            memcpy(pRow + 16, colours, sizeof(colours));
            mHeader = pRow;
            mIcon.layerNum++;
        }

        // Strokes `halfWidth` each side of their lines, in one colour; each `stroke` after it is one of them.
        void addStrokes(f32 halfWidth, const IconColour& rColour) {
            Layer layer = box(0.0f, 0.0f, 0.0f, 0.0f, halfWidth, rColour);
            layer.kind = KindStrokes;
            add(layer);
        }
        void segment(f32 x0, f32 y0, f32 x1, f32 y1) {
            const f32 values[8] = {0.0f, x0, y0, x1, y1, 0.0f, 0.0f, 0.0f};
            stroke(values);
        }
        void arc(f32 x, f32 y, f32 radius, f32 startX, f32 startY, f32 endX, f32 endY) {
            const f32 values[8] = {1.0f, x, y, radius, startX, startY, endX, endY};
            stroke(values);
        }

        // An icon of its size with nothing in it.
        void clear() {
            mIcon.rowNum = 0;
            mIcon.layerNum = 0;
            mHeader = nullptr;
            mWhole = true;
        }

        const Icon& icon() const {
            return mIcon;
        }
        // Every shape asked for is in the icon.
        bool whole() const {
            return mWhole;
        }

    private:
        f32* room(u32 rows) {
            if (!mWhole || mIcon.rowNum + rows > cMaxRows) {
                mWhole = false;
                return nullptr;
            }
            f32* const pRow = mRows[mIcon.rowNum];
            mIcon.rowNum = static_cast< u16 >(mIcon.rowNum + rows);
            return pRow;
        }
        void stroke(const f32 (&rValues)[8]) {
            f32* const pRow = room(cStrokeRows);
            if (pRow != nullptr && mHeader != nullptr) {
                memcpy(pRow, rValues, sizeof(rValues));
                mHeader[3] += 1.0f;
            }
        }

        f32 mRows[cMaxRows][4];
        f32* mHeader = nullptr;
        Icon mIcon;
        bool mWhole = true;
    };

    // An icon's colours mapped between two (rMin, rMax: 0-1 rgba), as a picture glyph's texel is (font_text.hlsl: lerp(C0,
    // C1, tex)): a text box that draws its letters as a shadow (a "Sha" box: both colours the shadow's) draws the icon as
    // the shadow too, not a second icon in its own colours under the first. `rows` are a copy of the icon's; false: the
    // mapping changes nothing (0 and 1) and they were left as they are.
    inline bool mapIconColours(f32 (*pRows)[4], u32 rowNum, u32 layerNum, const f32 (&rMin)[4], const f32 (&rMax)[4]) {
        if (rMin[0] == 0.0f && rMin[1] == 0.0f && rMin[2] == 0.0f && rMin[3] == 0.0f && rMax[0] == 1.0f && rMax[1] == 1.0f &&
            rMax[2] == 1.0f && rMax[3] == 1.0f) {
            return false;
        }
        u32 at = 0;
        for (u32 layer = 0; layer < layerNum && at + IconInk::cLayerRows <= rowNum; layer++) {
            u32 words[4];
            memcpy(words, pRows[at + 4], sizeof(words));
            for (u32 w = 0; w < 3; w++) {
                u32 packed = 0;
                for (u32 c = 0; c < 4; c++) {
                    const f32 v = static_cast< f32 >((words[w] >> (24 - 8 * c)) & 255u) / 255.0f;
                    f32 m = rMin[c] + (rMax[c] - rMin[c]) * v;
                    m = m < 0.0f ? 0.0f : m > 1.0f ? 1.0f : m;
                    packed = packed << 8 | static_cast< u32 >(m * 255.0f + 0.5f);
                }
                words[w] = packed;
            }
            memcpy(pRows[at + 4], words, sizeof(words));
            at += IconInk::cLayerRows + static_cast< u32 >(pRows[at][3]) * IconInk::cStrokeRows;
        }
        return true;
    }

    inline bool Icon::bounds(f32 (&rBox)[4]) const {
        rBox[0] = rBox[1] = 1e6f;
        rBox[2] = rBox[3] = -1e6f;
        const auto reach = [&rBox](f32 x0, f32 y0, f32 x1, f32 y1) {
            rBox[0] = x0 < rBox[0] ? x0 : rBox[0];
            rBox[1] = y0 < rBox[1] ? y0 : rBox[1];
            rBox[2] = x1 > rBox[2] ? x1 : rBox[2];
            rBox[3] = y1 > rBox[3] ? y1 : rBox[3];
        };
        u32 at = 0;
        for (u32 layer = 0; layer < layerNum; layer++) {
            const f32(*const pLayer)[4] = pRows + at;
            const u32 strokes = static_cast< u32 >(pLayer[0][3]);
            at += IconInk::cLayerRows + strokes * IconInk::cStrokeRows;
            const f32 past = pLayer[0][2];
            if (pLayer[0][0] != static_cast< f32 >(IconInk::KindStrokes)) {
                // A cross is as wide as it is tall.
                const bool cross = pLayer[0][0] == static_cast< f32 >(IconInk::KindCross);
                const f32 halfWidth = (cross ? pLayer[1][3] : pLayer[1][2]) + past;
                const f32 halfHeight = pLayer[1][3] + past;
                reach(pLayer[1][0] - halfWidth, pLayer[1][1] - halfHeight, pLayer[1][0] + halfWidth, pLayer[1][1] + halfHeight);
            }
            for (u32 i = 0; i < strokes; i++) {
                const f32(*const pStroke)[4] = pLayer + IconInk::cLayerRows + i * IconInk::cStrokeRows;
                const f32 half = pLayer[2][0];
                if (pStroke[0][0] == 0.0f) {
                    const f32 x0 = pStroke[0][1], y0 = pStroke[0][2], x1 = pStroke[0][3], y1 = pStroke[1][0];
                    reach((x0 < x1 ? x0 : x1) - half, (y0 < y1 ? y0 : y1) - half, (x0 > x1 ? x0 : x1) + half, (y0 > y1 ? y0 : y1) + half);
                } else {
                    // At most half a turn of it; the letters' arcs lie inside the icon's face, so its whole circle does.
                    const f32 radius = pStroke[0][3] + half;
                    reach(pStroke[0][1] - radius, pStroke[0][2] - radius, pStroke[0][1] + radius, pStroke[0][2] + radius);
                }
            }
        }
        rBox[0] = rBox[0] < 0.0f ? 0.0f : rBox[0];
        rBox[1] = rBox[1] < 0.0f ? 0.0f : rBox[1];
        rBox[2] = rBox[2] > width ? width : rBox[2];
        rBox[3] = rBox[3] > height ? height : rBox[3];
        return rBox[2] > rBox[0] && rBox[3] > rBox[1];
    }
}  // namespace Ui
