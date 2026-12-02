// IndexPatterns (R4.0, FRAME-MODEL 2.12): the registered index list of each fixed pattern against the indices TypedDraw
// wrote at every draw before R4.9 deleted it (its index writer, copied here as it stood at d9cd21119), for every run the
// sites use:
// the list for the longest run asked, read from its start, gives a shorter run's indices.
#include "Game/Render/IndexPatterns.hpp"

#include <cstdio>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, unsigned kind, unsigned count) {
        if (!ok) {
            printf("FAIL %s (pattern %u, %u vertices)\n", pWhat, kind, count);
            sFailures++;
        }
    }

    enum Primitive { QUADS = 0, TRIANGLE_STRIP = 2, TRIANGLE_FAN = 3 };

    // TypedDraw.cpp at d9cd21119, the old path: the indices written into the frame's ring at each draw.
    uint32_t oldIndexCount(Primitive primitive, uint32_t count) {
        switch (primitive) {
        case QUADS:
            return count / 4 * 6;
        case TRIANGLE_STRIP:
        case TRIANGLE_FAN:
            return count >= 3 ? (count - 2) * 3 : 0;
        default:
            return 0;
        }
    }

    void drawIndices(Primitive primitive, uint32_t count, uint32_t* pOut) {
        switch (primitive) {
        case QUADS:
            for (uint32_t q = 0; q < count / 4; q++) {
                const uint32_t at = q * 4;
                *pOut++ = at;
                *pOut++ = at + 1;
                *pOut++ = at + 2;
                *pOut++ = at;
                *pOut++ = at + 2;
                *pOut++ = at + 3;
            }
            break;
        case TRIANGLE_STRIP:
            for (uint32_t t = 0; t + 2 < count; t++) {
                const bool odd = (t & 1) != 0;
                *pOut++ = odd ? t + 1 : t;
                *pOut++ = odd ? t : t + 1;
                *pOut++ = t + 2;
            }
            break;
        case TRIANGLE_FAN:
            for (uint32_t t = 0; t + 2 < count; t++) {
                *pOut++ = 0;
                *pOut++ = t + 1;
                *pOut++ = t + 2;
            }
            break;
        default:
            break;
        }
    }
}  // namespace

int main() {
    using namespace IndexPatterns;
    const Primitive primitives[Kind_Count] = {QUADS, TRIANGLE_STRIP, TRIANGLE_FAN};

    // One list per pattern, made for a long run as TypedDraw makes it (grownRoom from nothing past the longest run).
    const uint32_t longest = 4100;  // past the 1024 a first list holds: the sites' longest runs and a grown list
    for (uint32_t k = 0; k < Kind_Count; k++) {
        const Kind kind = static_cast< Kind >(k);
        const uint32_t room = grownRoom(grownRoom(0, 1024), longest);
        expect(room >= longest, "a grown list holds the run asked", k, longest);
        std::vector< uint32_t > list(indexCount(kind, room));
        write(kind, room, list.data());

        for (uint32_t count = 0; count <= longest; count++) {
            const uint32_t n = oldIndexCount(primitives[k], count);
            expect(indexCount(kind, count) == n, "the pattern's index count is the old path's", k, count);
            std::vector< uint32_t > old(n + 1, 0xFFFFFFFFu);
            drawIndices(primitives[k], count, old.data());
            bool same = n <= list.size();
            for (uint32_t i = 0; same && i < n; i++) {
                same = list[i] == old[i];
            }
            expect(same, "the list's first indices are the old path's, index for index", k, count);
            std::vector< uint32_t > own(n + 1, 0xFFFFFFFFu);
            write(kind, count, own.data());
            bool ownSame = own[n] == 0xFFFFFFFFu;
            for (uint32_t i = 0; ownSame && i < n; i++) {
                ownSame = own[i] == old[i];
            }
            expect(ownSame, "a list made for the run itself is the old path's and writes no further", k, count);
        }
    }

    // The room: never below the run asked, at least doubled, at least 1024, its indices in 32 bits.
    expect(grownRoom(0, 1) == 1024u && grownRoom(0, 1500) == 2048u && grownRoom(1024, 1025) == 2048u, "rooms double", 0, 0);
    expect(grownRoom(4096, 5000) == 8192u && grownRoom(3000, 100000) >= 100000u, "a long run gets room for itself", 0, 0);
    expect(uint64_t{grownRoom(0x40000000u, 0x50000000u)} * 3u <= 0xFFFFFFFFull, "the indices of the largest room count in 32 bits", 0, 0);

    if (sFailures != 0) {
        printf("index_pattern_tests: %d failed\n", sFailures);
        return 1;
    }
    printf("index_pattern_tests: pass\n");
    return 0;
}
