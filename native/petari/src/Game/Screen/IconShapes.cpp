#include "Game/Screen/IconShapes.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/StringUtil.hpp"
#include <nebula_module.h>
#include <cstring>

namespace {
    using namespace IconShapes;
    typedef Ui::IconColour Rgba;
    typedef Ui::IconInk Canvas;

    Rgba rgba(u32 color) {
        const Rgba c = {(color >> 24 & 0xFF) / 255.0f, (color >> 16 & 0xFF) / 255.0f, (color >> 8 & 0xFF) / 255.0f,
                        (color & 0xFF) / 255.0f};
        return c;
    }

    // A circle (half width = half height = radius) or a rounded box, centred on (x, y).
    struct Shape {
        f32 mX;
        f32 mY;
        f32 mHalfWidth;
        f32 mHalfHeight;
        f32 mRadius;
    };

    // A plus-shaped pad: two rounded bars `mHalfHeight` from the centre (mX, mY) to each tip and `mHalfWidth` half wide.
    struct Cross {
        f32 mX;
        f32 mY;
        f32 mHalfHeight;
        f32 mHalfWidth;
        f32 mRadius;
    };

    // A kidney, the GameCube pad's X and Y: a bar with round ends (`mHalfWidth` x `mHalfHeight` its box, centred on (mX,
    // mY), lying or `mUpright`) with one long side dented by a large circle, on the side `mDent` (+1: below a lying bar,
    // right of an upright one; -1: the other). The dent is a
    // circle of 1.2 of the bar's half length that reaches 0.7 of its half width into it (font_text.hlsl icon_distance).
    struct Bean {
        f32 mX;
        f32 mY;
        f32 mHalfWidth;
        f32 mHalfHeight;
        f32 mDent;
        bool mUpright;
    };

    Ui::IconInk::Layer layerOf(const Shape& rShape) {
        return Ui::IconInk::box(rShape.mX, rShape.mY, rShape.mHalfWidth, rShape.mHalfHeight, rShape.mRadius, Rgba{});
    }

    Ui::IconInk::Layer layerOf(const Cross& rCross) {
        Ui::IconInk::Layer layer = Ui::IconInk::box(rCross.mX, rCross.mY, rCross.mHalfWidth, rCross.mHalfHeight, rCross.mRadius, Rgba{});
        layer.kind = Ui::IconInk::KindCross;
        return layer;
    }

    Ui::IconInk::Layer layerOf(const Bean& rBean) {
        Ui::IconInk::Layer layer = Ui::IconInk::box(rBean.mX, rBean.mY, rBean.mHalfWidth, rBean.mHalfHeight, 0.0f, Rgba{});
        layer.kind = Ui::IconInk::KindBean;
        layer.dent = rBean.mDent;
        layer.upright = rBean.mUpright ? 1.0f : 0.0f;
        return layer;
    }

    // `rShape` ringed `ring` wide in `rRing`, its face from `rTop` at its top to `rBottom` at its foot.
    template < typename Surface >
    void drawShape(Canvas& rCanvas, const Surface& rShape, const Rgba& rRing, f32 ring, const Rgba& rTop, const Rgba& rBottom) {
        Ui::IconInk::Layer layer = layerOf(rShape);
        layer.ring = ring;
        layer.edge = rRing;
        layer.top = rTop;
        layer.bottom = rBottom;
        rCanvas.add(layer);
    }

    // The shadow under a button, its edge two of the game's pixels soft.
    void drawShadow(Canvas& rCanvas, const Shape& rShape) {
        Ui::IconInk::Layer layer = layerOf(rShape);
        layer.soft = 2.0f;
        layer.edge = layer.top = layer.bottom = Rgba{0.0f, 0.0f, 0.0f, 0.4f};
        rCanvas.add(layer);
    }

    // A filled box (bars of a plus, lines of a menu), as drawShape without a ring.
    void drawBar(Canvas& rCanvas, f32 x, f32 y, f32 halfWidth, f32 halfHeight, const Rgba& rColor) {
        const f32 radius = halfWidth < halfHeight ? halfWidth : halfHeight;
        const Shape bar = {x, y, halfWidth, halfHeight, radius};
        drawShape(rCanvas, bar, rColor, 0.0f, rColor, rColor);
    }

    // A PlayStation face button's symbol (0 cross, 1 circle, 2 square, 3 triangle) in strokes, centred on (x, y): the
    // cross, circle and square by their box; the triangle raised toward its apex until its centre of mass is within a
    // fifteenth of its height of the middle (its box centred, it reads low: measured 2.5 px low at 4K, its mass 8.6).
    void drawPlayStationSymbol(Canvas& rCanvas, s32 symbol, f32 x, f32 y, f32 diameter, const Rgba& rInk) {
        const f32 stroke = diameter * 0.075f;
        const f32 arm = diameter * 0.165f;
        const Shape square = {x, y, diameter * 0.15f, diameter * 0.15f, diameter * 0.02f};
        const f32 side = diameter * 0.4f;
        const f32 rise = side * 0.866f;
        const f32 apex = y - rise * 0.6f;
        const f32 base = apex + rise;
        Ui::IconInk::Layer line = layerOf(square);
        line.outline = stroke * 0.5f;
        line.edge = line.top = line.bottom = rInk;
        switch (symbol) {
        case 0:
            rCanvas.addStrokes(stroke * 0.5f, rInk);
            rCanvas.segment(x - arm, y - arm, x + arm, y + arm);
            rCanvas.segment(x - arm, y + arm, x + arm, y - arm);
            break;
        case 1:
            line.halfWidth = line.halfHeight = line.radius = diameter * 0.155f;
            rCanvas.add(line);
            break;
        case 2:
            rCanvas.add(line);
            break;
        default:
            rCanvas.addStrokes(stroke * 0.5f, rInk);
            rCanvas.segment(x, apex, x - side * 0.5f, base);
            rCanvas.segment(x - side * 0.5f, base, x + side * 0.5f, base);
            rCanvas.segment(x + side * 0.5f, base, x, apex);
            break;
        }
    }

