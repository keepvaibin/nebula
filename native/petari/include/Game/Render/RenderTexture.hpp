#pragma once

#include <NebulaGpu.h>
#include <nebula_game_api.h>

// The renderer's numbers for the game's textures, by the address of their image: a texture record (registered when first
// used), an image in a plain format (RenderTexture::linear) or a key the game draws into (a target). Each belongs to the
// arena holding the image's bytes (or the file view mapped for it) and is freed when that arena is destroyed or emptied.
namespace RenderTexture {
    u32 idOf(const void* pImage);
    // An image in a plain format: handed over, or handed over again when it was before.
    u32 linear(const void* pImage, u8 format, u32 width, u32 height, u32 levels);
    u32 linearSize(u8 format, u32 width, u32 height, u32 levels);
    // The game rewrote this memory: images there are handed over again when next used.
    void rewritten(const void* pAddress, u32 size);
    // These bytes are read over: their images are new ones.
    void forget(uintptr_t start, uintptr_t end);
    // The world snapshot (svc.state), before the arena at pStart is rewound: an image past what the snapshot keeps
    // (pSavedNext to pCurrentNext) is forgotten; one below it whose bytes the rewind changes is handed over again when
    // next used. pSaved: the bytes [pStart, pSavedNext) as the snapshot holds them.
    void rewinding(const u8* pStart, const u8* pSavedNext, const u8* pCurrentNext, const u8* pSaved);
    // Moves whenever an image's id may change or its pixels are to be handed over again (rewritten, forget, a list's
    // release, an image handed over again): an id kept since the same generation is the image's id now.
    u32 generation();
    // idOf and linear from the workers while the frame list's category runs are recorded there (G3.6 part 2c-3), the
    // table then taking a lock; true before that pass, false after it. Game thread.
    void shareBetweenThreads(bool shared);
#if defined(NEBULA_PLAIN_MODULE)
    struct Range {
        uintptr_t mStart;
        uintptr_t mEnd;
    };
    // forget() of each range in turn, in one pass over the table: the same images freed in the same order. The ranges
    // must not overlap (file views do not).
    void forget(const Range* pRanges, u32 count);
#endif
}  // namespace RenderTexture
