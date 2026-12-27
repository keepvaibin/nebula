#include "Game/Render/Model.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/Transform.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/CameraUtil.hpp"
#include <nebula_cooked_texture.h>
#include <nebula_geometry.hpp>
#include <string.h>

extern "C" const NebulaHostServices* nebula_host(void);

namespace Skeleton {

    void initBasic(State& rS, const Vec& rScale, const Mtx& rMtx) {
        Vec unitScale = {1.0f, 1.0f, 1.0f};
        rS.mCurrentS = rScale;
        rS.mParentS = unitScale;
        NebulaMtxApplyScale(rMtx, rS.mCurrentMtx, rScale.x, rScale.y, rScale.z);
    }

    void initSoftimage(State& rS, const Vec& rScale, const Mtx& rMtx) {
        rS.mCurrentS = rScale;
        NebulaMtxCopy(rMtx, rS.mCurrentMtx);
    }

    void initMaya(State& rS, const Vec& rScale, const Mtx& rMtx) {
        rS.mParentS = (Vec){1.0f, 1.0f, 1.0f};
        rS.mCurrentS = rScale;
        NebulaMtxApplyScale(rMtx, rS.mCurrentMtx, rScale.x, rScale.y, rScale.z);
    }

    namespace {
        inline bool isScaleOne(const Vec& rScale) {
            return rScale.x == 1.0f && rScale.y == 1.0f && rScale.z == 1.0f;
        }
    }  // namespace

    void calcBasic(State& rS, const TransformInfo& rInfo) {
        const u32 joint = rS.mJoint->getJntNo();
        MtxPtr anmMtx = rS.mModel->poseMtx(joint);

        rS.mCurrentS.x *= rInfo.mScale.x;
        rS.mCurrentS.y *= rInfo.mScale.y;
        rS.mCurrentS.z *= rInfo.mScale.z;
        translateRotateMtx(rInfo, anmMtx);

        if (!isScaleOne(rS.mCurrentS)) {
            rS.mModel->setScaleFlag(joint, 0);
            NebulaMtxApplyScale(anmMtx, anmMtx, rInfo.mScale.x, rInfo.mScale.y, rInfo.mScale.z);
        } else {
            rS.mModel->setScaleFlag(joint, 1);
        }

        NebulaMtxConcat(rS.mCurrentMtx, anmMtx, rS.mCurrentMtx);
        NebulaMtxCopy(rS.mCurrentMtx, anmMtx);
    }

    void calcSoftimage(State& rS, const TransformInfo& rInfo) {
        const u32 joint = rS.mJoint->getJntNo();
        MtxPtr anmMtx = rS.mModel->poseMtx(joint);

        translateRotateMtx(rInfo.mRotation.x, rInfo.mRotation.y, rInfo.mRotation.z, rInfo.mTranslate.x * rS.mCurrentS.x,
                           rInfo.mTranslate.y * rS.mCurrentS.y, rInfo.mTranslate.z * rS.mCurrentS.z, anmMtx);
        NebulaMtxConcat(rS.mCurrentMtx, anmMtx, rS.mCurrentMtx);

        rS.mCurrentS.x *= rInfo.mScale.x;
        rS.mCurrentS.y *= rInfo.mScale.y;
        rS.mCurrentS.z *= rInfo.mScale.z;

        if (!isScaleOne(rS.mCurrentS)) {
            rS.mModel->setScaleFlag(joint, 0);
            NebulaMtxApplyScale(rS.mCurrentMtx, anmMtx, rS.mCurrentS.x, rS.mCurrentS.y, rS.mCurrentS.z);
            anmMtx[0][3] = rS.mCurrentMtx[0][3];
            anmMtx[1][3] = rS.mCurrentMtx[1][3];
            anmMtx[2][3] = rS.mCurrentMtx[2][3];
        } else {
            rS.mModel->setScaleFlag(joint, 1);
            NebulaMtxCopy(rS.mCurrentMtx, anmMtx);
        }
    }