    // The buttons' names in letters of Nebula's own, sharp at any size: strokes of one width (cStrokeHalf of a capital
    // each side) with round ends, in a box one capital tall from the capitals' top (0) to their foot (1); a mark above a
    // capital or a cedilla under it outside the box. A segment is (x0, y0, x1, y1); an arc (centre, radius, its start
    // and end directions) turns clockwise on screen, half a turn at most. Codes are Unicode's (the capitals, digits and
    // marks keyboards print), and 1 to 5 the arrows up, down, left and right and Backspace's long arrow. The first twelve
    // are the controllers' (their pictures, and so a texture pack's names for them, stay as they are).
    struct Stroke {
        u8 mArc;
        f32 mA, mB, mC, mD, mE, mF, mG;
    };
    struct Letter {
        u16 mCode;
        f32 mAdvance;  // its ink's width
        s32 mFirst;
        s32 mCount;
    };
    const f32 cStrokeHalf = 0.095f;
    const f32 cLetterGap = 0.14f;
    const Stroke cStrokes[] = {
        {0, 0.42f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.745f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.1933f, 0.66f, 0.6467f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.34f, 0.095f, 0.0f, 0.0f, 0.0f},
        {1, 0.34f, 0.2875f, 0.1925f, 0.0f, -1.0f, 0.0f, 1.0f},
        {0, 0.34f, 0.48f, 0.095f, 0.48f, 0.0f, 0.0f, 0.0f},
        {0, 0.34f, 0.48f, 0.36f, 0.48f, 0.0f, 0.0f, 0.0f},
        {1, 0.36f, 0.6925f, 0.2125f, 0.0f, -1.0f, 0.0f, 1.0f},
        {0, 0.36f, 0.905f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.545f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.36f, 0.095f, 0.0f, 0.0f, 0.0f},
        {1, 0.36f, 0.2975f, 0.2025f, 0.0f, -1.0f, 0.0f, 1.0f},
        {0, 0.36f, 0.5f, 0.095f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.34f, 0.5f, 0.645f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.31f, 0.285f, 0.19f, 0.0f, 1.0f, -0.809f, -0.5878f},
        {1, 0.31f, 0.285f, 0.19f, -0.809f, -0.5878f, 0.9511f, -0.309f},
        {1, 0.31f, 0.69f, 0.215f, 0.0f, -1.0f, 0.809f, 0.5878f},
        {1, 0.31f, 0.69f, 0.215f, 0.809f, 0.5878f, -0.9511f, 0.309f},
        {0, 0.095f, 0.095f, 0.625f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.36f, 0.095f, 0.36f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.705f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.705f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.41f, 0.53f, 0.0f, 0.0f, 0.0f},
        {0, 0.725f, 0.095f, 0.41f, 0.53f, 0.0f, 0.0f, 0.0f},
        {0, 0.41f, 0.53f, 0.41f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.625f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.625f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.625f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.345f, 0.095f, 0.345f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.345f, 0.095f, 0.095f, 0.27f, 0.0f, 0.0f, 0.0f},
        {1, 0.335f, 0.31f, 0.215f, -0.9659f, -0.2588f, 0.4226f, -0.9063f},
        {1, 0.335f, 0.31f, 0.215f, 0.4226f, -0.9063f, 0.8192f, 0.5736f},
        {0, 0.5111f, 0.4333f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.55f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.3f, 0.29f, 0.195f, -0.9397f, -0.342f, 0.8192f, -0.5736f},
        {1, 0.3f, 0.29f, 0.195f, 0.8192f, -0.5736f, 0.0f, 1.0f},
        {1, 0.3f, 0.695f, 0.21f, 0.0f, -1.0f, 0.8192f, 0.5736f},
        {1, 0.3f, 0.695f, 0.21f, 0.8192f, 0.5736f, -0.9397f, 0.342f},
{1, 0.36f, 0.36f, 0.265f, -1.0f, 0.0f, 0.8192f, -0.5736f},
        {1, 0.36f, 0.64f, 0.265f, 0.8192f, 0.5736f, -1.0f, 0.0f},
        {0, 0.095f, 0.36f, 0.095f, 0.64f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.385f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.385f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.385f, 0.355f, 0.26f, 0.0f, -1.0f, 1.0f, 0.0f},
        {1, 0.385f, 0.645f, 0.26f, 1.0f, 0.0f, 0.0f, 1.0f},
        {0, 0.645f, 0.355f, 0.645f, 0.645f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.525f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.48f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.525f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.505f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.46f, 0.5f, 0.0f, 0.0f, 0.0f},
        {1, 0.38f, 0.38f, 0.285f, -1.0f, 0.0f, 0.866f, -0.5f},
        {1, 0.38f, 0.62f, 0.285f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.38f, 0.095f, 0.62f, 0.0f, 0.0f, 0.0f},
        {0, 0.665f, 0.62f, 0.665f, 0.53f, 0.0f, 0.0f, 0.0f},
        {0, 0.665f, 0.53f, 0.43f, 0.53f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.645f, 0.095f, 0.645f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.645f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.505f, 0.095f, 0.505f, 0.65f, 0.0f, 0.0f, 0.0f},
        {1, 0.3f, 0.65f, 0.205f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.625f, 0.095f, 0.095f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.3f, 0.43f, 0.625f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.095f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.46f, 0.68f, 0.0f, 0.0f, 0.0f},
        {0, 0.46f, 0.68f, 0.825f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.825f, 0.095f, 0.825f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.095f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.665f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.665f, 0.905f, 0.665f, 0.095f, 0.0f, 0.0f, 0.0f},
        {1, 0.4f, 0.4f, 0.305f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.4f, 0.6f, 0.305f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.4f, 0.095f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.705f, 0.4f, 0.705f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.36f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.545f, 0.36f, 0.545f, 0.0f, 0.0f, 0.0f},
        {1, 0.36f, 0.32f, 0.225f, 0.0f, -1.0f, 0.0f, 1.0f},
        {1, 0.4f, 0.4f, 0.305f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.4f, 0.6f, 0.305f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.4f, 0.095f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.705f, 0.4f, 0.705f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.48f, 0.66f, 0.705f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.63f, 0.0f, 0.0f, 0.0f},
        {0, 0.645f, 0.095f, 0.645f, 0.63f, 0.0f, 0.0f, 0.0f},
        {1, 0.37f, 0.63f, 0.275f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.4f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.4f, 0.905f, 0.705f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.3f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.3f, 0.905f, 0.52f, 0.32f, 0.0f, 0.0f, 0.0f},
        {0, 0.52f, 0.32f, 0.74f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.74f, 0.905f, 0.945f, 0.095f, 0.0f, 0.0f, 0.0f},
        {1, 0.34f, 0.34f, 0.245f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.34f, 0.66f, 0.245f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.34f, 0.095f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.585f, 0.34f, 0.585f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.47f, 0.095f, 0.095f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.66f, 0.585f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.47f, 0.095f, 0.47f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.53f, 0.095f, 0.14f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.14f, 0.095f, 0.12f, 0.45f, 0.0f, 0.0f, 0.0f},
        {0, 0.12f, 0.45f, 0.29f, 0.42f, 0.0f, 0.0f, 0.0f},
        {1, 0.29f, 0.66f, 0.245f, 0.0f, -1.0f, 0.0f, 1.0f},
        {1, 0.29f, 0.66f, 0.245f, 0.0f, 1.0f, -0.866f, 0.5f},
        {1, 0.32f, 0.66f, 0.225f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.32f, 0.66f, 0.225f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.6f, 0.66f, 0.505f, -1.0f, 0.0f, -0.3746f, -0.9272f},
        {0, 0.095f, 0.095f, 0.545f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.545f, 0.095f, 0.24f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.32f, 0.29f, 0.195f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.32f, 0.29f, 0.195f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.32f, 0.68f, 0.225f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.32f, 0.68f, 0.225f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.32f, 0.34f, 0.225f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.32f, 0.34f, 0.225f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.04f, 0.34f, 0.505f, 1.0f, 0.0f, 0.3746f, 0.9272f},
        {0, 0.091f, 0.905f, 0.099f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.121f, 0.865f, 0.129f, 0.865f, 0.0f, 0.0f, 0.0f},
        {0, 0.125f, 0.865f, 0.06f, 1.08f, 0.0f, 0.0f, 0.0f},
        {0, 0.121f, 0.42f, 0.129f, 0.42f, 0.0f, 0.0f, 0.0f},
        {0, 0.121f, 0.865f, 0.129f, 0.865f, 0.0f, 0.0f, 0.0f},
        {0, 0.125f, 0.865f, 0.06f, 1.08f, 0.0f, 0.0f, 0.0f},
        {0, 0.091f, 0.42f, 0.099f, 0.42f, 0.0f, 0.0f, 0.0f},
        {0, 0.091f, 0.905f, 0.099f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.34f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.34f, 0.0f, 0.0f, 0.0f},
        {0, 0.345f, 0.095f, 0.345f, 0.34f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.225f, 0.24f, 0.0f, 0.0f, 0.0f},
        {0, 0.225f, 0.095f, 0.095f, 0.24f, 0.0f, 0.0f, 0.0f},
        {0, 0.425f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.425f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.285f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.285f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.285f, 0.095f, 0.285f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.285f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.285f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.62f, 0.5f, 0.525f, -0.766f, 0.6428f, -0.766f, -0.6428f},
        {1, -0.28f, 0.5f, 0.525f, 0.766f, -0.6428f, 0.766f, 0.6428f},
        {0, 0.095f, 0.56f, 0.405f, 0.56f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.505f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.42f, 0.505f, 0.42f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.7f, 0.505f, 0.7f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.56f, 0.525f, 0.56f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.345f, 0.31f, 0.775f, 0.0f, 0.0f, 0.0f},
        {0, 0.28f, 0.28f, 0.28f, 0.72f, 0.0f, 0.0f, 0.0f},
        {0, 0.09f, 0.39f, 0.47f, 0.61f, 0.0f, 0.0f, 0.0f},
        {0, 0.09f, 0.61f, 0.47f, 0.39f, 0.0f, 0.0f, 0.0f},
        {0, 0.465f, 0.3f, 0.095f, 0.56f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.56f, 0.465f, 0.82f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.3f, 0.465f, 0.56f, 0.0f, 0.0f, 0.0f},
        {0, 0.465f, 0.56f, 0.095f, 0.82f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.42f, 0.28f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.28f, 0.095f, 0.465f, 0.42f, 0.0f, 0.0f, 0.0f},
        {1, 0.24f, 0.56f, 0.145f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.53f, 0.56f, 0.145f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.3f, 0.095f, 0.22f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.54f, 0.095f, 0.46f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.36f, 0.645f, 0.36f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.64f, 0.645f, 0.64f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.62f, 0.0f, 0.0f, 0.0f},
        {0, 0.091f, 0.905f, 0.099f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.091f, 0.095f, 0.099f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.38f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.31f, 0.285f, 0.19f, 0.0f, 1.0f, -0.809f, -0.5878f},
        {1, 0.31f, 0.285f, 0.19f, -0.809f, -0.5878f, 0.9511f, -0.309f},
        {1, 0.31f, 0.69f, 0.215f, 0.0f, -1.0f, 0.809f, 0.5878f},
        {1, 0.31f, 0.69f, 0.215f, 0.809f, 0.5878f, -0.9511f, 0.309f},
        {0, 0.31f, -0.02f, 0.31f, 1.02f, 0.0f, 0.0f, 0.0f},
        {1, 0.5f, 0.5f, 0.405f, 0.866f, 0.5f, -0.866f, -0.5f},
        {1, 0.5f, 0.5f, 0.405f, -0.866f, -0.5f, 0.866f, -0.5f},
        {1, 0.47f, 0.5f, 0.15f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.47f, 0.5f, 0.15f, -1.0f, 0.0f, 1.0f, 0.0f},
        {0, 0.62f, 0.35f, 0.62f, 0.62f, 0.0f, 0.0f, 0.0f},
        {1, 0.735f, 0.62f, 0.115f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.25f, 0.25f, 0.155f, -1.0f, 0.0f, 0.9397f, -0.342f},
        {1, 0.25f, 0.25f, 0.155f, 0.0f, 1.0f, -1.0f, 0.0f},
        {1, 0.25f, 0.5f, 0.155f, 0.0f, -1.0f, 0.0f, 1.0f},
        {1, 0.25f, 0.5f, 0.155f, 0.0f, 1.0f, 0.0f, -1.0f},
        {1, 0.25f, 0.75f, 0.155f, 1.0f, 0.0f, 0.0f, 1.0f},
        {1, 0.25f, 0.75f, 0.155f, -0.9397f, 0.342f, 0.9397f, -0.342f},
        {1, 0.25f, 0.75f, 0.155f, 0.9397f, -0.342f, 1.0f, 0.0f},
        {1, 0.2f, 0.25f, 0.105f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.2f, 0.25f, 0.105f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.2f, 0.27f, 0.105f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.2f, 0.27f, 0.105f, -1.0f, 0.0f, 1.0f, 0.0f},
        {0, 0.095f, 0.56f, 0.305f, 0.56f, 0.0f, 0.0f, 0.0f},
        {1, 0.2f, 0.27f, 0.105f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.2f, 0.27f, 0.105f, -1.0f, 0.0f, 1.0f, 0.0f},
        {0, 0.305f, 0.17f, 0.305f, 0.375f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.56f, 0.305f, 0.56f, 0.0f, 0.0f, 0.0f},
        {1, 0.1843f, 0.1705f, 0.1183f, -0.9659f, -0.2588f, 0.4226f, -0.9063f},
        {1, 0.1843f, 0.1705f, 0.1183f, 0.4226f, -0.9063f, 0.8192f, 0.5736f},
        {0, 0.2811f, 0.2383f, 0.05225f, 0.4978f, 0.0f, 0.0f, 0.0f},
        {0, 0.05225f, 0.4978f, 0.3025f, 0.4978f, 0.0f, 0.0f, 0.0f},
        {0, 0.091f, 0.2f, 0.099f, 0.2f, 0.0f, 0.0f, 0.0f},
        {0, 0.341f, 0.2f, 0.349f, 0.2f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.095f, 0.3f, 0.0f, 0.0f, 0.0f},
        {1, 0.3f, 0.3f, 0.205f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.3f, 0.3f, 0.205f, 1.0f, 0.0f, 0.0f, 1.0f},
        {0, 0.3f, 0.505f, 0.28f, 0.505f, 0.0f, 0.0f, 0.0f},
        {1, 0.3f, 0.7f, 0.205f, 0.0f, -1.0f, 0.0f, 1.0f},
        {0, 0.3f, 0.905f, 0.2f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.905f, 0.31f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.095f, 0.095f, 0.31f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.095f, 0.525f, 0.31f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.095f, 0.31f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.905f, 0.095f, 0.69f, 0.0f, 0.0f, 0.0f},
        {0, 0.31f, 0.905f, 0.525f, 0.69f, 0.0f, 0.0f, 0.0f},
        {0, 0.765f, 0.5f, 0.095f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.31f, 0.285f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.31f, 0.715f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.765f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.765f, 0.5f, 0.55f, 0.285f, 0.0f, 0.0f, 0.0f},
        {0, 0.765f, 0.5f, 0.55f, 0.715f, 0.0f, 0.0f, 0.0f},
        {0, 1.105f, 0.5f, 0.095f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.31f, 0.285f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.31f, 0.715f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.745f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.1933f, 0.66f, 0.6467f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.246f, -0.18f, 0.254f, -0.18f, 0.0f, 0.0f, 0.0f},
        {0, 0.586f, -0.18f, 0.594f, -0.18f, 0.0f, 0.0f, 0.0f},
        {1, 0.4f, 0.4f, 0.305f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.4f, 0.6f, 0.305f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.4f, 0.095f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.705f, 0.4f, 0.705f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.226f, -0.18f, 0.234f, -0.18f, 0.0f, 0.0f, 0.0f},
        {0, 0.566f, -0.18f, 0.574f, -0.18f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.63f, 0.0f, 0.0f, 0.0f},
        {0, 0.645f, 0.095f, 0.645f, 0.63f, 0.0f, 0.0f, 0.0f},
        {1, 0.37f, 0.63f, 0.275f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.196f, -0.18f, 0.204f, -0.18f, 0.0f, 0.0f, 0.0f},
        {0, 0.536f, -0.18f, 0.544f, -0.18f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.745f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.1933f, 0.66f, 0.6467f, 0.66f, 0.0f, 0.0f, 0.0f},
        {1, 0.42f, -0.3f, 0.09f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.42f, -0.3f, 0.09f, -1.0f, 0.0f, 1.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.525f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.48f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.525f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.23f, -0.1f, 0.41f, -0.3f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.525f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.5f, 0.48f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.525f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.39f, -0.1f, 0.21f, -0.3f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 0.095f, 0.745f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.1933f, 0.66f, 0.6467f, 0.66f, 0.0f, 0.0f, 0.0f},
        {0, 0.5f, -0.1f, 0.32f, -0.3f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.175f, -0.1f, -0.005f, -0.3f, 0.0f, 0.0f, 0.0f},
        {1, 0.4f, 0.4f, 0.305f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.4f, 0.6f, 0.305f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.4f, 0.095f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.705f, 0.4f, 0.705f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.48f, -0.1f, 0.3f, -0.3f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.63f, 0.0f, 0.0f, 0.0f},
        {0, 0.645f, 0.095f, 0.645f, 0.63f, 0.0f, 0.0f, 0.0f},
        {1, 0.37f, 0.63f, 0.275f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.45f, -0.1f, 0.27f, -0.3f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.095f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.665f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.665f, 0.905f, 0.665f, 0.095f, 0.0f, 0.0f, 0.0f},
        {1, 0.27f, -0.16f, 0.1f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.47f, -0.16f, 0.1f, 1.0f, 0.0f, -1.0f, 0.0f},
        {1, 0.36f, 0.36f, 0.265f, -1.0f, 0.0f, 0.8192f, -0.5736f},
        {1, 0.36f, 0.64f, 0.265f, 0.8192f, 0.5736f, -1.0f, 0.0f},
        {0, 0.095f, 0.36f, 0.095f, 0.64f, 0.0f, 0.0f, 0.0f},
        {0, 0.36f, 1.0f, 0.42f, 1.13f, 0.0f, 0.0f, 0.0f},
        {0, 0.42f, 1.13f, 0.29f, 1.24f, 0.0f, 0.0f, 0.0f},
        {1, 0.38f, 0.38f, 0.285f, -1.0f, 0.0f, 0.866f, -0.5f},
        {1, 0.38f, 0.62f, 0.285f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.38f, 0.095f, 0.62f, 0.0f, 0.0f, 0.0f},
        {0, 0.665f, 0.62f, 0.665f, 0.53f, 0.0f, 0.0f, 0.0f},
        {0, 0.665f, 0.53f, 0.43f, 0.53f, 0.0f, 0.0f, 0.0f},
        {1, 0.38f, -0.36f, 0.17f, 0.866f, 0.5f, -0.866f, 0.5f},
        {1, 0.31f, 0.285f, 0.19f, 0.0f, 1.0f, -0.809f, -0.5878f},
        {1, 0.31f, 0.285f, 0.19f, -0.809f, -0.5878f, 0.9511f, -0.309f},
        {1, 0.31f, 0.69f, 0.215f, 0.0f, -1.0f, 0.809f, 0.5878f},
        {1, 0.31f, 0.69f, 0.215f, 0.809f, 0.5878f, -0.9511f, 0.309f},
        {0, 0.31f, 1.0f, 0.37f, 1.13f, 0.0f, 0.0f, 0.0f},
        {0, 0.37f, 1.13f, 0.24f, 1.24f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.095f, 0.095f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.091f, -0.18f, 0.099f, -0.18f, 0.0f, 0.0f, 0.0f},
        {0, 0.095f, 0.905f, 0.5f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.24f, 0.62f, 0.52f, 0.62f, 0.0f, 0.0f, 0.0f},
        {0, 0.5f, 0.095f, 0.5f, 0.905f, 0.0f, 0.0f, 0.0f},
        {0, 0.5f, 0.095f, 0.985f, 0.095f, 0.0f, 0.0f, 0.0f},
        {0, 0.5f, 0.5f, 0.94f, 0.5f, 0.0f, 0.0f, 0.0f},
        {0, 0.5f, 0.905f, 0.985f, 0.905f, 0.0f, 0.0f, 0.0f},
        {1, 0.4f, 0.4f, 0.305f, -1.0f, 0.0f, 1.0f, 0.0f},
        {1, 0.4f, 0.6f, 0.305f, 1.0f, 0.0f, -1.0f, 0.0f},
        {0, 0.095f, 0.4f, 0.095f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.705f, 0.4f, 0.705f, 0.6f, 0.0f, 0.0f, 0.0f},
        {0, 0.72f, 0.02f, 0.08f, 0.98f, 0.0f, 0.0f, 0.0f},
    };
    const Letter cLetters[] = {
        {'A', 0.84f, 0, 3},   {'B', 0.6675f, 3, 7}, {'L', 0.64f, 10, 2}, {'R', 0.74f, 12, 5},
        {'S', 0.62f, 17, 4},  {'T', 0.72f, 21, 2},  {'X', 0.8f, 23, 2},  {'Y', 0.82f, 25, 3},
        {'Z', 0.72f, 28, 3},  {'1', 0.48f, 31, 2},  {'2', 0.645f, 33, 4}, {'3', 0.605f, 37, 4},
        {'C', 0.72f, 41, 3},
        {'D', 0.74f, 44, 6},
        {'E', 0.62f, 50, 4},
        {'F', 0.6f, 54, 3},
        {'G', 0.76f, 57, 5},
        {'H', 0.74f, 62, 3},
        {'I', 0.19f, 65, 1},
        {'J', 0.6f, 66, 2},
        {'K', 0.72f, 68, 3},
        {'M', 0.92f, 71, 4},
        {'N', 0.76f, 75, 3},
        {'O', 0.8f, 78, 4},
        {'P', 0.68f, 82, 4},
        {'Q', 0.8f, 86, 5},
        {'U', 0.74f, 91, 3},
        {'V', 0.8f, 94, 2},
        {'W', 1.04f, 96, 4},
        {'0', 0.68f, 100, 4},
        {'4', 0.68f, 104, 3},
        {'5', 0.63f, 107, 5},
        {'6', 0.64f, 112, 3},
        {'7', 0.64f, 115, 2},
        {'8', 0.64f, 117, 4},
        {'9', 0.64f, 121, 3},
        {'.', 0.19f, 124, 1},
        {',', 0.22f, 125, 2},
        {';', 0.22f, 127, 3},
        {':', 0.19f, 130, 2},
        {'\'', 0.19f, 132, 1},
        {'"', 0.44f, 133, 2},
        {'`', 0.32f, 135, 1},
        {0xB4, 0.32f, 136, 1},
        {'/', 0.52f, 137, 1},
        {'\\', 0.52f, 138, 1},
        {'[', 0.38f, 139, 3},
        {']', 0.38f, 142, 3},
        {'(', 0.34f, 145, 1},
        {')', 0.34f, 146, 1},
        {'-', 0.5f, 147, 1},
        {'_', 0.6f, 148, 1},
        {'=', 0.6f, 149, 2},
        {'+', 0.62f, 151, 2},
        {'*', 0.56f, 153, 3},
        {'<', 0.56f, 156, 2},
        {'>', 0.56f, 158, 2},
        {'^', 0.56f, 160, 2},
        {'~', 0.78f, 162, 2},
        {'#', 0.74f, 164, 4},
        {'!', 0.19f, 168, 2},
        {0xA1, 0.19f, 170, 2},
        {'$', 0.62f, 172, 5},
        {'@', 1.0f, 177, 6},
        {0xA7, 0.5f, 183, 7},
        {0xB0, 0.4f, 190, 2},
        {0xBA, 0.4f, 192, 3},
        {0xAA, 0.4f, 195, 4},
        {0xB2, 0.42f, 199, 4},
        {0xA8, 0.44f, 203, 2},
        {0xDF, 0.66f, 205, 6},
        {0x01, 0.62f, 211, 3},
        {0x02, 0.62f, 214, 3},
        {0x03, 0.86f, 217, 3},
        {0x04, 0.86f, 220, 3},
        {0x05, 1.2f, 223, 3},
        {0xC4, 0.84f, 226, 5},
        {0xD6, 0.8f, 231, 6},
        {0xDC, 0.74f, 237, 5},
        {0xC5, 0.84f, 242, 5},
        {0xC9, 0.62f, 247, 5},
        {0xC8, 0.62f, 252, 5},
        {0xC0, 0.84f, 257, 4},
        {0xCC, 0.19f, 261, 2},
        {0xD2, 0.8f, 263, 5},
        {0xD9, 0.74f, 268, 4},
        {0xD1, 0.76f, 272, 5},
        {0xC7, 0.72f, 277, 5},
        {0x11E, 0.76f, 282, 6},
        {0x15E, 0.62f, 288, 6},
        {0x130, 0.19f, 294, 2},
        {0xC6, 1.08f, 296, 6},
        {0xD8, 0.8f, 302, 5},
    };

