#include "Game/NPC/NebulaMiiIcons.hpp"
#include "Game/Mii/MiiHead.hpp"
#include "Game/Mii/MiiParts.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include <string.h>

namespace {
    // Past this many, a new face takes the place of the one asked for longest ago (256 KB each).
    enum { cMost = 256, cDrawsAFrame = 2, cRest = 2 };

    struct Face {
        char id[NebulaMiiIcons::cIdChars];
        GameTexture* texture;
        Mii::Character mii;  // the Mii the picture shows, or waits to show
        u32 asked;           // the frame it was last asked for
        bool waiting;        // to be drawn
        bool drawn;          // the picture holds a face
        bool gone;           // no Mii has the ID now
        bool pinned;
        u8 face;
        bool loose;         // a record's (findOwned), not the library's
        const void* owner;  // whose record; null once released
    };

    Face* sFaces = nullptr;
    u32 sCount = 0;
    u32 sFrame = 0;
    u32 sGeneration = 0;
    u32 sDevice = 0;  // the graphics device the faces are on (NEBULA_OPTION_DEVICES_REMADE)
    u32 sWaiting = 0;

    Mii::Parts sParts;
    bool sPartsTried = false;

    bool readId(const char* pId, Mii::Id* pOut) {
        if (pId == nullptr) {
            return false;
        }
        for (u32 i = 0; i < 16; i++) {
            const char c = pId[i];
            const u32 digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 16u;
            if (digit == 16u) {
                return false;
            }
            pOut->data[i / 2] = static_cast< u8 >(i % 2 == 0 ? digit << 4 : pOut->data[i / 2] | digit);
        }
        return pId[16] == '\0';
    }

    void writeId(const Mii::Id& rId, char* pOut) {
        for (u32 i = 0; i < 16; i++) {
            pOut[i] = "0123456789abcdef"[(rId.data[i / 2] >> (i % 2 == 0 ? 4 : 0)) & 15];
        }
        pOut[16] = '\0';
    }

    // The library's Mii of the ID; false when it has none. The ID names it exactly (a temporary one too).
    bool lookUp(const Mii::Id& rId, Mii::Character* pOut, u32* pPlace) {
        const u32 count = Mii::libraryCount();
        Mii::Character mii;
        for (u32 i = 0; i < count; i++) {
            if (Mii::character(Mii::Ref{Mii::SourceLibrary, i}, &mii) && memcmp(Mii::idOf(mii).data, rId.data, sizeof(rId.data)) == 0) {
                if (pOut != nullptr) {
                    *pOut = mii;
                }
                if (pPlace != nullptr) {
                    *pPlace = i;
                }
                return true;
            }
        }
        return false;
    }

    void wait(Face& rFace) {
        if (!rFace.waiting) {
            rFace.waiting = true;
            sWaiting++;
        }
    }

    // The library changed: each face whose Mii did is drawn again, over its old picture.
    void follow() {
        if (sGeneration == Mii::generation()) {
            return;
        }
        sGeneration = Mii::generation();
        for (u32 i = 0; i < sCount; i++) {
            Face& rFace = sFaces[i];
            if (rFace.loose) {
                continue;
            }
            Mii::Id id;
            Mii::Character mii;
            readId(rFace.id, &id);
            rFace.gone = !lookUp(id, &mii, nullptr);
            if (!rFace.gone && memcmp(&mii, &rFace.mii, sizeof(mii)) != 0) {
                rFace.mii = mii;
                wait(rFace);
            }
        }
    }

    // A face's record for a new ID: a free one, or the one not asked for longest. Null while all of them are in use.
    Face* newFace() {
        if (sFaces == nullptr) {
            NebulaArena::CurrentScope scope(NebulaArena::kept());  // svc.state: a restore leaves them
            sFaces = new Face[cMost]();
        }
        if (sCount < cMost) {
            return &sFaces[sCount++];
        }
        Face* pOldest = nullptr;
        for (u32 i = 0; i < sCount; i++) {
            Face& rFace = sFaces[i];
            if (!rFace.pinned && sFrame - rFace.asked > cRest && (pOldest == nullptr || rFace.asked < pOldest->asked)) {
                pOldest = &rFace;
            }
        }
        if (pOldest != nullptr && pOldest->waiting) {
            sWaiting--;
        }
        return pOldest;
    }
}  // namespace

namespace NebulaMiiIcons {
    u32 count() {
        return Mii::libraryCount();
    }

    bool entry(u32 place, Entry* pOut) {
        Mii::Character mii;
        if (!Mii::character(Mii::Ref{Mii::SourceLibrary, place}, &mii)) {
            return false;
        }
        writeId(Mii::idOf(mii), pOut->id);
        Mii::copyName(mii, pOut->name);
        return true;
    }

    bool place(const char* pId, u32* pPlace) {
        Mii::Id id;
        return readId(pId, &id) && lookUp(id, nullptr, pPlace);
    }