    void calcMaya(State& rS, const TransformInfo& rInfo) {
        Joint* pJoint = rS.mJoint;
        const u32 joint = pJoint->getJntNo();
        MtxPtr anmMtx = rS.mModel->poseMtx(joint);

        translateRotateMtx(rInfo, anmMtx);

        if (isScaleOne(rInfo.mScale)) {
            rS.mModel->setScaleFlag(joint, 1);
        } else {
            rS.mModel->setScaleFlag(joint, 0);
            NebulaMtxApplyScale(anmMtx, anmMtx, rInfo.mScale.x, rInfo.mScale.y, rInfo.mScale.z);
        }

        if (pJoint->getScaleCompensate() == 1) {
            Vec inverseScale;
            inverseScale.x = fastReciprocal(rS.mParentS.x);
            inverseScale.y = fastReciprocal(rS.mParentS.y);
            inverseScale.z = fastReciprocal(rS.mParentS.z);

            anmMtx[0][0] *= inverseScale.x;
            anmMtx[0][1] *= inverseScale.x;
            anmMtx[0][2] *= inverseScale.x;
            anmMtx[1][0] *= inverseScale.y;
            anmMtx[1][1] *= inverseScale.y;
            anmMtx[1][2] *= inverseScale.y;
            anmMtx[2][0] *= inverseScale.z;
            anmMtx[2][1] *= inverseScale.z;
            anmMtx[2][2] *= inverseScale.z;
        }

        NebulaMtxConcat(rS.mCurrentMtx, anmMtx, rS.mCurrentMtx);
        NebulaMtxCopy(rS.mCurrentMtx, anmMtx);

        rS.mParentS.x = rInfo.mScale.x;
        rS.mParentS.y = rInfo.mScale.y;
        rS.mParentS.z = rInfo.mScale.z;
    }

    struct Saved {
        Mtx mMtx;
        Vec mS;
        Vec mParentS;
        MtxCalc* mPreviousCalc;
        JointCallBack mCallBack;
    };

    void reserve(State& rS, u32 joints) {
        if (rS.mStackRoom < joints) {
            // The room is raised only once the larger block is had: a failed realloc keeps the old block (P-255).
            const NebulaHostServices* pHost = nebula_host();
            const u32 room = joints * 2u;
            Saved* pGrown = static_cast< Saved* >(pHost->heap_realloc(pHost->user, rS.mStack, room * sizeof(Saved)));
            if (pGrown == nullptr) {
                NEBULA_PANIC("out of memory: the skeleton's stack of %u joints", room);
            }
            rS.mStack = pGrown;
            rS.mStackRoom = room;
        }
    }

    void evaluate(State& rS, Model* pModel, const Vec& rScale, const Mtx& rMtx, bool waited, MtxCalc* pRoot) {
        ModelData* pData = pModel->getModelData();
        if (pData->getJointCount() == 0) {
            return;
        }
        reserve(rS, pData->getJointCount());
        rS.mModel = pModel;
        MtxCalc* pBasic = pData->getBasicMtxCalc();
        pBasic->init(rS, rScale, rMtx);
        rS.mCurrentMtxCalc = pBasic;

        const u32 count = pData->mView.step_count;
        Saved* pTop = rS.mStack;
        for (u32 i = 0; i < count; i++) {
            const NebulaModelStep& rStep = pData->entry< NebulaModelStep >(pData->mView.steps_at, pData->mView.step_stride, i);
            Joint* pJoint = pData->getJointAt(rStep.joint);
            if (rStep.op == NEBULA_STEP_ENTER) {
                NebulaMtxCopy(rS.mCurrentMtx, pTop->mMtx);
                pTop->mS = rS.mCurrentS;
                pTop->mParentS = rS.mParentS;
                pTop->mPreviousCalc = nullptr;
                MtxCalc* pCalc = waited ? (rStep.joint == 0 ? pRoot : nullptr) : pJoint->getMtxCalc();
                if (pCalc != nullptr) {
                    pTop->mPreviousCalc = rS.mCurrentMtxCalc;
                    rS.mJoint = pJoint;
                    rS.mCurrentMtxCalc = pCalc;
                    pCalc->calc(rS);
                } else if (rS.mCurrentMtxCalc != nullptr) {
                    rS.mJoint = pJoint;
                    rS.mCurrentMtxCalc->calc(rS);
                }
                JointCallBack callBack = pJoint->getCallBack();
                pTop->mCallBack = callBack;
                if (callBack != nullptr) {
                    callBack(pJoint, 0);
                }
                pTop++;
            } else {
                pTop--;
                NebulaMtxCopy(pTop->mMtx, rS.mCurrentMtx);
                rS.mCurrentS = pTop->mS;
                rS.mParentS = pTop->mParentS;
                if (pTop->mPreviousCalc != nullptr) {
                    rS.mCurrentMtxCalc = pTop->mPreviousCalc;
                }
                if (pTop->mCallBack != nullptr) {
                    pTop->mCallBack(pJoint, 1);
                }
            }
        }
    }
}  // namespace Skeleton

namespace ModelSys {
    Mtx mViewMtx;
    ItemBuffer* mDrawBuffer[2];
    u32 mViewRole;
    u32 mEntryNum;
    const f32 (*mViewOverride)[4] = nullptr;
    u32 mViewOverrideRole = NEBULA_CAMERA_OTHER;
    void (*mViewEffect)(u8 camera, Mtx44 out) = nullptr;

    u32 currentCamera() {
        return Frame::camera(mViewMtx, mViewRole);
    }
}  // namespace ModelSys