    const Letter* findLetter(u16 code) {
        for (u32 i = 0; i < sizeof(cLetters) / sizeof(cLetters[0]); i++) {
            if (cLetters[i].mCode == code) {
                return &cLetters[i];
            }
        }
        return nullptr;
    }

    // A letter's strokes in the layer of strokes being made, its box's left and its capitals' top at (left, top).
    void addLetter(Canvas& rCanvas, const Letter& rLetter, f32 left, f32 top, f32 capital) {
        for (s32 i = rLetter.mFirst; i < rLetter.mFirst + rLetter.mCount; i++) {
            const Stroke& s = cStrokes[i];
            if (s.mArc == 0) {
                rCanvas.segment(left + s.mA * capital, top + s.mB * capital, left + s.mC * capital, top + s.mD * capital);
            } else {
                rCanvas.arc(left + s.mA * capital, top + s.mB * capital, s.mC * capital, s.mD, s.mE, s.mF, s.mG);
            }
        }
    }

    // `pText` (letters of cLetters) in `rInk`, its ink centred on (x, y), `capital` pixels tall.
    void drawText(Canvas& rCanvas, const char* pText, f32 x, f32 y, f32 capital, const Rgba& rInk) {
        MR::InlineVector< const Letter*, 8 > letters;
        f32 width = 0.0f;
        for (const char* p = pText; *p != 0; p++) {
            const Letter* const pLetter = findLetter(static_cast< u8 >(*p));
            if (pLetter != nullptr) {
                width += (letters.size() > 0 ? cLetterGap : 0.0f) + pLetter->mAdvance;
                letters.push_back(pLetter);
            }
        }
        f32 left = x - width * capital * 0.5f;
        const f32 top = y - capital * 0.5f;
        rCanvas.addStrokes(cStrokeHalf * capital, rInk);
        for (s32 i = 0; i < letters.size(); i++) {
            const Letter& rLetter = *letters[i];
            addLetter(rCanvas, rLetter, left, top, capital);
            left += (rLetter.mAdvance + cLetterGap) * capital;
        }
    }

