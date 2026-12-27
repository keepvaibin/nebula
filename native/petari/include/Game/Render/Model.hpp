#pragma once

#include "Game/Render/Material.hpp"
#include "Game/Render/ModelData.hpp"
#include <NebulaGpu.h>
#include <nebula_math.h>

class ItemBuffer;
class MaterialEntry;
class Model;
class MeshEntry;
namespace Skeleton {
    struct State;
}

// Turns a joint's place into its matrix. The game's animation is one (XanimeCore); a model file's scale mode is the plain
// one.
class MtxCalc {
public:
    virtual ~MtxCalc() {
    }
    virtual void setWeight(u8, f32) {
    }
    virtual f32 getWeight(u8) const {
        return 0.0f;
    }
    virtual void init(Skeleton::State& rState, const Vec& rScale, const Mtx& rMtx) = 0;
    virtual void calc(Skeleton::State& rState) = 0;
    // G3.4: true when calc reads and writes only this calculator, the model it poses and the walk's state, so a pose may
    // wait for the calcAnim pass's end and be made on a worker.
    virtual bool posesAlone() const {
        return true;
    }

    // G3.4: the model whose waiting pose this calculator makes (Model::settlePose), or null.
    Model* mWaitingModel = nullptr;
};

// The joint walk, and what a matrix calculator reads and writes while it runs: the matrix so far, the scale so far and the
// parent's own scale. Same maths in the three scale modes the files use. G3.4 (P-040, P-146): the state is a walk's own,
// one for the game thread and one for each range of poses the workers make.
namespace Skeleton {
    struct Saved;

    struct State {
        Mtx mCurrentMtx;
        Vec mCurrentS;
        Vec mParentS;
        Joint* mJoint;
        Model* mModel;
        MtxCalc* mCurrentMtxCalc;
        Saved* mStack;  // a joint's place on the way down, for its way back
        u32 mStackRoom;
    };

    // The model's joints from its base. `waited`: a pose that waited for the pass's end, whose joint 0 calculator is
    // `pRoot` and whose other joints had none (Model::waitPose); otherwise each joint's own in the model's data.
    void evaluate(State& rState, Model* pModel, const Vec& rScale, const Mtx& rMtx, bool waited, MtxCalc* pRoot);
    // Room in the state's stack for a model of `joints` joints (the game thread only: it takes the host's heap).
    void reserve(State& rState, u32 joints);
    // The game thread's walk: a joint callback's (a model with one never waits, so its walk is always this one).
    State& gameWalk();

    void initBasic(State& rState, const Vec& rScale, const Mtx& rMtx);
    void initSoftimage(State& rState, const Vec& rScale, const Mtx& rMtx);
    void initMaya(State& rState, const Vec& rScale, const Mtx& rMtx);
    void calcBasic(State& rState, const TransformInfo& rInfo);
    void calcSoftimage(State& rState, const TransformInfo& rInfo);
    void calcMaya(State& rState, const TransformInfo& rInfo);

    void translateRotateMtx(const TransformInfo& rInfo, Mtx mtx);
    void translateRotateMtx(f32 rx, f32 ry, f32 rz, f32 tx, f32 ty, f32 tz, Mtx mtx);
}  // namespace Skeleton

template < void (*Calc)(Skeleton::State&, const TransformInfo&), void (*Init)(Skeleton::State&, const Vec&, const Mtx&) >
class PlainMtxCalc : public MtxCalc {
public:
    virtual void init(Skeleton::State& rState, const Vec& rScale, const Mtx& rMtx) {
        Init(rState, rScale, rMtx);
    }
    virtual void calc(Skeleton::State& rState) {
        Calc(rState, rState.mJoint->getTransformInfo());
    }
};