MaterialEntry::MaterialEntry() {
    mNext = nullptr;
    mFirstChild = nullptr;
    mInitMeshEntry = nullptr;
    mMeshEntry = nullptr;
    mMaterial = nullptr;
    mMaterialID = NEBULA_NONE32;
}

void MaterialEntry::addMeshEntry(MeshEntry* pEntry) {
    if (mMeshEntry == nullptr) {
        mMeshEntry = pEntry;
    } else {
        pEntry->mNext = mMeshEntry;
        mMeshEntry = pEntry;
    }
}

bool MaterialEntry::isSame(const MaterialEntry* pOther) const {
    return mMaterialID == pOther->mMaterialID && (mMaterialID >> 31) == 0;
}

int MaterialEntry::entry(ItemBuffer* pBuffer) {
    switch (pBuffer->mSortMode) {
    case ItemBuffer::SortMode_Non:
        return pBuffer->entryNonSort(this);
    case ItemBuffer::SortMode_Mat:
    case ItemBuffer::SortMode_MatAnm:
    default:
        return pBuffer->entryMatSort(this);
    }
}

void MaterialEntry::draw() {
    MaterialDraw draw;
    draw.send(mMaterial);
    for (MeshEntry* pShape = mMeshEntry; pShape != nullptr; pShape = pShape->mNext) {
        draw.sendOwn(pShape->mMaterial, mMaterial);
        if (!pShape->isHidden() && pShape->mMesh != nullptr) {
            draw.draw(pShape->mModel, pShape->mMesh);
        }
    }
}

ItemBuffer::ItemBuffer() {
    mDrawMode = DrawMode_Head;
    mSortMode = SortMode_Mat;
    mEntries = nullptr;
    mScratch = nullptr;
    mEntryCount = 0;
    mEntryRoom = 0;
    mSame = nullptr;
    mSameMask = 0;
    mSameCount = 0;
    mStamp = 1;
}

ItemBuffer::~ItemBuffer() {
    delete[] mEntries;
    delete[] mScratch;
    delete[] mSame;
}

void ItemBuffer::frameInit() {
    mEntryCount = 0;
    mSameCount = 0;
    if (++mStamp == 0) {
        for (u32 i = 0; mSame != nullptr && i <= mSameMask; i++) {
            mSame[i].mStamp = 0;
        }
        mStamp = 1;
    }
}

static u32 sameSlot(u64 key, u32 mask) {
    return static_cast< u32 >((key * 0x9E3779B97F4A7C15ull) >> 32) & mask;
}

MaterialEntry* ItemBuffer::findSame(u64 key) const {
    if (mSame == nullptr) {
        return nullptr;
    }
    for (u32 i = sameSlot(key, mSameMask); mSame[i].mStamp == mStamp; i = (i + 1) & mSameMask) {
        if (mSame[i].mKey == key) {
            return mSame[i].mEntry;
        }
    }
    return nullptr;
}

void ItemBuffer::keepSame(u64 key, MaterialEntry* pEntry) {
    // At most half full, so a probe ends at a free slot.
    if ((mSameCount + 1) * 2 > mSameMask + 1 || mSame == nullptr) {
        const u32 room = mSame != nullptr ? (mSameMask + 1) * 2 : 128;
        Same* pSame = new (NebulaArena::findFromRoot(this), 0) Same[room]();
        for (u32 i = 0; mSame != nullptr && i <= mSameMask; i++) {
            if (mSame[i].mStamp == mStamp) {
                u32 at = sameSlot(mSame[i].mKey, room - 1);
                while (pSame[at].mStamp == mStamp) {
                    at = (at + 1) & (room - 1);
                }
                pSame[at] = mSame[i];
            }
        }
        delete[] mSame;
        mSame = pSame;
        mSameMask = room - 1;
    }
    u32 at = sameSlot(key, mSameMask);
    while (mSame[at].mStamp == mStamp) {
        at = (at + 1) & mSameMask;
    }
    mSame[at].mKey = key;
    mSame[at].mEntry = pEntry;
    mSame[at].mStamp = mStamp;
    mSameCount++;
}

void ItemBuffer::add(u64 key, MaterialEntry* pEntry) {
    if (mEntryCount == mEntryRoom) {
        const u32 room = mEntryRoom != 0 ? mEntryRoom * 2 : 64;
        // The buffer's arena, not the current one: it grows at draws (P-343).
        Entry* pEntries = new (NebulaArena::findFromRoot(this), 0) Entry[room];
        if (mEntryCount != 0) {
            memcpy(pEntries, mEntries, mEntryCount * sizeof(Entry));
        }
        delete[] mEntries;
        delete[] mScratch;
        mEntries = pEntries;
        mScratch = new (NebulaArena::findFromRoot(this), 0) Entry[room];
        mEntryRoom = room;
    }
    mEntries[mEntryCount].mKey = key;
    mEntries[mEntryCount].mEntry = pEntry;
    mEntryCount++;
}

