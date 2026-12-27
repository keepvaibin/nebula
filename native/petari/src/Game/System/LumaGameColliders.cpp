#include "Game/System/LumaGameMore.hpp"

#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Map/ColliderWorld.hpp"
#include "Game/Map/CollisionDirector.hpp"
#include "Game/Map/CollisionParts.hpp"
#include "Game/Map/KCollision.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util.hpp"
#include <cstdlib>
#include <initializer_list>
#include <cstring>

// game.add_collider and its two neighbours. A call checks and keeps what was asked; the stage's collision is changed
// only at the start of its own step (applyColliders, from CollisionDirector::movement), never while the game walks its
// lists. A part and its arrays are the scene's (ColliderWorld): a removed one's are used again, and they go with the
// scene. The table of who has which collider is the mods', and a save state does not put it back (stateRewound).
namespace luma {
    namespace game {
        namespace more {
            namespace {
                const f32 kPlaceMost = 10000000.0f;
                const f32 kSizeMost = 100000.0f;

                // The actor the parts hang on: it takes no message, draws nothing and never moves.
                class ColliderHost : public LiveActor {
                public:
                    ColliderHost() : LiveActor("NebulaCollider") {
                        initHitSensor(1);
                        MR::addHitSensorEye(this, "body", 8, 1.0f, Vec3f(0.0f, 0.0f, 0.0f));
                        MR::invalidateClipping(this);
                    }
                };

                struct Slot {
                    const LumaMod* mOwner;  // null: free
                    u32 mGeneration;
                    bool mAdd;     // asked for, not yet in the stage
                    bool mMove;    // moved since the last step
                    bool mRemove;  // to be taken out
                    f32 mPosition[3];
                    f32 mRotation[3];
                    f32* mPoints;  // 9 floats a triangle, kept (malloc) while the collider lives
                    u32 mTriangles;
                    u64 mSerial;  // the order colliders were added in
                };
                Slot sSlots[LUMA_GAME_COLLIDERS_MOST];
                u64 sSerial = 0;
                u64 sMark = 0;  // of the save state being restored
                bool sPending = false;

                bool finite3(const float* pValues, f32 most) {
                    for (u32 i = 0; i < 3; i++) {
                        if (!(pValues[i] >= -most && pValues[i] <= most)) {
                            return false;
                        }
                    }
                    return true;
                }

                LumaHandle handleOf(u32 slot) {
                    return (static_cast< LumaHandle >(sSlots[slot].mGeneration) << 16) | (0x6C00u + slot);
                }

                Slot* slotOf(const LumaMod* pMod, LumaHandle handle) {
                    const u32 low = static_cast< u32 >(handle & 0xFFFFu);
                    if (low < 0x6C00u || low >= 0x6C00u + LUMA_GAME_COLLIDERS_MOST) {
                        return nullptr;
                    }
                    Slot& rSlot = sSlots[low - 0x6C00u];
                    if (rSlot.mOwner != pMod || rSlot.mRemove || handleOf(low - 0x6C00u) != handle) {
                        return nullptr;
                    }
                    return &rSlot;
                }

                // The corners of triangle t of pPoints; with `outward` it is turned to face away from the middle.
                void putTriangle(f32* pPoints, u32 t, const Vec3f& rA, const Vec3f& rB, const Vec3f& rC, bool outward) {
                    const Vec3f* corners[3] = {&rA, &rB, &rC};
                    if (outward) {
                        Vec3f ab(rB);
                        ab -= rA;
                        Vec3f ac(rC);
                        ac -= rA;
                        const Vec3f normal = ab.cross(ac);
                        if (normal.x * (rA.x + rB.x + rC.x) + normal.y * (rA.y + rB.y + rC.y) + normal.z * (rA.z + rB.z + rC.z) < 0.0f) {
                            corners[1] = &rC;
                            corners[2] = &rB;
                        }
                    }
                    for (u32 i = 0; i < 3; i++) {
                        pPoints[t * 9 + i * 3 + 0] = corners[i]->x;
                        pPoints[t * 9 + i * 3 + 1] = corners[i]->y;
                        pPoints[t * 9 + i * 3 + 2] = corners[i]->z;
                    }
                }