// A mesh a model has entered for drawing: chained behind others of its material.
class MeshEntry {
public:
    void drawClear() {
        mNext = nullptr;
    }
    enum {
        Flag_Hidden = 0x10,
        Flag_PluginHidden = 0x20,  // a plugin hid its joint (show_joint)
        Flag_ModHidden = 0x40,     // a mod's override hid it (draw.inst set_visible)
    };
    bool checkFlag(u32 flag) const {
        return (mFlags & flag) != 0;
    }
    bool isHidden() const {
        return checkFlag(Flag_Hidden | Flag_PluginHidden | Flag_ModHidden);
    }
    void onFlag(u32 flag) {
        mFlags |= flag;
    }
    void offFlag(u32 flag) {
        mFlags &= ~flag;
    }
    Mesh* getMesh() const {
        return mMesh;
    }
    Model* getModel() const {
        return mModel;
    }
    void setMesh(Mesh* pMesh) {
        mMesh = pMesh;
    }
    void setModel(Model* pModel) {
        mModel = pModel;
    }

    MeshEntry* mNext;
    Mesh* mMesh;
    Model* mModel;
    Material* mMaterial;  // what it draws: the model file's material, or the model's own copy
    u32 mFlags;
    u32 mDrawSlot;  // its packet in its draw buffer's drawer, plus one; 0 in none (DrawBufferShapeDrawer)
};

// A material of a model entered in a buffer: its meshes draw together.
class MaterialEntry {
public:
    MaterialEntry();
    void addMeshEntry(MeshEntry* pEntry);
    bool isSame(const MaterialEntry* pOther) const;
    bool isAlone() const {
        return (mMaterialID & cAlone) != 0;
    }
    Material* getMaterial() const {
        return mMaterial;
    }
    MeshEntry* getFirstMeshEntry() const {
        return mMeshEntry;
    }
    int entry(ItemBuffer* pBuffer);
    void draw();
    void drawClear() {
        mNext = nullptr;
        mFirstChild = nullptr;
    }
    enum : u32 {
        cAlone = 1u << 31,
    };

    MaterialEntry* mNext;
    MaterialEntry* mFirstChild;
    MeshEntry* mInitMeshEntry;
    MeshEntry* mMeshEntry;
    Material* mMaterial;
    u32 mMaterialID;
};

// A frame's materials as a flat list, as long as it needs to be, in the order the sort mode asks for. Drawing one appends
// its items to the frame.
class ItemBuffer {
public:
    enum DrawMode {
        DrawMode_Head,
    };
    enum SortMode {
        SortMode_Mat,
        SortMode_MatAnm,
        SortMode_Non,
    };

    ItemBuffer();
    ~ItemBuffer();
    void frameInit();
    int entryMatSort(MaterialEntry* pEntry);
    int entryNonSort(MaterialEntry* pEntry);
    void draw();
    void setNonSort() {
        mSortMode = SortMode_Non;
    }

    u32 mDrawMode;
    u32 mSortMode;

private:
    struct Entry {
        u64 mKey;
        MaterialEntry* mEntry;
    };
    // A merged material by (image << 32 | material id), live while its stamp is the frame's (P-145).
    struct Same {
        u64 mKey;
        MaterialEntry* mEntry;
        u32 mStamp;
    };
    void add(u64 key, MaterialEntry* pEntry);
    void sort();
    MaterialEntry* findSame(u64 key) const;
    void keepSame(u64 key, MaterialEntry* pEntry);

    Entry* mEntries;
    Entry* mScratch;
    u32 mEntryCount;
    u32 mEntryRoom;
    Same* mSame;
    u32 mSameMask;  // slots - 1; 0 before the first
    u32 mSameCount;
    u32 mStamp;
};

// The buffers joint entries go into now, and the view drawing happens under.
namespace ModelSys {
    extern Mtx mViewMtx;
    extern ItemBuffer* mDrawBuffer[2];
    extern u32 mViewRole;  // NEBULA_CAMERA_*
    inline MtxPtr getViewMtx() {
        return mViewMtx;
    }
    extern u32 mEntryNum;
    // draw.view (draw.md 14): while not null, a camera (eye from world) the scene's poses draw under in
    // place of their own, in blocks never kept: the scene seen from another camera. Mirror and shadow poses keep theirs.
    extern const f32 (*mViewOverride)[4];
    // The role of the blocks under mViewOverride: NEBULA_CAMERA_OTHER (draw.view), NEBULA_CAMERA_SCENE (svc.viewport, the
    // scene itself from another camera).
    extern u32 mViewOverrideRole;
    // While a view of svc.viewport or svc.xr is drawn, under a camera or a shape that need not be the step's: gives the
    // effect matrix a CoordCamera names of that view's camera (MaterialDraw::ownSources). Else null.
    extern void (*mViewEffect)(u8 camera, Mtx44 out);

