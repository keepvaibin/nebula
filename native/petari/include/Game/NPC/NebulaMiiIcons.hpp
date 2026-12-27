#pragma once

// The one source of Mii pictures: the 2D face of a library Mii as a game texture by its ID, from any scene (title, file
// select, a stage, the settings over them). A Mii's ID is its create ID as 16 lower-case hex digits; "" is no Mii.
// Faces are drawn at the start of a frame, a few a frame, kept, and drawn again when their Mii changes. Game thread.

#include <nebula_types.h>

class GameTexture;

#include "Game/Mii/Mii.hpp"

namespace Mii {
    class Parts;
}

namespace NebulaMiiIcons {
    enum {
        cIdChars = 17,   // an ID with its end
        cSide = 128,     // a face's size on a layout (drawn at twice that)
        cNameChars = 11  // a Mii's name with its end
    };

    // A place of the library.
    struct Entry {
        char id[cIdChars];
        char16_t name[cNameChars];
    };

    // A Mii's height or build (0 to 127 as the Mii holds it) as 0 to 1: the number mii.at gives and a body is sized by.
    inline f32 bodyShare(u32 value) {
        return value >= 127 ? 1.0f : static_cast< f32 >(value) / 127.0f;
    }

    // The library's places (Mii::libraryCount) and the Mii at one; false for a place with no Mii the game takes.
    u32 count();
    bool entry(u32 place, Entry* pOut);
    // The place of the Mii of `pId`; false for "", a text that is no ID, or an ID no Mii of the library has.
    bool place(const char* pId, u32* pPlace);

    // The face of the Mii of `pId` over nothing (alpha 0): null until it is drawn (ask again the next frame) and when no
    // Mii has the ID. Asking keeps it: ask in each frame that draws it and do not keep the pointer. `pinned`: the picture
    // is kept for the rest of the game, the pointer good with it; a Mii that goes leaves its last face there.
    // `face`: a Mii::Expression or a face past them (MiiHead.hpp), Normal by default; each face is a picture of its own.
    const GameTexture* find(const char* pId, bool pinned = false, u32 face = 0);

    // The face of a Mii that is not in the library (a mod's record), a picture of its owner's own: null until drawn (ask
    // again the next frame) and when every picture is in use. Of an owner's, the one asked longest ago is drawn over
    // past `most`. `pFull` says it was that no picture could be had.
    const GameTexture* findOwned(const Mii::Character& rMii, u32 face, const void* pOwner, u32 most, bool* pFull);
    // The owner's pictures may be drawn over from now on.
    void release(const void* pOwner);

    // Rises with each change of the library (Miis imported while the game runs).
    u32 changes();

    // GameSystem::draw: draws the faces asked for. One load while none ever was.
    void draw();

    // The Mii parts for a head or a face outside a scene's own (MiiFacePartsHolder), read once and kept. Null when the
    // game's files have none. Draw time or before it, on the game thread.
    const Mii::Parts* parts();
}  // namespace NebulaMiiIcons