                void makeBox(f32* pPoints, const f32* pHalf) {
                    Vec3f corner[8];
                    for (u32 i = 0; i < 8; i++) {
                        corner[i].set((i & 1) ? pHalf[0] : -pHalf[0], (i & 2) ? pHalf[1] : -pHalf[1], (i & 4) ? pHalf[2] : -pHalf[2]);
                    }
                    static const u8 cFaces[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}};
                    u32 t = 0;
                    for (const auto& face : cFaces) {
                        putTriangle(pPoints, t++, corner[face[0]], corner[face[1]], corner[face[2]], true);
                        putTriangle(pPoints, t++, corner[face[0]], corner[face[2]], corner[face[3]], true);
                    }
                }

                void splitFace(f32* pPoints, u32* pCount, f32 radius, const Vec3f& rA, const Vec3f& rB, const Vec3f& rC, u32 depth) {
                    if (depth == 0) {
                        Vec3f a(rA);
                        a *= radius;
                        Vec3f b(rB);
                        b *= radius;
                        Vec3f c(rC);
                        c *= radius;
                        putTriangle(pPoints, (*pCount)++, a, b, c, true);
                        return;
                    }
                    Vec3f ab(rA);
                    ab += rB;
                    MR::normalizeOrZero(&ab);
                    Vec3f bc(rB);
                    bc += rC;
                    MR::normalizeOrZero(&bc);
                    Vec3f ca(rC);
                    ca += rA;
                    MR::normalizeOrZero(&ca);
                    splitFace(pPoints, pCount, radius, rA, ab, ca, depth - 1);
                    splitFace(pPoints, pCount, radius, ab, rB, bc, depth - 1);
                    splitFace(pPoints, pCount, radius, ca, bc, rC, depth - 1);
                    splitFace(pPoints, pCount, radius, ab, bc, ca, depth - 1);
                }

                // An octahedron, each face split twice over: 128 triangles.
                void makeSphere(f32* pPoints, f32 radius) {
                    u32 count = 0;
                    for (u32 i = 0; i < 8; i++) {
                        const Vec3f x((i & 1) ? 1.0f : -1.0f, 0.0f, 0.0f);
                        const Vec3f y(0.0f, (i & 2) ? 1.0f : -1.0f, 0.0f);
                        const Vec3f z(0.0f, 0.0f, (i & 4) ? 1.0f : -1.0f);
                        splitFace(pPoints, &count, radius, x, y, z, 2);
                    }
                }

