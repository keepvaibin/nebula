#pragma once

#include "Game/LiveActor/LiveActor.hpp"

class Material;
class MaterialEntry;
class ModelData;
class Model;
class MeshEntry;
// class LiveActor;
class ActorLightCtrl;

// A mesh of one actor in a drawer. Packets of one light run together and the run's first (its head) loads the light for
// all; the order is a list and the heads their own list, so adding, removing and moving one moves no other (P-038).
struct PacketInfo {
    MeshEntry* mShapePacket;  // null while unused
    ActorLightCtrl* mLightLoader;  // a head's light; null inside a run
    ActorLightCtrl* mLightCtrl;
    s32 mPrev;  // the packets before and after in draw order, -1 at the ends; mNext also links the unused ones
    s32 mNext;
    s32 mHeadPrev;  // a head's neighbours among the heads, in draw order
    s32 mHeadNext;
};

class DrawBufferShapeDrawer {
public:
    DrawBufferShapeDrawer(Material*, MaterialEntry*);

    void init(s32 maxActors);
    void reserve(s32 maxActors);
    void swap(DrawBufferShapeDrawer*);
    void draw() const;
    void add(const MeshEntry*, const ActorLightCtrl*);
    void remove(const MeshEntry*);
    // The light's packets out and in again; pHint is one of them (its actor's mesh of this drawer's first material).
    void resetLightSort(const ActorLightCtrl*, const MeshEntry* pHint);

    Material* mMaterial;
    MaterialEntry* mMatPacket;
    s32 mNumShapes;
    s32 mMaxPackets;
    s32 mNumPackets;
    PacketInfo* mPackets;  // mMaxPackets: in use from mFirst in draw order, unused from mFree

private:
    s32 find(const MeshEntry*) const;
    void link(s32 at, s32 before);
    void unlink(s32 at);
    void unlinkHead(s32 at);
    void freeFrom(s32 first, s32 end);

    s32 mFirst;
    s32 mLast;
    s32 mFirstHead;
    s32 mLastHead;
    s32 mFree;
    bool mTwice;  // a mesh was added twice: found by the walk, the first in draw order, from then on
};

class DrawBuffer {
public:
    DrawBuffer(Model* pModel);

    void init(int maxActors);
    // Room for more actors after init (actors made mid-scene).
    void reserve(int maxActors);
    void add(const LiveActor*);
    void remove(const LiveActor*);
    void resetLightSort(const ActorLightCtrl*);
    void drawOpa() const;
    void drawXlu() const;
    void initTable();
    void sortShapeDrawer(s32, s32);

    DrawBufferShapeDrawer* getShapeDrawerByMatNo(int matNo) const {
        return mShapeDrawers[mMaterialNos[matNo]];
    }

    DrawBufferShapeDrawer* getShapeDrawerByIndex(int index) const {
        return mShapeDrawers[index];
    }

    ModelData* mModelData;
    Model* mModel;
    u32 mMaxActors;
    s32 mNumActors;
    s32 mNumMaterials;
    s32* mMaterialNos;
    s32 mNumShapeDrawers;
    s32 mNumOpaShapeDrawers;
    DrawBufferShapeDrawer** mShapeDrawers;
    s32* mDrawerMaterials;  // each drawer's first material
};