int ItemBuffer::entryMatSort(MaterialEntry* pEntry) {
    pEntry->drawClear();
    pEntry->getFirstMeshEntry()->drawClear();

    // The same image together, wherever it was loaded, so that draw order does not depend on memory layout.
    u32 image = 0;
    if (!pEntry->isAlone()) {
        Material* pMaterial = pEntry->getMaterial();
        const u32 texNo = pMaterial->getTextureIndex(0);
        if (texNo != NEBULA_NONE32) {
            const NebulaTexture* pRecord = nebula_texture_record(pMaterial->getModelData()->getTexture(texNo)->mImage);
            image = pRecord != nullptr ? static_cast< u32 >(pRecord->image_id) : 0;
        }
        // The entry of the same image and material this frame, through the map (P-145): a material not alone has an id
        // below its top bit, so the key is the pair.
        const u64 key = (static_cast< u64 >(image) << 32) | pEntry->mMaterialID;
        if (MaterialEntry* pSame = findSame(key)) {
            pSame->addMeshEntry(pEntry->getFirstMeshEntry());
            return 0;
        }
        add(static_cast< u64 >(image) << 32, pEntry);
        keepSame(key, pEntry);
        return 1;
    }
    add(static_cast< u64 >(image) << 32, pEntry);
    return 1;
}

int ItemBuffer::entryNonSort(MaterialEntry* pEntry) {
    pEntry->drawClear();
    pEntry->getFirstMeshEntry()->drawClear();

    add(0, pEntry);
    return 1;
}

// By key; of equal keys, the one entered last first.
void ItemBuffer::sort() {
    for (u32 i = 0; i < mEntryCount; i++) {
        mEntries[i].mKey |= mEntryCount - 1 - i;
    }
    Entry* pFrom = mEntries;
    Entry* pTo = mScratch;
    for (u32 width = 1; width < mEntryCount; width *= 2) {
        for (u32 start = 0; start < mEntryCount; start += width * 2) {
            const u32 middle = start + width < mEntryCount ? start + width : mEntryCount;
            const u32 end = start + width * 2 < mEntryCount ? start + width * 2 : mEntryCount;
            u32 left = start;
            u32 right = middle;
            for (u32 out = start; out < end; out++) {
                const bool takeLeft = left < middle && (right >= end || pFrom[left].mKey <= pFrom[right].mKey);
                pTo[out] = takeLeft ? pFrom[left++] : pFrom[right++];
            }
        }
        Entry* pSwap = pFrom;
        pFrom = pTo;
        pTo = pSwap;
    }
    mEntries = pFrom;
    mScratch = pTo;
}

void ItemBuffer::draw() {
    sort();
    if (mDrawMode == DrawMode_Head) {
        for (u32 i = 0; i < mEntryCount; i++) {
            mEntries[i].mEntry->draw();
        }
    } else {
        for (u32 i = mEntryCount; i != 0; i--) {
            mEntries[i - 1].mEntry->draw();
        }
    }
    // Drawn again, its entries are in order already: their keys come from the same place.
    for (u32 i = 0; i < mEntryCount; i++) {
        mEntries[i].mKey &= 0xFFFFFFFF00000000ull;
    }
}

const Mtx cIdentityMtx = {
    {1.0f, 0.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f, 0.0f},
    {0.0f, 0.0f, 1.0f, 0.0f},
};

namespace {
    const Vec cOneScale = {1.0f, 1.0f, 1.0f};
    const Mtx cIdentity = {
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
    };
}  // namespace

Model::Model() {
    memset(static_cast< void* >(&mModelData), 0, reinterpret_cast< u8* >(&mNormalPose + 1) - reinterpret_cast< u8* >(&mModelData));
    mBaseScale.x = mBaseScale.y = mBaseScale.z = 1.0f;
    NebulaMtxIdentity(mBaseTransformMtx);
}

Model::Model(ModelData* pData, u32 flags, u32) : Model() {
    init(pData, flags);
}

