// svc.viewport 1.1's geometry (Game/System/ViewShape.hpp): which polygons are convex, what a pixel is covered by, how the
// views' coverage adds up (no dark line on a shared edge, a picture in picture composites as over), no border on the
// screen's own edge, and the wider view the clipping reads under a lens shift.
#include "Game/System/ViewShape.hpp"

#include <cstdio>

namespace shape = luma::viewport::shape;

static int sFailed = 0;

static void expect(bool good, const char* pWhat) {
    if (!good) {
        printf("FAIL %s\n", pWhat);
        sFailed++;
    }
}

static bool about(float a, float b) {
    return fabsf(a - b) <= 0.002f;
}

typedef float Points[8][2];

int main() {
    const shape::Rect full = {0.0f, 0.0f, 1.0f, 1.0f};
    shape::Shape made;

    const Points square = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.75f, 0.75f}, {0.25f, 0.75f}};
    const Points turned = {{0.25f, 0.75f}, {0.75f, 0.75f}, {0.75f, 0.25f}, {0.25f, 0.25f}};
    shape::Shape one, other;
    expect(shape::polygon(square, 4, 0.0f, &one) && shape::polygon(turned, 4, 0.0f, &other) && one.count == 4 && other.count == 4,
           "a square, either winding");
    for (unsigned i = 0; i < 2; i++) {
        const shape::Shape& s = i == 0 ? one : other;
        expect(about(shape::cover(s, full, 500.0f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 1.0f), "inside a polygon");
        expect(about(shape::cover(s, full, 100.0f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 0.0f), "outside a polygon");
        expect(about(shape::cover(s, full, 250.0f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 0.5f), "half covered on its edge");
    }
    const Points repeated = {{0.0f, 0.0f}, {0.5f, 0.0f}, {0.5f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}, {0.0f, 0.0f}};
    expect(shape::polygon(repeated, 7, 0.0f, &made) && made.count == 5, "repeated points and points in one line");
    const Points flat = {{0.1f, 0.1f}, {0.5f, 0.5f}, {0.9f, 0.9f}};
    expect(shape::polygon(flat, 3, 0.0f, &made) && made.count == 0, "a polygon of no area is empty");
    expect(about(shape::cover(made, full, 500.0f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 0.0f), "and shows nothing");
    const Points dent = {{0.1f, 0.1f}, {0.9f, 0.1f}, {0.5f, 0.4f}, {0.9f, 0.9f}, {0.1f, 0.9f}};
    expect(!shape::polygon(dent, 5, 0.0f, &made), "not convex");
    const Points bow = {{0.1f, 0.1f}, {0.9f, 0.9f}, {0.9f, 0.1f}, {0.1f, 0.9f}};
    expect(!shape::polygon(bow, 4, 0.0f, &made), "a bow tie");
    const Points star = {{0.5f, 0.1f}, {0.74f, 0.82f}, {0.12f, 0.38f}, {0.88f, 0.38f}, {0.26f, 0.82f}};
    expect(!shape::polygon(star, 5, 0.0f, &made), "a star turns twice");
    const Points outside = {{-0.1f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    expect(!shape::polygon(outside, 3, 0.0f, &made), "a point off the screen");
    const Points nan = {{NAN, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    expect(!shape::polygon(nan, 3, 0.0f, &made), "a point not finite");
    expect(!shape::polygon(square, 2, 0.0f, &made) && !shape::polygon(square, 9, 0.0f, &made), "2 or 9 points");
    expect(!shape::polygon(square, 4, -1.0f, &made) && !shape::polygon(square, 4, INFINITY, &made), "a bad feather");
    expect(!shape::rounded(-1.0f, 0.0f, &made) && !shape::rounded(0.0f, NAN, &made), "a bad radius or feather");
    expect(shape::rounded(0.0f, 0.0f, &made) && made.kind == shape::Shape_Rect, "radius 0 and feather 0: the rect");

    // Two halves of a slanted cut: every pixel's shares add to one, hard or feathered, and no line is left.
    const Points left = {{0.0f, 0.0f}, {0.6f, 0.0f}, {0.4f, 1.0f}, {0.0f, 1.0f}};
    const Points right = {{0.6f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.4f, 1.0f}};
    const float feathers[2] = {0.0f, 40.0f};
    for (const float feather : feathers) {
        shape::Shape a, b;
        expect(shape::polygon(left, 4, feather, &a) && shape::polygon(right, 4, feather, &b), "the halves");
        float worst = 0.0f;
        for (int y = 0; y < 180; y++) {
            for (int x = 0; x < 320; x++) {
                const float ga = shape::cover(a, full, x + 0.5f, y + 0.5f, 320.0f, 180.0f, 0.0f).coverage;
                const float gb = shape::cover(b, full, x + 0.5f, y + 0.5f, 320.0f, 180.0f, 0.0f).coverage;
                shape::Stack stack;
                const float amount = stack.add(ga, 1.0f) + stack.add(gb, 1.0f);
                worst = fabsf(amount - 1.0f) > worst ? fabsf(amount - 1.0f) : worst;
            }
        }
        expect(worst <= 0.002f, "no seam and no band between two shapes on one edge");
    }

    // A picture in picture over a full view, and a half transparent one.
    {
        shape::Stack stack;
        const float pip = stack.add(0.25f, 1.0f), under = stack.add(1.0f, 1.0f);
        expect(about(pip, 0.25f) && about(under, 0.75f), "over a full view as over");
        shape::Stack half;
        const float top = half.add(1.0f, 0.5f), back = half.add(1.0f, 1.0f);
        expect(about(top, 0.5f) && about(back, 0.5f), "half opaque");
        shape::Stack two;
        const float a = two.add(1.0f, 0.5f), b = two.add(1.0f, 0.5f);
        expect(about(a, 0.5f) && about(b, 0.25f), "two half opaque views over black");
    }

    // Borders: none on the screen's own edge, one on an edge inside it.
    {
        const Points half = {{0.0f, 0.0f}, {0.5f, 0.0f}, {0.5f, 1.0f}, {0.0f, 1.0f}};
        expect(shape::polygon(half, 4, 0.0f, &made), "the left half");
        const float w = 1920.0f, h = 1080.0f;
        expect(about(shape::cover(made, full, 0.5f, 500.0f, w, h, 4.0f).border, 0.0f), "no border on the screen's left edge");
        expect(about(shape::cover(made, full, 500.0f, 0.5f, w, h, 4.0f).border, 0.0f), "no border on the screen's top edge");
        expect(about(shape::cover(made, full, 957.5f, 500.0f, w, h, 4.0f).border, 1.0f), "the border inside the polygon's edge");
        expect(about(shape::cover(made, full, 955.5f, 500.0f, w, h, 4.0f).border, 0.0f), "and only 4 px of it");
        expect(about(shape::cover(made, full, 955.5f, 500.0f, w, h, 4.5f).border, 0.5f) &&
                   about(shape::cover(made, full, 955.5f, 500.0f, w, h, 5.0f).border, 1.0f),
               "a fraction of a pixel");
        // Twice the lines: px doubles in pixels.
        expect(about(shape::cover(made, full, 1912.5f, 500.0f, 3840.0f, 2160.0f, 4.0f).border, 1.0f), "px are 1/1080 of the height");
        const shape::Rect corner = {0.0f, 0.0f, 0.5f, 0.5f};
        const shape::Shape plain;
        expect(about(shape::cover(plain, corner, 0.5f, 100.0f, w, h, 4.0f).border, 0.0f), "a rect: none at the screen's edge");
        expect(about(shape::cover(plain, corner, 959.5f, 100.0f, w, h, 4.0f).border, 1.0f), "a rect: its inner edge");
        expect(shape::rounded(50.0f, 0.0f, &made), "rounded");
        expect(about(shape::cover(made, corner, 0.5f, 270.0f, w, h, 4.0f).border, 0.0f), "rounded: none at the screen's edge");
        expect(about(shape::cover(made, corner, 959.5f, 270.0f, w, h, 4.0f).border, 1.0f), "rounded: its inner side");
    }

    // A radius of half the smaller side or more: the ellipse; a square's, a circle. Feather inside the shape.
    {
        const shape::Rect wide = {0.25f, 0.25f, 0.5f, 0.25f};  // 500 x 250 of 1000 x 1000
        expect(shape::rounded(1000.0f, 0.0f, &made), "a great radius");
        expect(about(shape::cover(made, wide, 500.5f, 375.5f, 1000.0f, 1000.0f, 0.0f).coverage, 1.0f), "the ellipse's middle");
        expect(about(shape::cover(made, wide, 280.5f, 280.5f, 1000.0f, 1000.0f, 0.0f).coverage, 0.0f), "its corner cut away");
        // A point a plain stadium of radius 125 px would cover and the ellipse does not.
        expect(about(shape::cover(made, wide, 340.5f, 270.5f, 1000.0f, 1000.0f, 0.0f).coverage, 0.0f), "an ellipse, no stadium");
        expect(shape::rounded(0.0f, 108.0f, &made), "a feather alone");  // 100 px at 1000 lines
        const shape::Rect box = {0.25f, 0.25f, 0.5f, 0.5f};
        expect(about(shape::cover(made, box, 249.5f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 0.0f), "feather: nothing at the edge");
        expect(about(shape::cover(made, box, 299.5f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 0.5f), "half at its middle");
        expect(about(shape::cover(made, box, 350.0f, 500.0f, 1000.0f, 1000.0f, 0.0f).coverage, 1.0f), "whole at its width");
    }

    // The clipping's wider view holds the shifted one.
    {
        float fovY = 45.0f, aspect = 16.0f / 9.0f;
        shape::widen(0.25f, -0.1f, &fovY, &aspect);
        const float tall = tanf(fovY * 0.00872664626f), was = tanf(45.0f * 0.00872664626f);
        expect(about(tall, was * 1.2f) && about(tall * aspect, was * 16.0f / 9.0f * 1.5f), "the shifted frustum is inside");
    }

    // The constants as view_compose.hlsl reads them.
    {
        float rows[shape::cViewRows][4];
        expect(shape::polygon(square, 4, 2.0f, &made), "packed");
        shape::pack(rows, made, shape::Rect{0.1f, 0.2f, 0.3f, 0.4f}, 4.0f, 0.5f, true, 0xFF800040u);
        expect(about(rows[0][3], 0.4f) && rows[1][0] == 1.0f && rows[1][1] == 4.0f && rows[1][3] == 2.0f && rows[2][0] == 4.0f &&
                   rows[2][1] == 0.5f && rows[2][2] == 1.0f && about(rows[3][0], 1.0f) && about(rows[3][1], 0.502f) &&
                   about(rows[3][3], 0.251f) && about(rows[4][2], made.points[1][0]) && about(rows[5][3], made.points[3][1]),
               "the rows");
        static_assert(shape::cRows == 33, "nebula_shader_rows: VIEW_COMPOSE");
    }

    printf(sFailed == 0 ? "view shape tests passed\n" : "%d failed\n", sFailed);
    return sFailed != 0;
}