                // The arrays and the one-leaf octree of the slot's triangles, as DynamicCollisionObj makes its own.
                void writeModel(const Slot& rSlot, ColliderPart& rPart) {
                    KCLFile* pFile = rPart.mFile;
                    const u32 count = rSlot.mTriangles;
                    Vec3f min(rSlot.mPoints[0], rSlot.mPoints[1], rSlot.mPoints[2]);
                    Vec3f max(min);
                    for (u32 i = 0; i < count; i++) {
                        const f32* p = rSlot.mPoints + i * 9;
                        const Vec3f v1(p[0], p[1], p[2]);
                        const Vec3f v2(p[3], p[4], p[5]);
                        const Vec3f v3(p[6], p[7], p[8]);
                        for (const Vec3f* pCorner : {&v1, &v2, &v3}) {
                            min.x = pCorner->x < min.x ? pCorner->x : min.x;
                            min.y = pCorner->y < min.y ? pCorner->y : min.y;
                            min.z = pCorner->z < min.z ? pCorner->z : min.z;
                            max.x = pCorner->x > max.x ? pCorner->x : max.x;
                            max.y = pCorner->y > max.y ? pCorner->y : max.y;
                            max.z = pCorner->z > max.z ? pCorner->z : max.z;
                        }
                        Vec3f side(v3);
                        side -= v1;
                        Vec3f a(side);
                        Vec3f b(v2);
                        b -= v1;
                        Vec3f c(v3);
                        c -= v2;
                        MR::normalizeOrZero(&a);
                        MR::normalizeOrZero(&b);
                        MR::normalizeOrZero(&c);
                        Vec3f face = b.cross(a);
                        MR::normalizeOrZero(&face);
                        Vec3f edgeA = (-a).cross(face);
                        Vec3f edgeB = b.cross(face);
                        Vec3f edgeC = c.cross(face);
                        MR::normalizeOrZero(&edgeA);
                        MR::normalizeOrZero(&edgeB);
                        MR::normalizeOrZero(&edgeC);
                        pFile->mPos[i] = v1;
                        pFile->mNorms[i * 4 + 0] = face;
                        pFile->mNorms[i * 4 + 1] = edgeA;
                        pFile->mNorms[i * 4 + 2] = edgeB;
                        pFile->mNorms[i * 4 + 3] = edgeC;
                        MR::vecKillElement(side, c, &side);
                        KC_PrismData& rPrism = pFile->mPrisms[i + 1];
                        rPrism.mHeight = side.length();
                        rPrism.mPositionIndex = i;
                        rPrism.mNormalIndex = i * 4;
                        rPrism.mEdgeIndices[0] = i * 4 + 1;
                        rPrism.mEdgeIndices[1] = i * 4 + 2;
                        rPrism.mEdgeIndices[2] = i * 4 + 3;
                        rPrism.mAttribute = i + 1;
                    }
                    rPart.mList[0] = 0;  // not read
                    for (u32 i = 0; i < count; i++) {
                        rPart.mList[i + 1] = count - i;
                    }
                    rPart.mList[count + 1] = 0;
                    pFile->mTriangleNum = static_cast< s32 >(count);

                    // The one block's width: the highest bit of the largest extent.
                    const f32 extent[3] = {max.x - min.x, max.y - min.y, max.z - min.z};
                    s32 masks[3];
                    u32 widest = 31;
                    for (u32 k = 0; k < 3; k++) {
                        const u32 whole = extent[k] >= 1.0f ? static_cast< u32 >(extent[k]) : 1u;
                        const u32 zeros = static_cast< u32 >(__builtin_clz(whole));
                        masks[k] = static_cast< s32 >(~(0xFFFFFFFFu >> zeros));
                        widest = zeros < widest ? zeros : widest;
                    }
                    pFile->mXMask = masks[0];
                    pFile->mYMask = masks[1];
                    pFile->mZMask = masks[2];
                    pFile->mBlockWidthShift = static_cast< s32 >(33 - widest);
                    pFile->mMin = min;
                }

                void matrixOf(const Slot& rSlot, Pos3f* pMtx) {
                    MR::makeMtxTR(pMtx->toMtxPtr(), rSlot.mPosition[0], rSlot.mPosition[1], rSlot.mPosition[2], rSlot.mRotation[0],
                                  rSlot.mRotation[1], rSlot.mRotation[2]);
                }

                ColliderPart* partOf(s32 slot) {
                    for (u32 i = 0; gColliderWorld != nullptr && i < gColliderWorld->mCount; i++) {
                        if (gColliderWorld->mPart[i].mSlot == slot) {
                            return &gColliderWorld->mPart[i];
                        }
                    }
                    return nullptr;
                }

                // Room for `triangles` for the slot: the smallest free part that has it, else a new one. False: the
                // scene's room is spent.
                bool reserve(s32 slot, u32 triangles) {
                    if (gColliderWorld == nullptr) {
                        NebulaArena* const pScene = Arenas::scene();
                        if (pScene == nullptr) {
                            return false;
                        }
                        const NebulaArena::CurrentScope scope(pScene);
                        gColliderWorld = new ColliderWorld();
                        gColliderWorld->mHost = nullptr;
                        gColliderWorld->mCount = 0;
                        gColliderWorld->mRoomUsed = 0;
                    }
                    ColliderPart* pBest = nullptr;
                    for (u32 i = 0; i < gColliderWorld->mCount; i++) {
                        ColliderPart& rPart = gColliderWorld->mPart[i];
                        if (rPart.mSlot < 0 && rPart.mRoom >= triangles && (pBest == nullptr || rPart.mRoom < pBest->mRoom)) {
                            pBest = &rPart;
                        }
                    }
                    if (pBest == nullptr) {
                        if (gColliderWorld->mCount >= ColliderWorld::cParts ||
                            gColliderWorld->mRoomUsed + triangles > LUMA_GAME_COLLIDER_TRIANGLES_ALL_MOST) {
                            return false;
                        }
                        pBest = &gColliderWorld->mPart[gColliderWorld->mCount++];
                        *pBest = ColliderPart{nullptr, nullptr, nullptr, triangles, -1};
                        gColliderWorld->mRoomUsed += triangles;
                    }
                    pBest->mSlot = slot;
                    return true;
                }