    // G3.4 (P-040, P-146): the scene's calcAnim pass. Between the two, a model's pose that nothing outside it reads waits
    // (Model::waitPose); endPoses makes the waiting ones on the workers, each with its own walk state, before anything
    // after the pass reads them. Only the plain module's (NEBULA_PLAIN_MODULE): elsewhere both do nothing.
    void beginPoses();
    void endPoses();
}  // namespace ModelSys

enum ModelFlag {
    ModelFlag_None = 0x0,
    ModelFlag_NoView = 0x1,          // draw matrices are its joints' as they are
    ModelFlag_UseDefaultBase = 0x2,  // joints from no base: the view is made with the base at draw
    ModelFlag_AtCamera = 0x4,        // its base is centred on the camera each step: each picture centres it on its own
    ModelFlag_Far = 0x8,             // drawn where the console drew none (MR::isDrawnFar), or fading between: its draws
                                     // are NEBULA_ITEM_FAR with its near share (mFarNear)
    ModelFlag_FarKnown = 0x10,       // LiveActor::setModelFar has run: mFarNear is the model's own
    ModelFlag_Mirrored = 0x20,       // its joints mirror it (MarioAnimator::switchMirrorMode): a draw matrix's determinant is
                                     // below 0, so its triangles turn the other way on the screen. Not a calc mode: the
                                     // console's flag word was written as a raw bit 0, which here is ModelFlag_NoView, and
                                     // the body was drawn with its world joints taken as the eye's (ticket 96: face and
                                     // gloves alone, separate models, on a wall slide)
};

typedef void (*ModelCalcCallBack)(Model*, u32);

// A model's matrices as they stood at a view calculation: what its draws read until the next one. A frame's list gets them
// once, when it first draws them.
struct ModelPose {
    Mtx* mJoints;
    u32* mFlags;  // a bit per joint: no scale, its normals turn with its place
    u32 mJointCount;
    u32 mJointRoom;
    const Model* mWriter;    // whose draw matrices it stands for
    ModelPose* mNormalFrom;  // the pose whose normals its draws read, or none: its own
    Mtx mView;
    Mtx mBase;
    Vec mBaseScale;
    u32 mRole;
    u32 mCalcMode;
    u32 mStamp;
    u32 mBlockList;  // the list (Frame::listId) mBlock and the copied joints are in
    u32 mBlockStamp;
    u32 mBlock;
    u32 mScaledBlock;
    const NebulaModelMatl* mScaledFor;
    const f32 (*mListJoints)[4];
    const u32* mListFlags;
    u32 mJointsList;  // the list (Frame::listId) mListJoints and mListFlags are in: copies in another list's memory are no use
};

// One instance of a model file.
class Model {
public:
    Model();
    Model(ModelData* pData, u32 flags, u32 viewCount);
    virtual ~Model() {
    }

    void init(ModelData* pData, u32 flags);

    virtual void update();
    virtual void entry();
    virtual void calc();
    virtual void calcMaterial();
    virtual void viewCalc();

    void calcAnmMtx();

    ModelData* getModelData() const {
        return mModelData;
    }
    void onFlag(u32 flag) {
        mFlags |= flag;
    }
    void offFlag(u32 flag) {
        mFlags &= ~flag;
    }
    bool checkFlag(u32 flag) const {
        return (mFlags & flag) != 0;
    }
    u32 getMtxCalcMode() const {
        return mFlags & (ModelFlag_NoView | ModelFlag_UseDefaultBase);
    }
    Mtx& getBaseTRMtx() {
        return mBaseTransformMtx;
    }
    void setBaseTRMtx(const Mtx m) {
        NebulaMtxCopy(m, mBaseTransformMtx);
    }
    void setBaseScale(const Vec& rScale) {
        mBaseScale = rScale;
    }
    Vec* getBaseScale() {
        return &mBaseScale;
    }