    // The colours: Xbox's face buttons in theirs, its other buttons dark; the other styles' white with the window ink.
    const u32 cXboxFaces[4] = {0x5FA83CFF, NEBULA_RGBA(0xD8, 0x44, 0x3A, 0xFF), 0x3C78D8FF, 0xE6B422FF};
    const u32 cRing = 0x262A33FF;
    const u32 cDarkTop = 0x52555EFF;
    const u32 cDarkBottom = 0x2E3036FF;
    const u32 cWhiteTop = 0xFFFFFFFF;
    const u32 cWhiteBottom = NEBULA_RGBA(0xD3, 0xD9, 0xE6, 0xFF);
    const u32 cInk = 0x2B3045FF;
    const u32 cWhite = 0xFFFFFFFF;
    // The GameCube pad's face buttons: A green, B red, X and Y silver grey.
    const u32 cGameCubeA = 0x2EA65CFF;
    const u32 cGameCubeB = NEBULA_RGBA(0xCC, 0x33, 0x33, 0xFF);
    const u32 cGameCubeXY = NEBULA_RGBA(0xC4, 0xC9, 0xD1, 0xFF);
    const u32 cPadRim = 0x6A6E78FF;  // an inner ring on a dark button

    Rgba darkened(const Rgba& rColor) {
        const Rgba c = {rColor.r * 0.9f, rColor.g * 0.9f, rColor.b * 0.9f, rColor.a};
        return c;
    }

    // `rColor` a quarter of the way to white: the top of a lit face.
    Rgba lightened(const Rgba& rColor) {
        const Rgba c = {rColor.r + (1.0f - rColor.r) * 0.25f, rColor.g + (1.0f - rColor.g) * 0.25f, rColor.b + (1.0f - rColor.b) * 0.25f, 1.0f};
        return c;
    }