                void build(Slot& rSlot, ColliderPart& rPart) {
                    if (rPart.mParts == nullptr) {
                        const u32 room = rPart.mRoom;
                        rPart.mFile = new KCLFile();
                        rPart.mFile->mPos = new Vec3f[room];
                        rPart.mFile->mNorms = new Vec3f[room * 4];
                        rPart.mFile->mPrisms = new KC_PrismData[room + 1];
                        u32* pOctree = new u32[1];
                        pOctree[0] = 1u << 31;
                        rPart.mFile->mOctree = pOctree;
                        rPart.mList = new u32[room + 2];
                        rPart.mFile->mLists = rPart.mList;
                        rPart.mFile->mThickness = 40.0f;
                        rPart.mFile->mBlockXShift = -1;
                        rPart.mFile->mBlockXYShift = -1;
                        writeModel(rSlot, rPart);
                        Pos3f mtx;
                        matrixOf(rSlot, &mtx);
                        rPart.mParts = new CollisionParts();
                        rPart.mParts->init(mtx, gColliderWorld->mHost->getSensor("body"), rPart.mFile, nullptr, CollisionCategory_Map, true);
                    } else {
                        writeModel(rSlot, rPart);
                    }
                    Pos3f mtx;
                    matrixOf(rSlot, &mtx);
                    rPart.mParts->resetAllMtxPrivate(mtx);
                    rPart.mParts->mServer->calcFarthestVertexDistance();
                    rPart.mParts->updateBoundingSphereRange(Vec3f(1.0f, 1.0f, 1.0f));
                    MR::validateCollisionParts(rPart.mParts);
                }

                void release(Slot& rSlot) {
                    free(rSlot.mPoints);
                    rSlot.mPoints = nullptr;
                    rSlot.mOwner = nullptr;
                    rSlot.mAdd = rSlot.mMove = rSlot.mRemove = false;
                    rSlot.mGeneration++;
                }
            }  // namespace

            void applyColliders() {
                if (!sPending) {
                    return;
                }
                sPending = false;
                NebulaArena* const pScene = Arenas::scene();
                if (pScene == nullptr || !inStage()) {
                    sPending = true;
                    return;
                }
                const NebulaArena::CurrentScope scope(pScene);
                for (Slot& rSlot : sSlots) {
                    if (rSlot.mOwner == nullptr) {
                        continue;
                    }
                    ColliderPart* const pPart = partOf(static_cast< s32 >(&rSlot - sSlots));
                    if (rSlot.mRemove) {
                        if (pPart != nullptr) {
                            if (pPart->mParts != nullptr && !rSlot.mAdd) {
                                MR::invalidateCollisionParts(pPart->mParts);
                            }
                            pPart->mSlot = -1;
                        }
                        release(rSlot);
                    } else if (pPart != nullptr && rSlot.mAdd) {
                        if (gColliderWorld->mHost == nullptr) {
                            gColliderWorld->mHost = new ColliderHost();
                        }
                        build(rSlot, *pPart);
                        rSlot.mAdd = rSlot.mMove = false;
                    } else if (pPart != nullptr && rSlot.mMove) {
                        Pos3f mtx;
                        matrixOf(rSlot, &mtx);
                        pPart->mParts->setMtx(mtx);
                        pPart->mParts->mIsUpdateOnce = true;
                        rSlot.mMove = false;
                    }
                }
            }

            void removeColliders(const LumaMod* pMod) {
                for (Slot& rSlot : sSlots) {
                    if (rSlot.mOwner == pMod) {
                        rSlot.mRemove = true;
                        sPending = true;
                    }
                }
            }