void Model::init(ModelData* pData, u32 flags) {
    mModelData = pData;
    mSlot = Frame::newSlot();
    mFlags = flags & (ModelFlag_NoView | ModelFlag_UseDefaultBase);

    const u32 jointNum = pData->getJointCount();
    if (jointNum != 0) {
        mScaleFlags = new u8[jointNum];
        mAnmMtx = new Mtx[jointNum];
    }
    initPose(&mPose);
    mDrawPose = &mPose;

    const u32 shapeNum = pData->getMeshCount();
    if (shapeNum != 0) {
        mMeshEntries = new MeshEntry[shapeNum];
        memset(mMeshEntries, 0, shapeNum * sizeof(MeshEntry));
        for (u32 i = 0; i < shapeNum; i++) {
            mMeshEntries[i].setMesh(pData->getMeshAt(i));
            mMeshEntries[i].setModel(this);
        }
    }
    const u32 materialNum = pData->getMaterialCount();
    if (materialNum != 0) {
        mMaterialEntries = new MaterialEntry[materialNum];
        mMaterials = new Material*[materialNum];
    }
    for (u32 i = 0; i < materialNum; i++) {
        Material* pMaterial = pData->getMaterialAt(i);
        MaterialEntry* pEntry = &mMaterialEntries[i];
        MeshEntry* pShape = &mMeshEntries[pMaterial->getMesh()->getIndex()];
        mMaterials[i] = pMaterial;
        pShape->mMaterial = pMaterial;
        pEntry->mMaterial = pMaterial;
        pEntry->mInitMeshEntry = pShape;
        pEntry->addMeshEntry(pShape);
        pEntry->mMaterialID = pMaterial->getID();
    }
}

void Model::initPose(ModelPose* pPose) {
    memset(pPose, 0, sizeof(*pPose));
    pPose->mBlock = NEBULA_NONE32;
    pPose->mScaledBlock = NEBULA_NONE32;
}

Material* Model::ownMaterial(u32 index) {
    Material* pShared = mModelData->getMaterialAt(index);
    if (mMaterials[index] == pShared) {
        // In the model's arena, as the model: asked for while the arena that lasts the game is the current one (P-343).
        Material* pOwn = new (NebulaArena::findFromRoot(this), 0) Material(*pShared);
        pOwn->startCopy();
        mMaterials[index] = pOwn;
        mMeshEntries[pShared->getMesh()->getIndex()].mMaterial = pOwn;
    }
    return mMaterials[index];
}

void Model::calcMaterial() {
    const u32 materialNum = mModelData->getMaterialCount();
    for (u32 i = 0; i < materialNum; i++) {
        Material* pMaterial = mMaterials[i];
        if (pMaterial != mModelData->getMaterialAt(i)) {
            pMaterial->calc();
        }
    }
}

namespace {
    // G3.4: the game thread's walk state.
    Skeleton::State sGameWalk;

    // A pose waiting for the calcAnim pass's end: its model, joint 0's calculator and its base as the walk takes them.
    struct WaitingPose {
        Model* mModel;
        MtxCalc* mRoot;
        Vec mScale;
        Mtx mBase;
    };
    WaitingPose* sWaiting;
    u32 sWaitingCount;
    u32 sWaitingRoom;
    bool sPosesWait;
#if defined(NEBULA_PLAIN_MODULE)
    // A walk state for each range of poses the workers make (a range starts at a multiple of the grain).
    Skeleton::State* sWorkerWalks;
    u32 sWorkerWalkRoom;
    const u32 cPoseGrain = 4;
    // Fewer waiting poses than this are made on the game thread: a pass of the workers costs more than they do.
    const u32 cWorkerPoses = 8;

    struct PosePass {
        WaitingPose* mPoses;
        Skeleton::State* mWalks;
    };

    void makePoses(void* pContext, u32 first, u32 last) {
        const PosePass* pPass = static_cast< const PosePass* >(pContext);
        Skeleton::State& rWalk = pPass->mWalks[first / cPoseGrain];
        for (u32 i = first; i < last; i++) {
            const WaitingPose& rPose = pPass->mPoses[i];
            Skeleton::evaluate(rWalk, rPose.mModel, rPose.mScale, rPose.mBase, true, rPose.mRoot);
        }
    }
#endif

    template < typename T >
    T* growTo(T* pOld, u32 room) {
        const NebulaHostServices* pHost = nebula_host();
        T* pGrown = static_cast< T* >(pHost->heap_realloc(pHost->user, pOld, room * sizeof(T)));
        if (pGrown == nullptr) {
            NEBULA_PANIC("out of memory: %u waiting poses", room);
        }
        return pGrown;
    }
}  // namespace

Skeleton::State& Skeleton::gameWalk() {
    return sGameWalk;
}

void Model::calcAnmMtx() {
    const bool unit = checkFlag(ModelFlag_UseDefaultBase);
    const Vec& rScale = unit ? cOneScale : mBaseScale;
    const Mtx& rBase = unit ? cIdentity : mBaseTransformMtx;
    if (sPosesWait && waitPose(rScale, rBase)) {
        return;
    }
    Skeleton::evaluate(sGameWalk, this, rScale, rBase, false, nullptr);
}

