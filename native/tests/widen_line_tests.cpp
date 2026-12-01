// The shape program's line (R4.5, shape_instances.hlsl's SHAPE_LINE) against TypedDraw::widen's corners as
// native_material.hlsli widened them (NATIVE_WIDE): for random segments, views and widths, each of the four corners'
// clip positions from the shape's vertex numbers equals the widened corner it stands for. The arithmetic is the two
// programs', in the same order.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>

namespace {
    struct V4 {
        float x, y, z, w;
    };

    // A point through a projection (a perspective one: the game's, near 1, far 100000, 60 degrees, 16:9).
    V4 project(float x, float y, float z) {
        const float f = 1.0f / std::tan(0.5f * 1.0471976f);
        const float aspect = 16.0f / 9.0f;
        const float n = 1.0f, fa = 100000.0f;
        return {f / aspect * x, f * y, (fa / (n - fa)) * z + (fa * n / (n - fa)), -z};
    }

    // The widened corner: the end's clip position moved across the segment's major axis on screen.
    V4 widen(const float* pEnd, const float* pOther, bool right, float halfLine, float width, float height) {
        V4 o = project(pEnd[0], pEnd[1], pEnd[2]);
        const V4 far = project(pOther[0], pOther[1], pOther[2]);
        const float dx = std::fabs(o.x / o.w - far.x / far.w);
        const float dy = std::fabs(o.y / o.w - far.y / far.w);
        const bool tall = height * dy > width * dx;
        const float ox = tall ? halfLine / width : 0.0f;
        const float oy = tall ? 0.0f : -halfLine / height;
        o.x += (right ? ox : -ox) * o.w;
        o.y += (right ? oy : -oy) * o.w;
        return o;
    }

    // widen's corners: (a, b), (a, b, right), (b, a, right), (b, a); a quad's two triangles 0 1 2, 0 2 3.
    V4 widenCorner(const float* pA, const float* pB, uint32_t corner, float halfLine, float width, float height) {
        switch (corner) {
        case 0:
            return widen(pA, pB, false, halfLine, width, height);
        case 1:
            return widen(pA, pB, true, halfLine, width, height);
        case 2:
            return widen(pB, pA, true, halfLine, width, height);
        default:
            return widen(pB, pA, false, halfLine, width, height);
        }
    }

    // shape_instances.hlsl: vertex v's quad corner, its end, other end and edge.
    uint32_t quadCorner(uint32_t v) {
        return v < 3u ? v : (v == 3u ? 0u : v - 2u);
    }
    V4 shapeVertex(const float* pA, const float* pB, uint32_t v, float halfLine, float width, float height) {
        const uint32_t q = quadCorner(v);
        const bool right = q == 1u || q == 2u;
        return widen(q < 2u ? pA : pB, q < 2u ? pB : pA, right, halfLine, width, height);
    }
    // The generator's state is kilobytes: kept off the stack (the frame limit).
    std::mt19937 sRandom(20261201u);
}  // namespace

int main() {
    std::uniform_real_distribution< float > place(-5000.0f, 5000.0f);
    std::uniform_real_distribution< float > depth(-20000.0f, -50.0f);
    std::uniform_real_distribution< float > size(0.5f, 8.0f);
    int failures = 0;
    for (int n = 0; n < 100000; n++) {
        const float a[3] = {place(sRandom), place(sRandom), depth(sRandom)};
        const float b[3] = {place(sRandom), place(sRandom), depth(sRandom)};
        const float halfLine = size(sRandom);
        const float width = n % 2 == 0 ? 1920.0f : 1280.0f;
        const float height = n % 2 == 0 ? 1080.0f : 720.0f;
        // The quad's six vertices from its index list (0 1 2, 0 2 3) against the shape's vertex numbers.
        const uint32_t indices[6] = {0, 1, 2, 0, 2, 3};
        for (uint32_t v = 0; v < 6; v++) {
            const V4 want = widenCorner(a, b, indices[v], halfLine, width, height);
            const V4 got = shapeVertex(a, b, v, halfLine, width, height);
            if (want.x != got.x || want.y != got.y || want.z != got.z || want.w != got.w) {
                if (failures++ < 10) {
                    printf("FAIL segment %d vertex %u: (%g %g %g %g) against (%g %g %g %g)\n", n, v, got.x, got.y, got.z, got.w, want.x,
                           want.y, want.z, want.w);
                }
            }
        }
    }
    if (failures != 0) {
        printf("%d corners differ\n", failures);
        return 1;
    }
    printf("widen_line_tests: 600000 corners equal\n");
    return 0;
}