    MaterialEntry* getMaterialEntry(u32 index) const {
        return &mMaterialEntries[index];
    }
    MeshEntry* getMeshEntry(u32 index) const {
        return &mMeshEntries[index];
    }
    Material* getMaterial(u32 index) const {
        return mMaterials[index];
    }
    Material* ownMaterial(u32 index);

    // A joint's matrix for code outside the joint walk: a pose still waiting is made now, and the model is watched from
    // then on (a pointer to its matrices may be kept, so its pose never waits again; G3.4).
    MtxPtr getAnmMtx(int joint) {
        if (!mPoseWatched) {
            watchPose();
        }
        return mAnmMtx[joint];
    }
    const Mtx* getAnmMtxBuffer() {
        if (!mPoseWatched) {
            watchPose();
        }
        return mAnmMtx;
    }
    void setAnmMtx(int joint, const Mtx m) {
        if (!mPoseWatched) {
            watchPose();
        }
        NebulaMtxCopy(m, mAnmMtx[joint]);
    }
    // The joint walk's own: the matrix it writes, never waiting or watched.
    MtxPtr poseMtx(int joint) {
        return mAnmMtx[joint];
    }
    // G3.4: makes a pose waiting for the pass's end now, on this thread (before anything changes what it reads).
    void settlePose();
    void watchPose();
    void setScaleFlag(int joint, u8 flag) {
        mScaleFlags[joint] = flag;
    }

    // The view its draw matrices are made in.
    const f32 (*viewAtCalc() const)[4] {
        return mViewAtCalc;
    }

    // Its matrices in this frame's list, for a draw of this material; the first draw after a viewCalc puts them there.
    u32 block(const Material* pMaterial);
    void setDrawPose(ModelPose* pPose) {
        mDrawPose = pPose;
    }
    ModelPose* getDrawPose() const {
        return mDrawPose;
    }
    // `pOut` a copy of `rPose` that lasts.
    static void initPose(ModelPose* pPose);
    static void copyPose(ModelPose* pOut, const ModelPose& rPose);
    // Moves a kept pose: its camera becomes `rLeft` x its camera.
    static void movePoseView(ModelPose* pPose, const f32 (*pLeft)[4]);
    u32 getSlot() const {
        return mSlot;
    }

    ModelData* mModelData;
    u32 mFlags;
    ModelCalcCallBack mCalcCallBack;
    uintptr_t mUserArea;
    // A mod's own pose over the model's (anim 1.2): called in calc before mCalcCallBack; null with no mod.
    ModelCalcCallBack mModCallBack;
    Vec mBaseScale;
    Mtx mBaseTransformMtx;
    Mtx mViewAtCalc;
    u8* mScaleFlags;
    Mtx* mAnmMtx;
    MaterialEntry* mMaterialEntries;
    MeshEntry* mMeshEntries;
    Material** mMaterials;
    u32 mSlot;
    u32 mMotionEpoch;  // counts the model's lives (MotionSignal)
    u32 mItemJumps;    // counts steps whose constants must not blend into the next (items only; the pose keeps its pair)
    bool mPoseWatched;  // G3.4: its matrices were read outside the walk; its pose is made when asked, never waiting
    bool mPoseWaiting;  // G3.4: its pose waits for the pass's end (ModelSys::endPoses), in slot mPoseSlot
    u8 mFarNear;        // G10.15: the share of drawn whole its far draws keep, 0 to NEBULA_ITEM_FAR_NEAR_STEPS
    u8 mFarNearBefore;  // mFarNear at this step's first setModelFar
    u32 mPoseSlot;
    ModelPose mPose;
    ModelPose* mDrawPose;
    ModelPose* mNormalPose;  // the pose the normals were last worked out for

protected:
    bool waitPose(const Vec& rScale, const Mtx& rBase);
    void capturePose(ModelPose* pPose, const Mtx* pJoints, u32 jointCount, const u8* pScaleFlags, const f32 (*pBase)[4]);
    u32 poseBlock(ModelPose* pPose);
    u32 addPoseBlock(ModelPose* pPose, const f32* pNormalScale);
};