    // The icon of `glyph` at `place` in `style`, of `model`'s where that has its own, on the empty canvas; false
    // when the game's own shows (HOME, but for the Steam model's), or the model is another family's.
    bool paint(Canvas& rCanvas, s32 style, s32 glyph, s32 place, s32 look, s32 model) {
        static const char* const cNintendoFaces[4] = {"B", "A", "Y", "X"};
        static const char* const cXboxLetters[4] = {"A", "B", "X", "Y"};
        static const char* const cShoulders[3][2] = {{"LB", "RB"}, {"L", "R"}, {"L1", "R1"}};
        static const char* const cTriggers[3][2] = {{"LT", "RT"}, {"ZL", "ZR"}, {"L2", "R2"}};
        static const char* const cSticks[3][2] = {{"LS", "RS"}, {"L", "R"}, {"L3", "R3"}};
        static const char* const cGrips[3][4] = {{"L4", "R4", "L5", "R5"}, {"GL", "GR", "GL2", "GR2"}, {"LB", "RB", "L5", "R5"}};
        static const char* const cTrackpads[2] = {"LP", "RP"};
        // The GameCube pad's analog L and R are its triggers, its ZL and Z its shoulders.
        static const char* const cGameCubeShoulders[2] = {"ZL", "Z"};
        static const char* const cGameCubeTriggers[2] = {"L", "R"};
        const s32 family = style == NEBULA_ICON_STYLE_XBOX ? 0 : style == NEBULA_ICON_STYLE_NINTENDO ? 1 : 2;
        const bool xbox = family == 0;
        const bool sixaxis = model == NEBULA_ICON_MODEL_SIXAXIS;
        const bool gameCube = model == NEBULA_ICON_MODEL_GAMECUBE;
        const bool steam = model == NEBULA_ICON_MODEL_STEAM;
        const bool edge = model == NEBULA_ICON_MODEL_DUALSENSE_EDGE;
        if ((sixaxis && family != 2) || (edge && family != 2) || (gameCube && family != 1) || (steam && family != 0)) {
            return false;
        }
        const f32 width = rCanvas.icon().width;
        const f32 height = rCanvas.icon().height;
        const f32 side = width < height ? width : height;
        const f32 diameter = look == LookUp ? side * (39.0f / 48.0f) : look == LookPressed ? side * (36.0f / 40.0f) : side - 2.0f;
        const f32 cx = look == LookUp ? side * (4.0f / 48.0f) + diameter * 0.5f : width * 0.5f;
        const f32 cy = look == LookUp ? side * (4.0f / 48.0f) + diameter * 0.5f : height * 0.5f;
        const f32 ring = diameter * 0.07f;
        const Rgba ringColor = rgba(cRing);
        const Rgba ink = rgba(xbox ? cWhite : cInk);
        // Pressed, the face is lit from below and a little darker.
        const bool pressed = look == LookPressed;
        const Rgba lit = rgba(xbox ? cDarkTop : cWhiteTop);
        const Rgba shade = rgba(xbox ? cDarkBottom : cWhiteBottom);
        const Rgba faceTop = pressed ? darkened(shade) : lit;
        const Rgba faceBottom = pressed ? darkened(lit) : shade;
        if (look == LookUp) {
            // Its shadow, down and right.
            drawShadow(rCanvas, Shape{cx + diameter * 0.07f, cy + diameter * 0.07f, diameter * 0.5f, diameter * 0.5f, diameter * 0.5f});
        }
        const Shape circle = {cx, cy, diameter * 0.5f, diameter * 0.5f, diameter * 0.5f};
        const Shape pill = {cx, cy, diameter * 0.5f, diameter * 0.32f, diameter * 0.32f};
        const Shape box = {cx, cy, diameter * 0.46f, diameter * 0.4f, diameter * 0.16f};
        switch (glyph) {
        case NEBULA_ICON_FACE: {
            const s32 p = place & 3;
            if (gameCube) {
                // The pad's own shapes and colours by place (Nintendo's positional letters B, A, Y, X): A the large green round
                // button, B the small red one, Y a grey kidney lying and X one upright, each dented toward A.
                const Rgba fill = rgba(p == 1 ? cGameCubeA : p == 0 ? cGameCubeB : cGameCubeXY);
                const Rgba top = lightened(fill);
                const Rgba from = pressed ? darkened(fill) : top;
                const Rgba to = pressed ? darkened(top) : fill;
                const Rgba letter = rgba(p >= 2 ? cInk : cWhite);
                if (p >= 2) {
                    const bool upright = p == 3;
                    const f32 length = diameter * 0.48f;
                    const f32 across = diameter * 0.27f;
                    const Bean kidney = {cx, cy, upright ? across : length, upright ? length : across, upright ? -1.0f : 1.0f, upright};
                    drawShape(rCanvas, kidney, ringColor, ring, from, to);
                    // The letter sits clear of the dent.
                    drawText(rCanvas, cNintendoFaces[p], upright ? cx + diameter * 0.04f : cx, upright ? cy : cy - diameter * 0.04f, diameter * 0.36f, letter);
                } else {
                    const f32 radius = diameter * (p == 1 ? 0.5f : 0.4f);
                    const Shape button = {cx, cy, radius, radius, radius};
                    drawShape(rCanvas, button, ringColor, ring, from, to);
                    drawText(rCanvas, cNintendoFaces[p], cx, cy, radius * 0.92f, letter);
                }
            } else if (xbox) {
                // Y's letter dark on its yellow.
                const Rgba fill = rgba(cXboxFaces[p]);
                const Rgba top = {fill.r + (1.0f - fill.r) * 0.25f, fill.g + (1.0f - fill.g) * 0.25f, fill.b + (1.0f - fill.b) * 0.25f, 1.0f};
                drawShape(rCanvas, circle, ringColor, ring, pressed ? darkened(fill) : top, pressed ? darkened(top) : fill);
                drawText(rCanvas, cXboxLetters[p], cx, cy, diameter * 0.44f, rgba(p == 3 ? 0x3A3A3AFF : cWhite));
            } else {
                drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
                if (family == 1) {
                    drawText(rCanvas, cNintendoFaces[p], cx, cy, diameter * 0.46f, ink);
                } else {
                    drawPlayStationSymbol(rCanvas, p, cx, cy, diameter, ink);
                }
            }
            return true;
        }
        case NEBULA_ICON_SHOULDER:
            drawShape(rCanvas, pill, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, gameCube ? cGameCubeShoulders[place & 1] : cShoulders[family][place & 1], cx, cy, diameter * 0.3f, ink);
            return true;
        case NEBULA_ICON_TRIGGER:
            drawShape(rCanvas, box, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, gameCube ? cGameCubeTriggers[place & 1] : cTriggers[family][place & 1], cx, cy, diameter * 0.3f, ink);
            return true;
        case NEBULA_ICON_STICK: {
            // The stick's cap and its rim.
            drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
            const Shape rim = {cx, cy, diameter * 0.36f, diameter * 0.36f, diameter * 0.36f};
            drawShape(rCanvas, rim, rgba(xbox ? 0x6A6E78FF : 0xB8C0D0FF), ring * 0.7f, faceTop, faceBottom);
            // The GameCube pad's right stick is its C stick.
            drawText(rCanvas, gameCube && (place & 1) != 0 ? "C" : cSticks[family][place & 1], cx, cy, diameter * (family == 1 ? 0.32f : 0.24f), ink);
            return true;
        }
        case NEBULA_ICON_START:
            if (sixaxis || gameCube) {
                drawShape(rCanvas, pill, ringColor, ring, faceTop, faceBottom);
                drawText(rCanvas, "START", cx, cy, diameter * 0.17f, ink);
                return true;
            }
            if (family == 1) {
                // Plus: a round button with a plus sign.
                drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
                drawBar(rCanvas, cx, cy, diameter * 0.24f, diameter * 0.05f, ink);
                drawBar(rCanvas, cx, cy, diameter * 0.05f, diameter * 0.24f, ink);
                return true;
            }
            drawShape(rCanvas, family == 2 ? pill : circle, ringColor, ring, faceTop, faceBottom);
            // Three lines (Menu, Options).
            for (s32 line = -1; line <= 1; line++) {
                drawBar(rCanvas, cx, cy + line * diameter * 0.15f, diameter * 0.2f, diameter * 0.035f, ink);
            }
            return true;
        case NEBULA_ICON_BACK:
            if (sixaxis) {
                drawShape(rCanvas, pill, ringColor, ring, faceTop, faceBottom);
                drawText(rCanvas, "SELECT", cx, cy, diameter * 0.15f, ink);
                return true;
            }
            if (family == 1) {
                // Minus: a round button with a minus sign.
                drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
                drawBar(rCanvas, cx, cy, diameter * 0.24f, diameter * 0.05f, ink);
                return true;
            }
            drawShape(rCanvas, family == 2 ? pill : circle, ringColor, ring, faceTop, faceBottom);
            if (xbox) {
                // View: two windows, one over the other.
                const Shape back = {cx - diameter * 0.05f, cy - diameter * 0.05f, diameter * 0.15f, diameter * 0.12f, diameter * 0.03f};
                const Shape front = {cx + diameter * 0.06f, cy + diameter * 0.06f, diameter * 0.15f, diameter * 0.12f, diameter * 0.03f};
                drawShape(rCanvas, back, ink, diameter * 0.05f, faceBottom, faceBottom);
                drawShape(rCanvas, front, ink, diameter * 0.05f, faceTop, faceBottom);
            } else {
                // Share and Create: three short rays.
                for (s32 ray = -1; ray <= 1; ray++) {
                    drawBar(rCanvas, cx + ray * diameter * 0.14f, cy, diameter * 0.035f, diameter * 0.12f, ink);
                }
            }
            return true;
        case NEBULA_ICON_CAPTURE: {
            static const char* const cCaptures[3] = {"SHARE", "CAP", "PAD"};
            if (steam) {
                // Quick access: a round button with three dots.
                drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
                for (s32 dot = -1; dot <= 1; dot++) {
                    const Shape bead = {cx + dot * diameter * 0.2f, cy, diameter * 0.055f, diameter * 0.055f, diameter * 0.055f};
                    drawShape(rCanvas, bead, ink, 0.0f, ink, ink);
                }
                return true;
            }
            drawShape(rCanvas, pill, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, cCaptures[family], cx, cy, diameter * (family == 0 ? 0.17f : 0.26f), ink);
            return true;
        }
        case NEBULA_ICON_CHAT: {
            static const char* const cChats[3] = {"CHAT", "C", "MUTE"};
            drawShape(rCanvas, family == 1 ? circle : pill, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, cChats[family], cx, cy, diameter * (family == 1 ? 0.44f : 0.2f), ink);
            return true;
        }
        case NEBULA_ICON_HOME:
            // Only the Steam model draws HOME: its Steam button, a round button named in letters.
            if (!steam) {
                return false;
            }
            drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, "STEAM", cx, cy, diameter * 0.16f, ink);
            return true;
        case NEBULA_ICON_GRIP:
            if (steam || edge) {
                // A back button, tall and narrow: the Steam controllers' L4 R4 L5 R5, the Edge's paddles; the Edge's Fn buttons
                // (4 left, 5 right) lie flat, FN over the side.
                if (edge && place >= 4) {
                    drawShape(rCanvas, box, ringColor, ring, faceTop, faceBottom);
                    drawText(rCanvas, "FN", cx, cy - diameter * 0.1f, diameter * 0.3f, ink);
                    drawText(rCanvas, (place & 1) != 0 ? "R" : "L", cx, cy + diameter * 0.22f, diameter * 0.18f, ink);
                    return true;
                }
                const Shape paddle = {cx, cy, diameter * 0.26f, diameter * 0.5f, diameter * 0.22f};
                drawShape(rCanvas, paddle, ringColor, ring, faceTop, faceBottom);
                if (steam) {
                    drawText(rCanvas, cGrips[0][place & 3], cx, cy, diameter * 0.26f, ink);
                } else {
                    // The Edge's paddle: the side, and two grooves.
                    drawText(rCanvas, (place & 1) != 0 ? "R" : "L", cx, cy - diameter * 0.14f, diameter * 0.3f, ink);
                    drawBar(rCanvas, cx, cy + diameter * 0.14f, diameter * 0.1f, diameter * 0.025f, ink);
                    drawBar(rCanvas, cx, cy + diameter * 0.26f, diameter * 0.1f, diameter * 0.025f, ink);
                }
                return true;
            }
            drawShape(rCanvas, box, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, cGrips[family][place & 3], cx, cy, diameter * 0.26f, ink);
            return true;
        case NEBULA_ICON_TRACKPAD:
            if (steam) {
                // A round pad with an inner ring, the side in its middle.
                drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
                const Shape inner = {cx, cy, diameter * 0.34f, diameter * 0.34f, diameter * 0.34f};
                drawShape(rCanvas, inner, rgba(cPadRim), ring * 0.7f, faceTop, faceBottom);
                drawText(rCanvas, cTrackpads[place & 1], cx, cy, diameter * 0.26f, ink);
                return true;
            }
            drawShape(rCanvas, box, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, cTrackpads[place & 1], cx, cy, diameter * 0.3f, ink);
            return true;
        case NEBULA_ICON_DPAD: {
            // The cross, the direction pressed filled with ink from the centre's edge to the tip.
            const f32 arm = diameter * 0.5f;
            const f32 half = diameter * 0.18f;
            const Cross cross = {cx, cy, arm, half, diameter * 0.05f};
            drawShape(rCanvas, cross, ringColor, ring, faceTop, faceBottom);
            const s32 p = place & 3;
            const f32 dx = p == 2 ? -1.0f : p == 3 ? 1.0f : 0.0f;
            const f32 dy = p == 0 ? -1.0f : p == 1 ? 1.0f : 0.0f;
            const f32 inset = ring * 1.5f;
            const f32 length = (arm - half - inset) * 0.5f;
            const f32 middle = half + length;
            const f32 across = half - inset;
            const Shape pressedArm = {cx + dx * middle, cy + dy * middle, dx != 0.0f ? length : across, dx != 0.0f ? across : length,
                                      diameter * 0.03f};
            drawShape(rCanvas, pressedArm, ink, 0.0f, ink, ink);
            return true;
        }
        case NEBULA_ICON_STICK_AXIS: {
            // The stick's cap, the way it is pushed, and which stick.
            static const char* const cArrows[4] = {"\x01", "\x02", "\x03", "\x04"};
            drawShape(rCanvas, circle, ringColor, ring, faceTop, faceBottom);
            drawText(rCanvas, cArrows[place & 3], cx, cy - diameter * 0.1f, diameter * 0.3f, ink);
            drawText(rCanvas, (place & 4) != 0 ? "R" : "L", cx, cy + diameter * 0.24f, diameter * 0.18f, ink);
            return true;
        }
        default:
            return false;
        }
    }

    // The keyboard's icons: a keycap for each key (NEBULA_KEY_*) in the icons' look (the window's ink round it, a face
    // lit from above), its side showing beneath its face as a key's does; its legend in the icons' letters (words on a
    // wide key, two lines where a keyboard prints two, the side of a key that has one of each as a small L or R); a mouse
    // for each mouse button, the button in the menu's blue (its side buttons drawn on theirs alone). The Control Pad:
    // its four keys as a keyboard's arrows sit.
    enum { KeySquare, KeyWide, KeyMouse };
    const u32 cKeySideTop = 0xBDC6D6FF;
    const u32 cKeySideBottom = NEBULA_RGBA(0x8F, 0x9A, 0xB0, 0xFF);
    const u32 cKeyEdge = 0xB4BDCDFF;
    const u32 cKeyAccentTop = 0x5D9CF2FF;
    const u32 cKeyAccentBottom = 0x2F6FD0FF;  // the menu's blue (NebulaSettingsMenu cAccent)
    const f32 cSpaceAdvance = 0.32f;

    // A line of a legend: codes of cLetters (' ' a space), its capitals' size against the legend's.
    struct KeyLine {
        MR::InlineVector< u16, 8 > mCodes;
        f32 mScale;
    };
    struct KeyLegend {
        s32 mShape;
        KeyLine mLine[2];
        s32 mLineCount;
        u16 mTag;  // L or R: the key of a pair (Shift, Ctrl, Alt, Windows) on that side
    };

    void setLine(KeyLine& rLine, const char* pText, f32 scale) {
        rLine.mCodes.clear();
        rLine.mScale = scale;
        for (const char* p = pText; *p != 0; p++) {
            rLine.mCodes.push_back(static_cast< u8 >(*p));
        }
    }

    // The named keys' legends, Space to the right Windows key (NEBULA_KEY_SPACE on): codes 1 to 4 are the arrows up,
    // down, left and right, 5 Backspace's long arrow.
    struct NamedKey {
        u8 mShape;
        const char* mTop;
        const char* mBottom;  // a second line, as large
        char mTag;
    };
    const NamedKey cNamedKeys[NEBULA_KEY_LAYOUT_FIRST - NEBULA_KEY_SPACE] = {
        {KeyWide, "SPACE", nullptr, 0}, {KeyWide, "ENTER", nullptr, 0}, {KeyWide, "TAB", nullptr, 0},
        {KeyWide, "\x05", nullptr, 0},  {KeyWide, "ESC", nullptr, 0},   {KeyWide, "SHIFT", nullptr, 0},
        {KeyWide, "SHIFT", nullptr, 'L'}, {KeyWide, "SHIFT", nullptr, 'R'}, {KeyWide, "CTRL", nullptr, 0},
        {KeyWide, "CTRL", nullptr, 'L'}, {KeyWide, "CTRL", nullptr, 'R'}, {KeyWide, "ALT", nullptr, 0},
        {KeyWide, "ALT", nullptr, 'L'}, {KeyWide, "ALT", nullptr, 'R'}, {KeySquare, "\x01", nullptr, 0},
        {KeySquare, "\x02", nullptr, 0}, {KeySquare, "\x03", nullptr, 0}, {KeySquare, "\x04", nullptr, 0},
        {KeyWide, "INS", nullptr, 0},   {KeyWide, "DEL", nullptr, 0},   {KeyWide, "HOME", nullptr, 0},
        {KeyWide, "END", nullptr, 0},   {KeyWide, "PG UP", nullptr, 0}, {KeyWide, "PG DN", nullptr, 0},
        {KeyWide, "CAPS", nullptr, 0},  {KeyWide, "NUM", "LOCK", 0},    {KeyWide, "SCR", "LOCK", 0},
        {KeyWide, "PAUSE", nullptr, 0}, {KeyWide, "PRT SC", nullptr, 0}, {KeyWide, "MENU", nullptr, 0},
        {KeyWide, "WIN", nullptr, 'L'}, {KeyWide, "WIN", nullptr, 'R'},
    };
    // What the layout keys print on a US keyboard (; = , - . / ` [ \ ] ', the ISO key's \), and OEM 8, which a US
    // keyboard lacks, as a UK one prints it.
    const u8 cUsLayout[NEBULA_KEY_LAYOUT_KEYS] = {';', '=', ',', '-', '.', '/', '`', '[', '\\', ']', '\'', '`', '\\'};

    // Key `slot`'s legend; `layout`: what the layout keys print (NebulaButtonIcons::layout; 0 or a character the icons'
    // letters lack: the US legend); `name`: a named cell's key's name.
    void keyLegend(KeyLegend& k, s32 slot, const u16* pLayout, const char* pName) {
        k.mShape = KeySquare;
        k.mLineCount = 1;
        k.mTag = 0;
        k.mLine[0].mCodes.clear();
        k.mLine[0].mScale = 1.0f;
        k.mLine[1].mCodes.clear();
        k.mLine[1].mScale = 0.0f;
        char text[8] = {0};  // one key's letter, digit or F number
        if (slot >= cKeyNamed) {
            const char* pText = pName != nullptr ? pName : "";
            k.mShape = strlen(pText) > 2 ? KeyWide : KeySquare;
            setLine(k.mLine[0], pText, 1.0f);
        } else if (slot < NEBULA_KEY_0) {
            text[0] = static_cast< char >('A' + slot);
            setLine(k.mLine[0], text, 1.0f);
        } else if (slot < NEBULA_KEY_F1) {
            text[0] = static_cast< char >('0' + slot - NEBULA_KEY_0);
            setLine(k.mLine[0], text, 1.0f);
        } else if (slot < NEBULA_KEY_NUM0) {
            nebula_snprintf(text, sizeof(text), "F%d", static_cast< int >(slot - NEBULA_KEY_F1 + 1));
            setLine(k.mLine[0], text, 1.0f);
        } else if (slot <= NEBULA_KEY_NUM_DECIMAL) {
            // The number pad's: NUM over its own legend.
            text[0] = slot < NEBULA_KEY_NUM_ADD ? static_cast< char >('0' + slot - NEBULA_KEY_NUM0) : "+-*/."[slot - NEBULA_KEY_NUM_ADD];
            setLine(k.mLine[0], "NUM", 0.46f);
            setLine(k.mLine[1], text, 1.0f);
            k.mLineCount = 2;
        } else if (slot < NEBULA_KEY_LAYOUT_FIRST) {
            const NamedKey& rNamed = cNamedKeys[slot - NEBULA_KEY_SPACE];
            k.mShape = rNamed.mShape;
            setLine(k.mLine[0], rNamed.mTop, 1.0f);
            if (rNamed.mBottom != nullptr) {
                setLine(k.mLine[1], rNamed.mBottom, 1.0f);
                k.mLineCount = 2;
            }
            k.mTag = static_cast< u8 >(rNamed.mTag);
        } else if (slot < NEBULA_KEY_MOUSE_LEFT) {
            const s32 index = slot - NEBULA_KEY_LAYOUT_FIRST;
            const u16 printed = pLayout != nullptr ? pLayout[index] : 0;
            const u16 code = printed != 0 && findLetter(printed) != nullptr ? printed : cUsLayout[index];
            if (code != 0) {
                k.mLine[0].mCodes.push_back(code);
            }
        } else if (slot < NEBULA_KEY_OTHER) {
            k.mShape = KeyMouse;
            k.mLineCount = 0;
        } else {
            k.mLineCount = 0;  // any other key: a key, unnamed
        }
    }

    // A line's width and its ink's top and foot, in capitals (an accented capital's mark above, a cedilla below).
    void lineExtent(const KeyLine& rLine, f32* pWidth, f32* pTop, f32* pFoot) {
        f32 width = 0.0f;
        f32 top = 0.0f;
        f32 foot = 1.0f;
        for (s32 i = 0; i < rLine.mCodes.size(); i++) {
            const Letter* pLetter = rLine.mCodes[i] == ' ' ? nullptr : findLetter(rLine.mCodes[i]);
            width +=(i > 0 ? cLetterGap : 0.0f) + (pLetter != nullptr ? pLetter->mAdvance : cSpaceAdvance);
            for (s32 s = 0; pLetter != nullptr && s < pLetter->mCount; s++) {
                const Stroke& rStroke = cStrokes[pLetter->mFirst + s];
                f32 low;
                f32 high;
                if (rStroke.mArc == 0) {
                    low = rStroke.mB < rStroke.mD ? rStroke.mB : rStroke.mD;
                    high = rStroke.mB < rStroke.mD ? rStroke.mD : rStroke.mB;
                } else {
                    // Its ends, and its top and foot where it turns through them (clockwise from (mD, mE) to (mF, mG)).
                    const f32 a = rStroke.mB + rStroke.mC * rStroke.mE;
                    const f32 b = rStroke.mB + rStroke.mC * rStroke.mG;
                    low = rStroke.mD <= 0.0f && rStroke.mF >= 0.0f ? rStroke.mB - rStroke.mC : (a < b ? a : b);
                    high = rStroke.mD >= 0.0f && rStroke.mF <= 0.0f ? rStroke.mB + rStroke.mC : (a < b ? b : a);
                }
                top = low - cStrokeHalf < top ? low - cStrokeHalf : top;
                foot = high + cStrokeHalf > foot ? high + cStrokeHalf : foot;
            }
        }
        *pWidth = width;
        *pTop = top;
        *pFoot = foot;
    }

    // A line's letters in `rInk`, its ink's middle at `x`, its capitals' top at `top`, `capital` pixels tall.
    void drawLine(Canvas& rCanvas, const KeyLine& rLine, f32 x, f32 top, f32 capital, const Rgba& rInk) {
        f32 width, inkTop, inkFoot;
        lineExtent(rLine, &width, &inkTop, &inkFoot);
        f32 left = x - width * capital * 0.5f;
        rCanvas.addStrokes(cStrokeHalf * capital, rInk);
        for (s32 i = 0; i < rLine.mCodes.size(); i++) {
            const Letter* pLetter = rLine.mCodes[i] == ' ' ? nullptr : findLetter(rLine.mCodes[i]);
            if (pLetter == nullptr) {
                left += (cSpaceAdvance + cLetterGap) * capital;
                continue;
            }
            addLetter(rCanvas, *pLetter, left, top, capital);
            left += (pLetter->mAdvance + cLetterGap) * capital;
        }
    }

    // A legend in the face (its middle (x, y), `halfWidth` x `halfHeight`): as large as its lines fit with a margin all
    // round, a single letter no larger than a key's own, a tag to the left of the rest.
    void drawLegend(Canvas& rCanvas, const KeyLegend& rLegend, f32 x, f32 y, f32 halfWidth, f32 halfHeight, const Rgba& rInk) {
        if (rLegend.mLineCount == 0) {
            return;
        }
        f32 widths[2] = {0.0f, 0.0f};
        f32 tops[2] = {0.0f, 0.0f};
        f32 feet[2] = {1.0f, 1.0f};
        f32 height = 0.0f;
        f32 widest = 0.0f;
        const f32 lineGap = 0.3f;
        for (s32 i = 0; i < rLegend.mLineCount; i++) {
            lineExtent(rLegend.mLine[i], &widths[i], &tops[i], &feet[i]);
            const f32 scale = rLegend.mLine[i].mScale;
            height += (feet[i] - tops[i]) * scale + (i > 0 ? lineGap : 0.0f);
            widest = widths[i] * scale > widest ? widths[i] * scale : widest;
        }
        // The tag's room on the left: its letter at half the legend's size.
        KeyLine tag;
        tag.mScale = 0.5f;
        if (rLegend.mTag != 0) {
            tag.mCodes.push_back(rLegend.mTag);
        }
        f32 tagWidth = 0.0f, tagTop = 0.0f, tagFoot = 1.0f;
        if (tag.mCodes.size() != 0) {
            lineExtent(tag, &tagWidth, &tagTop, &tagFoot);
        }
        const f32 room = tag.mCodes.size() != 0 ? (tagWidth * tag.mScale + 0.55f) : 0.0f;
        const f32 single = rLegend.mLineCount == 1 && rLegend.mLine[0].mCodes.size() == 1 ? 0.56f : 0.6f;
        f32 capital = halfHeight * 2.0f * single / height;
        const f32 byWidth = halfWidth * 2.0f * 0.82f / (widest + room);
        capital = byWidth < capital ? byWidth : capital;
        const f32 shift = room * capital * 0.5f;
        f32 top = y - height * capital * 0.5f;
        for (s32 i = 0; i < rLegend.mLineCount; i++) {
            const f32 lineCapital = capital * rLegend.mLine[i].mScale;
            drawLine(rCanvas, rLegend.mLine[i], x + shift, top - tops[i] * lineCapital, lineCapital, rInk);
            top += (feet[i] - tops[i]) * lineCapital + lineGap * capital;
        }
        if (tag.mCodes.size() != 0) {
            const f32 tagCapital = capital * tag.mScale;
            const f32 centre = x + shift - widest * capital * 0.5f - 0.55f * capital * 0.5f - tagWidth * tagCapital * 0.5f;
            drawLine(rCanvas, tag, centre, y - tagCapital * 0.5f, tagCapital, rInk);
        }
    }

    // A keycap `halfWidth` x `halfHeight` from its middle (x, y), `unit` the size its ring and edges are drawn for: its
    // body ringed in the window's ink, the side below its face; pressed, the face sits down in it. Returns the face.
    Shape drawKeyCap(Canvas& rCanvas, f32 x, f32 y, f32 halfWidth, f32 halfHeight, f32 unit, bool pressed) {
        const f32 ring = unit * 0.06f;
        const f32 smaller = halfWidth < halfHeight ? halfWidth : halfHeight;
        const Shape body = {x, y, halfWidth, halfHeight, smaller * 0.45f};
        drawShape(rCanvas, body, rgba(cRing), ring, rgba(cKeySideTop), rgba(cKeySideBottom));
        const f32 inset = unit * 0.04f;
        const f32 front = pressed ? inset : unit * 0.07f;  // the side showing beneath the face
        const Shape face = {x, y - (front - inset) * 0.5f, halfWidth - ring - inset, halfHeight - ring - (inset + front) * 0.5f,
                            smaller * 0.36f};
        const Rgba top = rgba(cWhiteTop);
        const Rgba bottom = rgba(cWhiteBottom);
        drawShape(rCanvas, face, rgba(cKeyEdge), unit * 0.014f, pressed ? darkened(bottom) : top, pressed ? darkened(top) : bottom);
        return face;
    }

    // A mouse, `unit` its cell's size, with `button` (NEBULA_KEY_MOUSE_*) in the menu's blue.
    void drawMouse(Canvas& rCanvas, f32 x, f32 y, f32 unit, s32 button, bool pressed) {
        const f32 ring = unit * 0.06f;
        const f32 halfWidth = unit * 0.27f;
        const f32 halfHeight = unit * 0.42f;
        const Rgba ink = rgba(cRing);
        const Rgba faceTop = pressed ? darkened(rgba(cWhiteBottom)) : rgba(cWhiteTop);
        const Rgba faceBottom = pressed ? darkened(rgba(cWhiteTop)) : rgba(cWhiteBottom);
        const Rgba accentTop = rgba(cKeyAccentTop);
        const Rgba accentBottom = rgba(cKeyAccentBottom);
        // Its side buttons (forward over back, standing out from its left side) on their own icons only.
        for (s32 i = 0; i < 2 && (button == NEBULA_KEY_MOUSE_BACK || button == NEBULA_KEY_MOUSE_FORWARD); i++) {
            const bool lit = button == (i == 0 ? NEBULA_KEY_MOUSE_FORWARD : NEBULA_KEY_MOUSE_BACK);
            const Shape side = {x - halfWidth - unit * 0.035f, y + unit * (i == 0 ? -0.04f : 0.16f), unit * 0.095f, unit * 0.075f,
                                unit * 0.06f};
            drawShape(rCanvas, side, ink, ring * 0.6f, lit ? accentTop : faceTop, lit ? accentBottom : faceBottom);
        }
        const Shape body = {x, y, halfWidth, halfHeight, halfWidth};
        drawShape(rCanvas, body, ink, ring, faceTop, faceBottom);
        // Its buttons: the top above `split`, halved; the lit one filled in the blue.
        const f32 split = y - unit * 0.05f;
        const bool left = button == NEBULA_KEY_MOUSE_LEFT;
        const bool right = button == NEBULA_KEY_MOUSE_RIGHT;
        if (left || right) {
            Ui::IconInk::Layer lit = layerOf(body);
            lit.ring = ring;
            lit.edge = Rgba{0.0f, 0.0f, 0.0f, 0.0f};
            // The blue runs from the mouse's top to `split`; past it, it is cut off.
            lit.top = accentTop;
            const f32 share = (halfHeight * 2.0f) / (split - (y - halfHeight));
            lit.bottom = Rgba{accentTop.r + (accentBottom.r - accentTop.r) * share, accentTop.g + (accentBottom.g - accentTop.g) * share,
                              accentTop.b + (accentBottom.b - accentTop.b) * share, 1.0f};
            lit.clip[left ? 2 : 0] = x;
            lit.clip[3] = split;
            rCanvas.add(lit);
        }
        // The lines between the buttons and under them, from the ring, which is the same ink.
        const f32 line = unit * 0.017f;
        const f32 top = y - halfHeight + ring * 0.5f;
        rCanvas.add(Ui::IconInk::box(x, (top + split) * 0.5f, line, (split - top) * 0.5f, 0.0f, ink));
        rCanvas.add(Ui::IconInk::box(x, split, halfWidth - ring * 0.5f, line, 0.0f, ink));
        // The wheel.
        const bool wheel = button == NEBULA_KEY_MOUSE_MIDDLE;
        const Shape roll = {x, y - unit * 0.22f, unit * 0.068f, unit * 0.11f, unit * 0.068f};
        drawShape(rCanvas, roll, ink, ring * 0.5f, wheel ? accentTop : rgba(NEBULA_RGBA(0x9A, 0xA3, 0xB5, 0xFF)), wheel ? accentBottom : rgba(0x7A8396FF));
    }

    // The Control Pad's four keys (`pPadKeys`: up, down, left, right; NEBULA_KEYS or more: none), small keycaps as a
    // keyboard's arrows sit, each with its legend where it is one letter or picture.
    void drawPadKeys(Canvas& rCanvas, f32 x, f32 y, f32 unit, const u8* pPadKeys, const u16* pLayout) {
        const f32 half = unit * 0.155f;
        const f32 step = half * 2.0f + unit * 0.025f;
        const f32 places[4][2] = {{x, y - step * 0.5f}, {x, y + step * 0.5f}, {x - step, y + step * 0.5f}, {x + step, y + step * 0.5f}};
        for (s32 i = 0; i < 4; i++) {
            const Shape face = drawKeyCap(rCanvas, places[i][0], places[i][1], half, half, unit * 0.5f, false);
            if (pPadKeys[i] >= NEBULA_KEYS) {
                continue;
            }
            KeyLegend legend;
            keyLegend(legend, pPadKeys[i], pLayout, nullptr);
            if (legend.mShape != KeySquare || legend.mLineCount != 1 || legend.mLine[0].mCodes.size() != 1) {
                continue;  // a word does not fit: the key shows alone
            }
            drawLegend(rCanvas, legend, face.mX, face.mY, face.mHalfWidth, face.mHalfHeight, rgba(cInk));
        }
    }

    // Key `slot`'s icon (or the Control Pad's, cKeyPad; a named cell's with its key's `name`) in `look` on the empty
    // canvas; a named cell without a name stays empty.
    void paintKey(Canvas& rCanvas, s32 slot, s32 look, const u16* pLayout, const u8* pPadKeys, const char* pName) {
        const f32 width = rCanvas.icon().width;
        const f32 height = rCanvas.icon().height;
        const f32 side = width < height ? width : height;
        // As the other icons: in text the cell less a pixel each side; the A bubble's up (39 of 48 at (4, 4), its shadow
        // down and right) and pressed (36 of 40).
        const f32 unit = look == LookUp ? side * (39.0f / 48.0f) : look == LookPressed ? side * (36.0f / 40.0f) : side - 2.0f;
        const f32 x = look == LookUp ? side * (4.0f / 48.0f) + unit * 0.5f : width * 0.5f;
        const f32 y = look == LookUp ? side * (4.0f / 48.0f) + unit * 0.5f : height * 0.5f;
        const bool pressed = look == LookPressed;
        if (slot == cKeyPad) {
            drawPadKeys(rCanvas, x, y, unit, pPadKeys, pLayout);
            return;
        }
        if (slot >= cKeyNamed && (pName == nullptr || pName[0] == 0)) {
            return;
        }
        KeyLegend legend;
        keyLegend(legend, slot, pLayout, pName);
        const f32 halfWidth = unit * (legend.mShape == KeyWide ? 0.5f : 0.46f);
        const f32 halfHeight = unit * (legend.mShape == KeyWide ? 0.34f : 0.46f);
        if (look == LookUp) {
            const Shape shadow = legend.mShape == KeyMouse
                                     ? Shape{x + unit * 0.07f, y + unit * 0.07f, unit * 0.27f, unit * 0.42f, unit * 0.27f}
                                     : Shape{x + unit * 0.07f, y + unit * 0.07f, halfWidth, halfHeight, unit * 0.16f};
            drawShadow(rCanvas, shadow);
        }
        if (legend.mShape == KeyMouse) {
            drawMouse(rCanvas, x, y, unit, slot, pressed);
            return;
        }
        const Shape face = drawKeyCap(rCanvas, x, y, halfWidth, halfHeight, unit, pressed);
        drawLegend(rCanvas, legend, face.mX, face.mY, face.mHalfWidth, face.mHalfHeight, rgba(cInk));
    }
}  // namespace

