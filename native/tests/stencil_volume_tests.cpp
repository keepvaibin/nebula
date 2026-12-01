// NEBULA_STENCIL_VOLUME (R4.3, P-143, FRAME-MODEL 2.12): random shadow volumes over a pixel grid, each pixel's count as
// the one draw makes it (no face culled, wrapping, the faces in any order: near faces add and far faces take where the
// depth test passes) against the count of the two saturating passes per volume it replaces (add where the near face
// passes, then take where the far face does, each volume in turn). With the camera outside every volume and at most
// 255 over a pixel the two are equal, so the test after them (set or not) is too.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, unsigned pixel, unsigned volumes) {
        if (!ok) {
            std::printf("FAIL %s (pixel %u, %u volumes)\n", pWhat, pixel, volumes);
            sFailures++;
        }
    }

    // One volume along a pixel's ray: its near and far face's depths, both before the camera's far plane.
    struct Span {
        float near, far;
    };

    // The two passes per volume, in the volumes' order (ShadowVolumeDrawer's old path): saturating at 0 and 255.
    unsigned twoPasses(const std::vector< Span >& volumes, float surface) {
        int count = 0;
        for (const Span& v : volumes) {
            if (v.near <= surface) {
                count = std::min(count + 1, 255);
            }
            if (v.far <= surface) {
                count = std::max(count - 1, 0);
            }
        }
        return static_cast< unsigned >(count);
    }

    // The one draw: every face where the depth test passes (at or before the surface), near faces adding and far faces
    // taking, wrapping in 8 bits, in the order given.
    unsigned oneDraw(const std::vector< std::pair< float, int > >& faces, float surface) {
        uint8_t count = 0;
        for (const auto& face : faces) {
            if (face.first <= surface) {
                count = static_cast< uint8_t >(count + face.second);
            }
        }
        return count;
    }

    std::vector< std::pair< float, int > > facesOf(const std::vector< Span >& volumes, std::mt19937& rRandom) {
        std::vector< std::pair< float, int > > faces;
        for (const Span& v : volumes) {
            faces.push_back({v.near, 1});
            faces.push_back({v.far, -1});
        }
        std::shuffle(faces.begin(), faces.end(), rRandom);
        return faces;
    }

    unsigned inside(const std::vector< Span >& volumes, float surface) {
        unsigned n = 0;
        for (const Span& v : volumes) {
            n += v.near <= surface && surface < v.far ? 1u : 0u;
        }
        return n;
    }
}  // namespace

int main() {
    static std::mt19937 random(0x5EED143u);  // its 5 KB of state off the stack
    std::uniform_real_distribution< float > depth(0.0f, 100.0f);
    // A grid of pixels, each with up to 255 volumes (the bound), more of them few.
    const unsigned counts[] = {0, 1, 2, 3, 7, 16, 64, 200, 255};
    unsigned pixel = 0;
    for (unsigned volumes : counts) {
        for (unsigned trial = 0; trial < 64; trial++, pixel++) {
            std::vector< Span > spans;
            for (unsigned k = 0; k < volumes; k++) {
                float a = depth(random), b = depth(random);
                spans.push_back({std::min(a, b), std::max(a, b) + 0.001f});
            }
            const float surface = depth(random);
            const unsigned passes = twoPasses(spans, surface);
            const unsigned draw = oneDraw(facesOf(spans, random), surface);
            expect(passes == draw, "the one draw counts what the two passes counted", pixel, volumes);
            expect((passes != 0) == (draw != 0), "the test after them agrees", pixel, volumes);
            expect(draw == inside(spans, surface), "the count is the volumes the surface is in", pixel, volumes);
        }
    }
    if (sFailures != 0) {
        std::printf("%d failures\n", sFailures);
        return 1;
    }
    std::printf("stencil volume: %u pixels, every count equal\n", pixel);
    return 0;
}