// G3.4: the pose waits for the pass's end when nothing outside the walk reads it: no one has asked for its matrices, it
// has no calc callback, no joint has a callback, only joint 0 has a calculator of its own (the animation's, set for this
// call) and that calculator reads and writes only itself. What the walk reads of the model is kept now.
bool Model::waitPose(const Vec& rScale, const Mtx& rBase) {
    if (mPoseWatched || mCalcCallBack != nullptr || mModCallBack != nullptr) {
        return false;
    }
    settlePose();  // posed twice in a pass: the first as the game thread would have made it
    ModelData* pData = mModelData;
    const u32 joints = pData->getJointCount();
    if (joints == 0) {
        return false;
    }
    MtxCalc* pRoot = nullptr;
    for (u32 i = 0; i < joints; i++) {
        Joint* pJoint = pData->getJointAt(i);
        if (pJoint->getCallBack() != nullptr) {
            return false;
        }
        MtxCalc* pCalc = pJoint->getMtxCalc();
        if (i == 0) {
            pRoot = pCalc;
        } else if (pCalc != nullptr) {
            return false;
        }
    }
    if ((pRoot != nullptr && (!pRoot->posesAlone() || pRoot->mWaitingModel != nullptr)) ||
        !pData->getBasicMtxCalc()->posesAlone()) {
        return false;
    }
    if (sWaitingCount == sWaitingRoom) {
        sWaitingRoom = sWaitingRoom != 0 ? sWaitingRoom * 2 : 256;
        sWaiting = growTo(sWaiting, sWaitingRoom);
    }
    WaitingPose& rPose = sWaiting[sWaitingCount];
    rPose.mModel = this;
    rPose.mRoot = pRoot;
    rPose.mScale = rScale;
    NebulaMtxCopy(rBase, rPose.mBase);
    if (pRoot != nullptr) {
        pRoot->mWaitingModel = this;
    }
    mPoseWaiting = true;
    mPoseSlot = sWaitingCount++;
    return true;
}

void Model::settlePose() {
    if (!mPoseWaiting) {
        return;
    }
    WaitingPose& rPose = sWaiting[mPoseSlot];
    mPoseWaiting = false;
    rPose.mModel = nullptr;
    if (rPose.mRoot != nullptr) {
        rPose.mRoot->mWaitingModel = nullptr;
    }
    Skeleton::evaluate(sGameWalk, this, rPose.mScale, rPose.mBase, true, rPose.mRoot);
}

void Model::watchPose() {
    settlePose();
    mPoseWatched = true;
}

namespace ModelSys {
    void beginPoses() {
#if defined(NEBULA_PLAIN_MODULE)
        sPosesWait = true;
        sWaitingCount = 0;
#endif
    }

    void endPoses() {
#if defined(NEBULA_PLAIN_MODULE)
        sPosesWait = false;
        // The poses still waiting, in the order they waited (a settled one left its slot empty).
        u32 count = 0;
        u32 joints = 0;
        for (u32 i = 0; i < sWaitingCount; i++) {
            if (sWaiting[i].mModel != nullptr) {
                const u32 n = sWaiting[i].mModel->getModelData()->getJointCount();
                joints = n > joints ? n : joints;
                if (count != i) {
                    sWaiting[count] = sWaiting[i];
                }
                count++;
            }
        }
        sWaitingCount = 0;
        if (count < cWorkerPoses) {
            for (u32 i = 0; i < count; i++) {
                const WaitingPose& rPose = sWaiting[i];
                Skeleton::evaluate(sGameWalk, rPose.mModel, rPose.mScale, rPose.mBase, true, rPose.mRoot);
            }
        } else {
            // Each range's walk state and its stack room made here: the workers take nothing from the heap.
            const u32 ranges = (count + cPoseGrain - 1) / cPoseGrain;
            if (sWorkerWalkRoom < ranges) {
                sWorkerWalks = growTo(sWorkerWalks, ranges);
                memset(static_cast< void* >(sWorkerWalks + sWorkerWalkRoom), 0, (ranges - sWorkerWalkRoom) * sizeof(Skeleton::State));
                sWorkerWalkRoom = ranges;
            }
            for (u32 r = 0; r < ranges; r++) {
                Skeleton::reserve(sWorkerWalks[r], joints);
            }
            const PosePass pass = {sWaiting, sWorkerWalks};
            NebulaHost::parallelFor(count, cPoseGrain, &makePoses, const_cast< PosePass* >(&pass));
        }
        for (u32 i = 0; i < count; i++) {
            WaitingPose& rPose = sWaiting[i];
            rPose.mModel->mPoseWaiting = false;
            if (rPose.mRoot != nullptr) {
                rPose.mRoot->mWaitingModel = nullptr;
            }
        }
#endif
    }
}  // namespace ModelSys

void Model::update() {
    calc();
    entry();
}

void Model::calc() {
    calcAnmMtx();
    if (mModCallBack != nullptr) {
        mModCallBack(this, 0);
    }
    if (mCalcCallBack != nullptr) {
        mCalcCallBack(this, 0);
    }
}

