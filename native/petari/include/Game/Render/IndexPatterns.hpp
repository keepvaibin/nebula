#pragma once

// The fixed index patterns of FRAME-MODEL 2.12 (R4.0): a site's quads, strips and fans drawn by one registered index list
// per pattern, counted from the draw's first vertex, in place of indices written at every draw. A list made for a run of
// n vertices begins with the list of every shorter run, so the longest run asked so far serves every draw; a longer run
// makes the list again with room for it (no cap). Header only: native/tests/index_pattern_tests.cpp.

#include <stdint.h>

namespace IndexPatterns {
    enum Kind : uint32_t {
        Kind_Quads,  // (0 1 2)(0 2 3) per four vertices
        Kind_Strip,  // odd triangles turned to keep the winding
        Kind_Fan,    // around vertex 0
        Kind_Count
    };

    // The indices that draw `vertices` vertices of `kind` as triangles.
    inline uint32_t indexCount(Kind kind, uint32_t vertices) {
        switch (kind) {
        case Kind_Quads:
            return vertices / 4u * 6u;
        case Kind_Strip:
        case Kind_Fan:
            return vertices >= 3u ? (vertices - 2u) * 3u : 0u;
        default:
            return 0u;
        }
    }

    // The list for a run of `vertices`: indexCount(kind, vertices) indices.
    inline void write(Kind kind, uint32_t vertices, uint32_t* pOut) {
        switch (kind) {
        case Kind_Quads:
            for (uint32_t q = 0; q < vertices / 4u; q++) {
                const uint32_t at = q * 4u;
                *pOut++ = at;
                *pOut++ = at + 1u;
                *pOut++ = at + 2u;
                *pOut++ = at;
                *pOut++ = at + 2u;
                *pOut++ = at + 3u;
            }
            break;
        case Kind_Strip:
            for (uint32_t t = 0; t + 2u < vertices; t++) {
                const bool odd = (t & 1u) != 0u;
                *pOut++ = odd ? t + 1u : t;
                *pOut++ = odd ? t : t + 1u;
                *pOut++ = t + 2u;
            }
            break;
        case Kind_Fan:
            for (uint32_t t = 0; t + 2u < vertices; t++) {
                *pOut++ = 0u;
                *pOut++ = t + 1u;
                *pOut++ = t + 2u;
            }
            break;
        default:
            break;
        }
    }

    // The run a list is made for when a run of `asked` vertices finds room for `have`: twice the room, at least 1024
    // vertices and at least the run asked, so a list is made again only a few times in a run of the game. Its indices
    // count in 32 bits.
    inline uint32_t grownRoom(uint32_t have, uint32_t asked) {
        const uint64_t most = 0xFFFFFFFFull / 3u;
        uint64_t room = uint64_t{have} * 2u < 1024u ? 1024u : uint64_t{have} * 2u;
        while (room < asked) {
            room *= 2u;
        }
        return static_cast< uint32_t >(room <= most ? room : most);
    }
}  // namespace IndexPatterns
