#pragma once

// svc.viewport 1.1: the geometry of a view's shape, and how the views' coverage adds up. Nothing of the game here
// (native/tests/view_shape_tests.cpp). runtime/src/render/materials/view_compose.hlsl does per pixel what `cover` and
// `add` do, over the constants `pack` lays out.

#include <math.h>
#include <string.h>

namespace luma {
    namespace viewport {
        namespace shape {
            enum Kind { Shape_Rect = 0, Shape_Polygon = 1, Shape_Rounded = 2 };

            const unsigned cPointsMost = 8;
            constexpr float cSlack = 1.0e-4f;  // a rounding error, in parts of the screen
            constexpr float cBorderMost = 64.0f;
            // Constants of the composite: one row of the frame's, then cViewRows rows a view.
            const unsigned cViewRows = 8;
            const unsigned cRows = 1 + cViewRows * 4;

            struct Shape {
                unsigned kind = Shape_Rect;
                unsigned count = 0;  // Shape_Polygon: its corners; 0: no area, nothing is shown
                float points[cPointsMost][2] = {};
                float radius = 0.0f;   // Shape_Rounded, 1/1080 of the screen's height
                float feather = 0.0f;  // the same unit
            };

            inline float length(float x, float y) {
                return __builtin_sqrtf(x * x + y * y);  // the game module links no hypot
            }

            struct Rect {
                float x, y, w, h;  // parts of the screen
            };

            inline bool finite(float v) {
                return v == v && v - v == 0.0f;
            }

            // A convex polygon of `count` (3 to 8) points in parts of the screen, either winding, repeated points and points
            // in one line allowed. *pOut: its corners in the order the coverage reads (clockwise as seen, y down), repeats
            // dropped; no area: count 0. False: not finite, off the screen or not convex.
            inline bool polygon(const float (*pIn)[2], unsigned count, float feather, Shape* pOut) {
                if (count < 3 || count > cPointsMost || !finite(feather) || feather < 0.0f) {
                    return false;
                }
                float p[cPointsMost][2];
                unsigned n = 0;
                for (unsigned i = 0; i < count; i++) {
                    float q[2];
                    for (unsigned a = 0; a < 2; a++) {
                        const float v = pIn[i][a];
                        if (!finite(v) || v < -cSlack || v > 1.0f + cSlack) {
                            return false;
                        }
                        q[a] = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
                    }
                    if (n == 0 || fabsf(q[0] - p[n - 1][0]) > cSlack || fabsf(q[1] - p[n - 1][1]) > cSlack) {
                        p[n][0] = q[0];
                        p[n][1] = q[1];
                        n++;
                    }
                }
                while (n > 1 && fabsf(p[0][0] - p[n - 1][0]) <= cSlack && fabsf(p[0][1] - p[n - 1][1]) <= cSlack) {
                    n--;
                }
                *pOut = Shape();
                pOut->kind = Shape_Polygon;
                pOut->feather = feather;
                // All in one line (or one point): no area.
                unsigned apart = 0;
                float longest = 0.0f;
                for (unsigned i = 1; i < n; i++) {
                    const float d = length(p[i][0] - p[0][0], p[i][1] - p[0][1]);
                    if (d > longest) {
                        longest = d;
                        apart = i;
                    }
                }
                bool line = true;
                for (unsigned i = 1; i < n && longest > 0.0f; i++) {
                    const float cross = (p[apart][0] - p[0][0]) * (p[i][1] - p[0][1]) - (p[apart][1] - p[0][1]) * (p[i][0] - p[0][0]);
                    line = line && fabsf(cross) / longest <= cSlack;
                }
                if (n < 3 || line) {
                    return true;
                }
                // Convex: every corner on the inner side of every edge (within the slack), which a star's and a bow tie's
                // are not.
                float area = 0.0f;
                for (unsigned i = 0; i < n; i++) {
                    area += p[i][0] * p[(i + 1) % n][1] - p[(i + 1) % n][0] * p[i][1];
                }
                const float winding = area < 0.0f ? -1.0f : 1.0f;
                for (unsigned i = 0; i < n; i++) {
                    const float ex = p[(i + 1) % n][0] - p[i][0], ey = p[(i + 1) % n][1] - p[i][1];
                    const float reach = length(ex, ey);
                    for (unsigned j = 0; j < n; j++) {
                        if (winding * (ex * (p[j][1] - p[i][1]) - ey * (p[j][0] - p[i][0])) / reach < -cSlack) {
                            return false;
                        }
                    }
                }
                for (unsigned i = 0; i < n; i++) {
                    const unsigned from = winding > 0.0f ? i : n - 1 - i;
                    pOut->points[i][0] = p[from][0];
                    pOut->points[i][1] = p[from][1];
                }
                pOut->count = n;
                return true;
            }