namespace IconShapes {
    bool button(Ui::IconInk& rInk, s32 style, s32 glyph, s32 place, s32 look, s32 model) {
        if (paint(rInk, style, glyph, place, look, model)) {
            return true;
        }
        rInk.clear();  // the bubble's shadow, drawn before the icon was found to be none
        return false;
    }

    void key(Ui::IconInk& rInk, s32 slot, s32 look, const u16* pLayout, const u8* pPadKeys, const char* pName) {
        paintKey(rInk, slot, look, pLayout, pPadKeys, pName);
    }

    void comet(Ui::IconInk& rInk, s32 cometId) {
        const f32 m = cMarkSize * 0.5f;
        const Rgba white = rgba(0xFFFFFFFF);
        const Rgba black = rgba(0x101010FF);
        drawShape(rInk, Shape{m, m, 11.5f, 11.5f, 11.5f}, white, 1.25f, black, black);
        switch (cometId) {
        case 0: {
            Ui::IconInk::Layer face = Ui::IconInk::box(m, m, 6.0f, 6.0f, 6.0f, white);
            face.outline = 0.9f;
            rInk.add(face);
            rInk.addStrokes(0.9f, white);
            rInk.segment(m, m, m, m - 4.0f);
            rInk.segment(m, m, m + 2.8f, m + 1.6f);
            break;
        }
        case 1: {
            Ui::IconInk::Layer runner = Ui::IconInk::box(m + 2.6f, m, 4.2f, 4.2f, 4.2f, white);
            runner.outline = 0.9f;
            rInk.add(runner);
            rInk.add(Ui::IconInk::box(m - 2.6f, m, 4.8f, 4.8f, 4.8f, white));
            break;
        }
        case 2:
            rInk.addStrokes(1.6f, white);
            rInk.segment(m, m - 6.0f, m, m + 1.2f);
            rInk.segment(m, m + 5.9f, m, m + 5.9f);
            break;
        case 3:
            rInk.addStrokes(1.3f, white);
            rInk.segment(m - 5.0f, m - 5.0f, m, m);
            rInk.segment(m, m, m - 5.0f, m + 5.0f);
            rInk.segment(m + 0.8f, m - 5.0f, m + 5.8f, m);
            rInk.segment(m + 5.8f, m, m + 0.8f, m + 5.0f);
            break;
        default: {
            Ui::IconInk::Layer rim = Ui::IconInk::box(m, m, 4.6f, 6.4f, 4.6f, white);
            rim.outline = 1.0f;
            rInk.add(rim);
            rInk.addStrokes(1.1f, white);
            rInk.segment(m, m - 2.8f, m, m + 2.8f);
            break;
        }
        }
    }