            void forgetColliders() {
                for (Slot& rSlot : sSlots) {
                    if (rSlot.mOwner != nullptr) {
                        release(rSlot);
                    }
                }
                gColliderWorld = nullptr;
                sPending = false;
            }

            u64 colliderStateMark() {
                return sSerial;
            }

            // Before a save state is put back: what was added since it was taken goes.
            void colliderStateRewinding(u64 mark) {
                sMark = mark;
                for (Slot& rSlot : sSlots) {
                    if (rSlot.mOwner != nullptr && (rSlot.mRemove || rSlot.mSerial > sMark)) {
                        release(rSlot);
                    }
                }
            }

            // After: the scene holds the parts as they were then. All are taken out, and each collider that lives on is
            // made again at the next step, where the mod last put it.
            void colliderStateRewound() {
                for (u32 i = 0; gColliderWorld != nullptr && i < gColliderWorld->mCount; i++) {
                    ColliderPart& rPart = gColliderWorld->mPart[i];
                    if (rPart.mParts != nullptr) {
                        MR::invalidateCollisionParts(rPart.mParts);
                    }
                    rPart.mSlot = -1;
                }
                for (Slot& rSlot : sSlots) {
                    if (rSlot.mOwner == nullptr) {
                        continue;
                    }
                    if (reserve(static_cast< s32 >(&rSlot - sSlots), rSlot.mTriangles)) {
                        rSlot.mAdd = true;
                        sPending = true;
                    } else {
                        release(rSlot);
                    }
                }
            }