    const GameTexture* find(const char* pId, bool pinned, u32 face) {
        Mii::Id id;
        if (!readId(pId, &id)) {
            return nullptr;
        }
        follow();
        for (u32 i = 0; i < sCount; i++) {
            Face& rFace = sFaces[i];
            if (rFace.face == face && strcmp(rFace.id, pId) == 0) {
                rFace.asked = sFrame;
                rFace.pinned = rFace.pinned || pinned;
                return rFace.drawn && (!rFace.gone || rFace.pinned) ? rFace.texture : nullptr;
            }
        }
        Mii::Character mii;
        if (!lookUp(id, &mii, nullptr)) {
            return nullptr;
        }
        Face* const pFace = newFace();
        if (pFace == nullptr) {
            return nullptr;
        }
        memcpy(pFace->id, pId, sizeof(pFace->id));
        pFace->mii = mii;
        pFace->asked = sFrame;
        pFace->waiting = false;
        pFace->drawn = false;
        pFace->gone = false;
        pFace->pinned = pinned;
        pFace->face = static_cast< u8 >(face);
        pFace->loose = false;
        pFace->owner = nullptr;
        wait(*pFace);
        return nullptr;
    }

    const GameTexture* findOwned(const Mii::Character& rMii, u32 face, const void* pOwner, u32 most, bool* pFull) {
        *pFull = false;
        u32 mine = 0;
        Face* pOldest = nullptr;
        for (u32 i = 0; i < sCount; i++) {
            Face& rFace = sFaces[i];
            if (!rFace.loose || rFace.owner != pOwner) {
                continue;
            }
            if (rFace.face == face && memcmp(&rFace.mii, &rMii, sizeof(rMii)) == 0) {
                rFace.asked = sFrame;
                return rFace.drawn ? rFace.texture : nullptr;
            }
            mine++;
            if (sFrame - rFace.asked > cRest && (pOldest == nullptr || rFace.asked < pOldest->asked)) {
                pOldest = &rFace;
            }
        }
        Face* const pFace = mine >= most ? pOldest : newFace();
        if (pFace == nullptr) {
            *pFull = true;
            return nullptr;
        }
        if (mine >= most && pFace->waiting) {
            sWaiting--;
        }
        pFace->id[0] = '\0';
        pFace->mii = rMii;
        pFace->asked = sFrame;
        pFace->waiting = false;
        pFace->drawn = false;
        pFace->gone = false;
        pFace->pinned = false;
        pFace->face = static_cast< u8 >(face);
        pFace->loose = true;
        pFace->owner = pOwner;
        wait(*pFace);
        return nullptr;
    }

    void release(const void* pOwner) {
        for (u32 i = 0; i < sCount; i++) {
            Face& rFace = sFaces[i];
            if (rFace.loose && rFace.owner == pOwner) {
                rFace.owner = nullptr;
                rFace.asked = 0;
                if (rFace.waiting) {
                    rFace.waiting = false;
                    sWaiting--;
                }
            }
        }
    }

    u32 changes() {
        return Mii::generation();
    }

    const Mii::Parts* parts() {
        if (!sPartsTried) {
            sPartsTried = true;
            GameAssets::File file;
            if (GameAssets::open("/ObjectData/MiiFaceDatabase/MiiParts.npt", &file) && file.mLength != 0) {
                NebulaArena::CurrentScope scope(NebulaArena::kept());  // svc.state: a restore leaves them
                u8* const pBytes = new (64) u8[file.mLength];
                if (GameAssets::read(&file, pBytes, static_cast< s32 >(file.mLength), 0) == static_cast< s32 >(file.mLength)) {
                    sParts.init(pBytes, file.mLength);
                }
            }
        }
        return sParts.isReady() ? &sParts : nullptr;
    }

    void draw() {
        if (sCount == 0) {
            return;
        }
        sFrame++;
        follow();
        // The pictures drawn before went with the graphics device: each one shown is drawn again.
        if (const u32 device = NebulaHost::option(NEBULA_OPTION_DEVICES_REMADE); device != sDevice) {
            sDevice = device;
            for (u32 i = 0; i < sCount; i++) {
                if (sFaces[i].drawn && !sFaces[i].waiting) {
                    sFaces[i].waiting = true;
                    sWaiting++;
                }
            }
        }
        if (sWaiting == 0) {
            return;
        }
        const Mii::Parts* const pParts = parts();
        if (pParts == nullptr) {
            return;
        }
        NebulaArena::CurrentScope scope(NebulaArena::kept());  // svc.state: a restore leaves them
        const NebulaColor8 clear = {0, 0, 0, 0};
        u32 left = cDrawsAFrame;
        // The faces asked for latest first: those on the screen now.
        while (left != 0 && sWaiting != 0) {
            Face* pNext = nullptr;
            for (u32 i = 0; i < sCount; i++) {
                Face& rFace = sFaces[i];
                if (rFace.waiting && (pNext == nullptr || rFace.asked > pNext->asked)) {
                    pNext = &rFace;
                }
            }
            if (pNext == nullptr) {
                break;
            }
            if (pNext->texture == nullptr) {
                pNext->texture = GameTexture::createPixelTarget(cSide * 2, cSide * 2);
            }
            // The picture is named by its image (makeIcon opens the target pass of that name, at twice the size).
            Mii::makeIcon(pNext->texture->image(), pNext->mii, cSide, cSide, &clear, pParts, pNext->face, true);
            pNext->waiting = false;
            pNext->drawn = true;
            sWaiting--;
            left--;
        }
    }
}  // namespace NebulaMiiIcons