void Model::entry() {
    for (u32 i = 0; i < mModelData->getJointCount(); i++) {
        Joint* pJoint = mModelData->getJointAt(i);
        if (pJoint->getMesh() == nullptr) {
            continue;
        }
        for (Material* pMaterial = pJoint->getMesh(); pMaterial != nullptr; pMaterial = pMaterial->getNext()) {
            if (pMaterial->getMesh()->isHidden()) {
                continue;
            }
            MaterialEntry* pEntry = &mMaterialEntries[pMaterial->getIndex()];
            pEntry->mMeshEntry = &mMeshEntries[pMaterial->getMesh()->getIndex()];
            ItemBuffer* pBuffer = ModelSys::mDrawBuffer[pMaterial->isTranslucent() ? 1 : 0];
            if (pEntry->entry(pBuffer) != 0) {
                ModelSys::mEntryNum++;
            }
        }
    }
}

namespace {
    void growPose(ModelPose* pPose, u32 jointCount) {
        if (pPose->mJointRoom < jointCount) {
            delete[] pPose->mJoints;
            delete[] pPose->mFlags;
            // The pose's arena (its model's), not the current one: poses grow at view calculations (P-343).
            NebulaArena* const pArena = NebulaArena::findFromRoot(pPose);
            pPose->mJoints = new (pArena, 0) Mtx[jointCount];
            pPose->mFlags = new (pArena, 0) u32[jointCount / 32u + 1u];
            pPose->mJointRoom = jointCount;
        }
        pPose->mJointCount = jointCount;
    }
}  // namespace

void Model::capturePose(ModelPose* pPose, const Mtx* pJoints, u32 jointCount, const u8* pScaleFlags, const f32 (*pBase)[4]) {
    growPose(pPose, jointCount);
    if (jointCount != 0) {
        memcpy(pPose->mJoints, pJoints, jointCount * sizeof(Mtx));
        memset(pPose->mFlags, 0, (jointCount / 32u + 1u) * sizeof(u32));
        if (pScaleFlags != nullptr) {
            for (u32 i = 0; i < jointCount; i++) {
                pPose->mFlags[i / 32u] |= static_cast< u32 >(pScaleFlags[i] != 0) << (i % 32u);
            }
        }
    }
    NebulaMtxCopy(ModelSys::mViewMtx, pPose->mView);
    pPose->mRole = ModelSys::mViewRole;
    pPose->mCalcMode = getMtxCalcMode();
    pPose->mBaseScale = mBaseScale;
    NebulaMtxCopy(pBase, pPose->mBase);
    pPose->mWriter = this;
    pPose->mNormalFrom = nullptr;
    pPose->mStamp++;
}

void Model::copyPose(ModelPose* pOut, const ModelPose& rPose) {
    growPose(pOut, rPose.mJointCount);
    if (rPose.mJointCount != 0) {
        memcpy(pOut->mJoints, rPose.mJoints, rPose.mJointCount * sizeof(Mtx));
        memcpy(pOut->mFlags, rPose.mFlags, (rPose.mJointCount / 32u + 1u) * sizeof(u32));
    }
    NebulaMtxCopy(rPose.mView, pOut->mView);
    NebulaMtxCopy(rPose.mBase, pOut->mBase);
    pOut->mBaseScale = rPose.mBaseScale;
    pOut->mRole = NEBULA_CAMERA_OTHER;
    pOut->mCalcMode = rPose.mCalcMode;
    pOut->mWriter = rPose.mWriter;
    pOut->mNormalFrom = rPose.mNormalFrom;
    pOut->mStamp++;
}

void Model::movePoseView(ModelPose* pPose, const f32 (*pLeft)[4]) {
    NebulaMtxConcat(pLeft, pPose->mView, pPose->mView);
    pPose->mStamp++;
}

void Model::viewCalc() {
    capturePose(&mPose, mAnmMtx, mModelData->getJointCount(), mScaleFlags, mBaseTransformMtx);
    NebulaMtxCopy(ModelSys::mViewMtx, mViewAtCalc);
    mDrawPose = &mPose;
    mNormalPose = &mPose;
}

u32 Model::poseBlock(ModelPose* pPose) {
    if (ModelSys::mViewOverride != nullptr && pPose->mRole != NEBULA_CAMERA_SHADOW) {
        // draw.view: a block under the view's camera, never kept (the scene's own is made when the scene draws); the
        // joints copied into the list being written once a list and stamp, as the scene's.
        if (pPose->mBlockList != Frame::listId() || pPose->mBlockStamp != pPose->mStamp) {
            pPose->mListJoints = nullptr;
            pPose->mListFlags = nullptr;
        }
        return addPoseBlock(pPose, nullptr);
    }
    if (pPose->mBlockList != Frame::listId() || pPose->mBlockStamp != pPose->mStamp || pPose->mBlock == NEBULA_NONE32) {
        pPose->mListJoints = nullptr;
        pPose->mListFlags = nullptr;
        pPose->mBlock = addPoseBlock(pPose, nullptr);
        pPose->mScaledBlock = NEBULA_NONE32;
        pPose->mBlockList = Frame::listId();
        pPose->mBlockStamp = pPose->mStamp;
    }
    return pPose->mBlock;
}