            int32_t addCollider(const LumaMod* pMod, const LumaGameColliderDesc* pDesc, LumaGameCollider* pOut) {
                const char* const pWhere = "game.add_collider";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                LumaGameColliderDesc desc;
                if (pDesc == nullptr || luma_struct_size(sKernel, pMod, pDesc, &size) != LUMA_OK || size < sizeof(desc) ||
                    sKernel->copy_in(pMod, &desc, pDesc, sizeof(desc)) != LUMA_OK || desc.shape > LUMA_GAME_COLLIDER_MESH) {
                    return badArgument(pMod, pWhere, "desc");
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (!finite3(desc.position, kPlaceMost)) {
                    return badArgument(pMod, pWhere, "position");
                }
                if (!finite3(desc.rotation, kPlaceMost)) {
                    return badArgument(pMod, pWhere, "rotation");
                }
                const float* const pVertices = desc.coords;
                const uint32_t vertexFloats = desc.coord_count;
                const uint32_t* const pIndices = desc.corners;
                const uint32_t indexCount = desc.corner_count;
                u32 triangles = 0;
                if (desc.shape == LUMA_GAME_COLLIDER_BOX) {
                    for (u32 k = 0; k < 3; k++) {
                        if (!(desc.half_size[k] >= 1.0f && desc.half_size[k] <= kSizeMost)) {
                            return badArgument(pMod, pWhere, "half_size");
                        }
                    }
                    triangles = 12;
                } else if (desc.shape == LUMA_GAME_COLLIDER_SPHERE) {
                    if (!(desc.radius >= 1.0f && desc.radius <= kSizeMost)) {
                        return badArgument(pMod, pWhere, "radius");
                    }
                    triangles = 128;
                }
                if (desc.shape == LUMA_GAME_COLLIDER_MESH) {
                    if (pIndices == nullptr || indexCount == 0 || indexCount % 3 != 0) {
                        return badArgument(pMod, pWhere, "corners");
                    }
                    if (pVertices == nullptr || vertexFloats < 9 || vertexFloats % 3 != 0) {
                        return badArgument(pMod, pWhere, "coords");
                    }
                    triangles = indexCount / 3;
                    if (triangles > LUMA_GAME_COLLIDER_TRIANGLES_MOST || vertexFloats > LUMA_GAME_COLLIDER_TRIANGLES_MOST * 9u) {
                        report(pMod, pWhere, 104u, "2048");
                        return LUMA_E_LIMIT;
                    }
                } else if (pVertices != nullptr || pIndices != nullptr || vertexFloats != 0 || indexCount != 0) {
                    return badArgument(pMod, pWhere, "coords");
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                Slot* pSlot = nullptr;
                for (Slot& rSlot : sSlots) {
                    if (rSlot.mOwner == nullptr) {
                        pSlot = &rSlot;
                        break;
                    }
                }
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 104u, "128");
                    return LUMA_E_LIMIT;
                }
                f32* const pPoints = static_cast< f32* >(malloc(static_cast< size_t >(triangles) * 9 * sizeof(f32)));
                if (pPoints == nullptr) {
                    report(pMod, pWhere, 104u, "memory");
                    return LUMA_E_LIMIT;
                }
                if (desc.shape == LUMA_GAME_COLLIDER_BOX) {
                    makeBox(pPoints, desc.half_size);
                } else if (desc.shape == LUMA_GAME_COLLIDER_SPHERE) {
                    makeSphere(pPoints, desc.radius);
                } else {
                    const u32 points = vertexFloats / 3;
                    for (u32 t = 0; t < triangles; t++) {
                        u32 index[3];
                        Vec3f corner[3];
                        const char* pFault = nullptr;
                        if (sKernel->copy_in(pMod, index, pIndices + t * 3, sizeof(index)) != LUMA_OK) {
                            pFault = "corners";
                        }
                        for (u32 i = 0; i < 3 && pFault == nullptr; i++) {
                            float point[3];
                            if (index[i] >= points) {
                                pFault = "corners";
                            } else if (sKernel->copy_in(pMod, point, pVertices + index[i] * 3, sizeof(point)) != LUMA_OK ||
                                       !finite3(point, kSizeMost)) {
                                pFault = "coords";
                            } else {
                                corner[i].set(point[0], point[1], point[2]);
                            }
                        }
                        if (pFault == nullptr) {
                            Vec3f ab(corner[1]);
                            ab -= corner[0];
                            Vec3f ac(corner[2]);
                            ac -= corner[0];
                            // Twice its area, in square units: a line or a point has no face.
                            if (ab.cross(ac).length() < 1.0f) {
                                pFault = "triangle";
                            }
                        }
                        if (pFault != nullptr) {
                            free(pPoints);
                            return badArgument(pMod, pWhere, pFault);
                        }
                        putTriangle(pPoints, t, corner[0], corner[1], corner[2], false);
                    }
                }
                const u32 slot = static_cast< u32 >(pSlot - sSlots);
                if (!reserve(static_cast< s32 >(slot), triangles)) {
                    free(pPoints);
                    report(pMod, pWhere, 104u, "16384");
                    return LUMA_E_LIMIT;
                }
                pSlot->mOwner = pMod;
                pSlot->mSerial = ++sSerial;
                pSlot->mAdd = true;
                memcpy(pSlot->mPosition, desc.position, sizeof(pSlot->mPosition));
                memcpy(pSlot->mRotation, desc.rotation, sizeof(pSlot->mRotation));
                pSlot->mPoints = pPoints;
                pSlot->mTriangles = triangles;
                sPending = true;
                const LumaGameCollider handle = handleOf(slot);
                return luma_value_out(sKernel, pMod, pOut, handle) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t moveCollider(const LumaMod* pMod, LumaGameCollider collider, const float position[3], const float rotation[3]) {
                const char* const pWhere = "game.move_collider";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, collider);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                float place[3];
                float turn[3];
                if (position == nullptr || sKernel->copy_in(pMod, place, position, sizeof(place)) != LUMA_OK || !finite3(place, kPlaceMost)) {
                    return badArgument(pMod, pWhere, "position");
                }
                if (rotation == nullptr || sKernel->copy_in(pMod, turn, rotation, sizeof(turn)) != LUMA_OK || !finite3(turn, kPlaceMost)) {
                    return badArgument(pMod, pWhere, "rotation");
                }
                memcpy(pSlot->mPosition, place, sizeof(place));
                memcpy(pSlot->mRotation, turn, sizeof(turn));
                pSlot->mMove = true;
                sPending = true;
                return LUMA_OK;
            }

            int32_t removeCollider(const LumaMod* pMod, LumaGameCollider collider) {
                const char* const pWhere = "game.remove_collider";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, collider);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                pSlot->mRemove = true;
                sPending = true;
                return LUMA_OK;
            }
        }  // namespace more
    }
}