            // A rounded rectangle inside the view's rect. Radius 0 and feather 0: the plain rect. False: a value negative or
            // not finite.
            inline bool rounded(float radius, float feather, Shape* pOut) {
                if (!finite(radius) || !finite(feather) || radius < 0.0f || feather < 0.0f) {
                    return false;
                }
                *pOut = Shape();
                if (radius > 0.0f || feather > 0.0f) {
                    pOut->kind = Shape_Rounded;
                    pOut->radius = radius;
                    pOut->feather = feather;
                }
                return true;
            }

            inline float saturate(float v) {
                return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
            }

            inline bool onScreenEdge(const float* a, const float* b) {
                for (unsigned i = 0; i < 2; i++) {
                    if ((a[i] <= cSlack && b[i] <= cSlack) || (a[i] >= 1.0f - cSlack && b[i] >= 1.0f - cSlack)) {
                        return true;
                    }
                }
                return false;
            }

            struct Cover {
                float coverage;  // of the pixel by the view's shape
                float border;    // the share of that in the border (of `width`)
            };

            // The pixel at (px, py) of a screen `width` x `height` pixels, under `rect`, the shape and a border of `bar`
            // (1/1080 of the height). An edge lying on the screen's own edge is neither feathered (polygon) nor bordered.
            inline Cover cover(const Shape& shape, const Rect& rect, float px, float py, float width, float height, float bar) {
                const float unit = height / 1080.0f;
                const float lx = rect.x * width, ly = rect.y * height, sx = rect.w * width, sy = rect.h * height;
                const float sides[4] = {px - lx, lx + sx - px, py - ly, ly + sy - py};
                const bool edge[4] = {rect.x <= cSlack, rect.x + rect.w >= 1.0f - cSlack, rect.y <= cSlack,
                                      rect.y + rect.h >= 1.0f - cSlack};
                float inRect = 1.0e9f, least_in = 1.0e9f;
                for (unsigned i = 0; i < 4; i++) {
                    inRect = sides[i] < inRect ? sides[i] : inRect;
                    least_in = !edge[i] && sides[i] < least_in ? sides[i] : least_in;
                }
                Cover out = {saturate(inRect + 0.5f), 0.0f};
                const float soft = shape.feather * unit > 1.0f ? shape.feather * unit : 1.0f;
                if (shape.kind == Shape_Polygon) {
                    float d = 1.0e9f;
                    for (unsigned i = 0; i < shape.count; i++) {
                        const float* a = shape.points[i];
                        const float* b = shape.points[(i + 1) % shape.count];
                        if (onScreenEdge(a, b)) {
                            continue;
                        }
                        const float ax = a[0] * width, ay = a[1] * height;
                        const float ex = b[0] * width - ax, ey = b[1] * height - ay;
                        const float inward = ((px - ax) * -ey + (py - ay) * ex) / length(ex, ey);
                        d = inward < d ? inward : d;
                    }
                    least_in = d < least_in ? d : least_in;
                    // Centred on the edge: two shapes sharing it cover a pixel by a and 1 - a.
                    out.coverage *= shape.count == 0 ? 0.0f : saturate(d / soft + 0.5f);
                } else if (shape.kind == Shape_Rounded) {
                    const float hx = sx * 0.5f, hy = sy * 0.5f;
                    const float qx = px - (lx + hx), qy = py - (ly + hy);
                    const float least = hx < hy ? hx : hy;
                    const float r = shape.radius * unit;
                    float d;
                    if (r >= least - 0.01f) {  // the ellipse in the rect (a square's: a circle)
                        const float k1 = length(qx / hx, qy / hy);
                        const float k2 = length(qx / (hx * hx), qy / (hy * hy));
                        d = k2 > 1.0e-8f ? k1 * (1.0f - k1) / k2 : least;
                        least_in = d;
                    } else {
                        const float ox = fabsf(qx) - (hx - r), oy = fabsf(qy) - (hy - r);
                        if (ox > 0.0f && oy > 0.0f) {
                            d = r - length(ox, oy);
                            least_in = d;
                        } else {
                            d = hx - fabsf(qx) < hy - fabsf(qy) ? hx - fabsf(qx) : hy - fabsf(qy);
                        }
                    }
                    // The soft edge lies inside the shape: the rect cuts nothing of it off.
                    out.coverage *= saturate((d - (soft - 1.0f) * 0.5f) / soft + 0.5f);
                }
                out.border = bar > 0.0f ? saturate(bar * unit - least_in + 0.5f) : 0.0f;
                return out;
            }