u32 Model::block(const Material* pMaterial) {
    ModelPose* pPose = mDrawPose;
    const u32 plain = poseBlock(pPose);
    if ((pMaterial->mFile->flags & NEBULA_MATL_NORMAL_SCALE) == 0) {
        return plain;
    }
    if (ModelSys::mViewOverride != nullptr) {
        return addPoseBlock(pPose, pMaterial->mFile->normal_scale);  // draw.view: never kept
    }
    // A bump map's normals scale by its material.
    if (pPose->mScaledBlock == NEBULA_NONE32 || pPose->mScaledFor != pMaterial->mFile) {
        pPose->mScaledBlock = addPoseBlock(pPose, pMaterial->mFile->normal_scale);
        pPose->mScaledFor = pMaterial->mFile;
    }
    return pPose->mScaledBlock;
}

u32 Model::addPoseBlock(ModelPose* pPose, const f32* pNormalScale) {
    const u32 jointNum = pPose->mJointCount;
    const u32 flagWords = jointNum / 32u + 1u;
    NebulaFrameBlock block;
    memset(&block, 0, sizeof(block));
    // The joints copied into the list being written, once a list (a copy in another list's memory is not this list's).
    if (pPose->mListJoints == nullptr || pPose->mJointsList != Frame::listId()) {
        f32 (*pJoints)[4] = static_cast< f32 (*)[4] >(Frame::arena(jointNum * sizeof(Mtx), 16));
        memcpy(pJoints, pPose->mJoints, jointNum * sizeof(Mtx));
        u32* pFlags = Frame::alloc< u32 >(flagWords);
        memcpy(pFlags, pPose->mFlags, flagWords * sizeof(u32));
        pPose->mListJoints = pJoints;
        pPose->mListFlags = pFlags;
        pPose->mJointsList = Frame::listId();
    }
    const Model* pWriter = pPose->mWriter;
    block.joints = pPose->mListJoints;
    block.scale_flags = pPose->mListFlags;
    block.model = pWriter->mModelData->mGpuModel;
    block.joint_count = jointNum;
    block.slot = pWriter->mSlot;
    block.generation = pWriter->mMotionEpoch;
    block.flags = NEBULA_BLOCK_WORLD_ROWS;
    // A picture from another camera (draw.view, a split view, an eye) turns the pose's billboard joints and places it by
    // that camera; a mirrored pose by the mirror as that camera sees it (MirrorCamera::movement ran for the view).
    if (ModelSys::mViewOverride == nullptr || pPose->mRole == NEBULA_CAMERA_SHADOW) {
        block.camera = Frame::camera(pPose->mView, pPose->mRole);
    } else if (pPose->mRole == NEBULA_CAMERA_MIRROR && MR::isExistMirrorCamera()) {
        block.camera = Frame::camera(MR::getMirrorCameraViewMtx(), NEBULA_CAMERA_MIRROR);
    } else {
        block.camera = Frame::camera(ModelSys::mViewOverride, ModelSys::mViewOverrideRole);
    }
    block.calc_mode = pPose->mCalcMode;
    block.normals_from = pPose->mNormalFrom != nullptr ? poseBlock(pPose->mNormalFrom) : NEBULA_NONE32;
    if (pWriter->checkFlag(ModelFlag_AtCamera) && pPose->mCalcMode == 0) {
        // A sky: centred on the camera of the step; each picture centres it on its own camera, a mirror's included.
        block.flags |= NEBULA_BLOCK_AT_CAMERA;
        for (u32 r = 0; r < 3; r++) {
            block.base[r][0] = block.base[r][1] = block.base[r][2] = 0.0f;
            block.base[r][3] = pPose->mBase[r][3];
        }
    }
    if (pPose->mCalcMode == 2) {
        // The camera's matrix takes the base with its scale in its columns; the translation stays.
        for (u32 r = 0; r < 3; r++) {
            block.base[r][0] = pPose->mBase[r][0] * pPose->mBaseScale.x;
            block.base[r][1] = pPose->mBase[r][1] * pPose->mBaseScale.y;
            block.base[r][2] = pPose->mBase[r][2] * pPose->mBaseScale.z;
            block.base[r][3] = pPose->mBase[r][3];
        }
    }
    if (pNormalScale != nullptr) {
        block.normal_scale[0] = pNormalScale[0];
        block.normal_scale[1] = pNormalScale[1];
        block.normal_scale[2] = pNormalScale[2];
    }
    return Frame::addBlock(block);
}