    void pointer(Ui::IconInk& rInk) {
        // A five-pointed star's corners about the middle, its first point up: the tips cTip away, the hollows cHollow.
        const f32 cTip = 8.4f, cHollow = 4.1f;
        const f32 cTurn[5][2] = {{0.0f, -1.0f}, {0.951057f, -0.309017f}, {0.587785f, 0.809017f}, {-0.587785f, 0.809017f}, {-0.951057f, -0.309017f}};
        const f32 m = cMarkSize * 0.5f;
        const f32 my = m + 0.8f;
        const auto star = [&](f32 half, const Rgba& rColor) {
            rInk.add(Ui::IconInk::box(m, my, cHollow, cHollow, cHollow, rColor));
            rInk.addStrokes(half, rColor);
            for (s32 i = 0; i < 5; i++) {
                const f32 tipX = m + cTurn[i][0] * cTip, tipY = my + cTurn[i][1] * cTip;
                // The hollows beside a tip are opposite the tips two and three on.
                const f32* const pAfter = cTurn[(i + 3) % 5];
                const f32* const pBefore = cTurn[(i + 2) % 5];
                rInk.segment(m - pAfter[0] * cHollow, my - pAfter[1] * cHollow, tipX, tipY);
                rInk.segment(tipX, tipY, m - pBefore[0] * cHollow, my - pBefore[1] * cHollow);
                rInk.segment(m, my, tipX, tipY);
            }
        };
        star(3.0f, rgba(0x000000FF));
        star(1.1f, rgba(0xFFE000FF));
    }
}  // namespace IconShapes