            // The views from the front: `open` the share of the pixel no view has covered, `under` what the covered share
            // still lets through. A view of coverage g and opacity o gives the returned part of its colour. Edges that
            // two shapes share leave no dark line, and a view over a full one composites as over.
            struct Stack {
                float open = 1.0f;
                float under = 1.0f;

                float add(float g, float o) {
                    const float fresh = g < open ? g : open;
                    const float over = g - fresh;
                    const float amount = o * (fresh + over * under);
                    const float covered = 1.0f - open;
                    if (covered + fresh > 0.0f) {
                        under = (covered * under - over * under * o + fresh * (1.0f - o)) / (covered + fresh);
                    }
                    open -= fresh;
                    return amount;
                }
            };

            // The composite's constants of one view (cViewRows rows).
            inline void pack(float (*pRows)[4], const Shape& shape, const Rect& rect, float bar, float opacity, bool mask,
                             unsigned colour) {
                memset(pRows, 0, cViewRows * sizeof(pRows[0]));
                pRows[0][0] = rect.x;
                pRows[0][1] = rect.y;
                pRows[0][2] = rect.w;
                pRows[0][3] = rect.h;
                pRows[1][0] = static_cast< float >(shape.kind);
                pRows[1][1] = static_cast< float >(shape.count);
                pRows[1][2] = shape.radius;
                pRows[1][3] = shape.feather;
                pRows[2][0] = bar;
                pRows[2][1] = opacity;
                pRows[2][2] = mask ? 1.0f : 0.0f;
                for (unsigned i = 0; i < 4; i++) {
                    pRows[3][i] = static_cast< float >((colour >> (24 - 8 * i)) & 255u) / 255.0f;
                }
                for (unsigned i = 0; i < shape.count; i++) {
                    pRows[4 + i / 2][(i & 1) * 2] = shape.points[i][0];
                    pRows[4 + i / 2][(i & 1) * 2 + 1] = shape.points[i][1];
                }
            }

            // The symmetric view that holds the one shifted by (shiftX, shiftY) of the picture (svc.viewport's lens shift):
            // for the clipping, which reads a field of view and a shape.
            inline void widen(float shiftX, float shiftY, float* pFovY, float* pAspect) {
                const float wide = 1.0f + 2.0f * fabsf(shiftX), tall = 1.0f + 2.0f * fabsf(shiftY);
                *pFovY = atanf(tanf(*pFovY * 0.00872664626f) * tall) * 114.591559f;
                *pAspect *= wide / tall;
            }
        }  // namespace shape
    }  // namespace viewport
}  // namespace luma
