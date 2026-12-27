#pragma once

#include <nebula_types.h>

class CollisionParts;
struct KCLFile;
class LiveActor;

// The scene's side of game.add_collider (LumaGameColliders.cpp): the actor its parts hang on and the parts made so
// far, in the scene's memory. It is kept apart from the mods' own table so that a save state, which puts the scene's
// memory and this file's pointer back, puts back exactly the parts that were there.
struct ColliderPart {
    CollisionParts* mParts;  // null: room reserved, not yet made
    KCLFile* mFile;
    u32* mList;
    u32 mRoom;  // triangles
    s32 mSlot;  // the collider that uses it; -1: free
};

struct ColliderWorld {
    static const u32 cParts = 256;
    LiveActor* mHost;
    u32 mCount;
    u32 mRoomUsed;  // triangles of all parts' room
    ColliderPart mPart[cParts];
};

extern ColliderWorld* gColliderWorld;  // null: the scene has none
