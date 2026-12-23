#include "Game/System/DrawBuffer.hpp"
#include "Game/Render/Material.hpp"
#include "Game/LiveActor/ActorLightCtrl.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Render/Model.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/LumaDrawInst.hpp"

DrawBufferShapeDrawer::DrawBufferShapeDrawer(Material* pMaterial, MaterialEntry* pMatPacket)
    : mMaterial(pMaterial), mMatPacket(pMatPacket), mNumShapes(1), mMaxPackets(0), mNumPackets(0), mPackets(nullptr), mFirst(-1),
      mLast(-1), mFirstHead(-1), mLastHead(-1), mFree(-1), mTwice(false) {
}

void DrawBufferShapeDrawer::init(s32 maxActors) {
    mMaxPackets = maxActors * mNumShapes;
    mPackets = new PacketInfo[mMaxPackets]();
    freeFrom(0, mMaxPackets);
}

// Packets [first, end) unused, the lowest first out.
void DrawBufferShapeDrawer::freeFrom(s32 first, s32 end) {
    for (s32 idx = end - 1; idx >= first; idx--) {
        mPackets[idx].mNext = mFree;
        mFree = idx;
    }
}

// The packets keep their places, so the lists stay as they are.
void DrawBufferShapeDrawer::reserve(s32 maxActors) {
    const s32 maxPackets = maxActors * mNumShapes;
    if (maxPackets <= mMaxPackets) {
        return;
    }
    PacketInfo* pPackets = new (NebulaArena::findFromRoot(this), 0) PacketInfo[maxPackets]();
    for (s32 idx = 0; idx < mMaxPackets; idx++) {
        pPackets[idx] = mPackets[idx];
    }
    delete[] mPackets;
    mPackets = pPackets;
    const s32 oldMax = mMaxPackets;
    mMaxPackets = maxPackets;
    freeFrom(oldMax, maxPackets);
}

void DrawBufferShapeDrawer::swap(DrawBufferShapeDrawer* pOther) {
    Material* material = mMaterial;
    MaterialEntry* matPacket = mMatPacket;
    s32 __8 = mNumShapes;

    mMaterial = pOther->mMaterial;
    mMatPacket = pOther->mMatPacket;
    mNumShapes = pOther->mNumShapes;

    pOther->mMaterial = material;
    pOther->mMatPacket = matPacket;
    pOther->mNumShapes = __8;
}

void DrawBufferShapeDrawer::draw() const {
    Material* pShared = mMatPacket->getMaterial();
    MaterialDraw draw(pShared);

    for (s32 idx = mFirst; idx >= 0; idx = mPackets[idx].mNext) {
        MeshEntry* packet = mPackets[idx].mShapePacket;

        if (mPackets[idx].mLightLoader != nullptr) {
            mPackets[idx].mLightLoader->loadLight();
        }

        if (!packet->mMesh->isHidden()) {
            if (packet->mMaterial != pShared) {
                draw.sendOwn(packet->mMaterial, pShared);
            }
            if (!packet->isHidden()) {
                // A mod's colour of the player (draw.inst) on the light a model of his takes here.
                const luma::draw::inst::PlayerLight light(packet->mModel);
                draw.draw(packet->mModel, packet->mMesh);
            }
        }
    }
}

// Before the packet `before`, or last with -1.
void DrawBufferShapeDrawer::link(s32 at, s32 before) {
    PacketInfo& rAt = mPackets[at];
    rAt.mNext = before;
    rAt.mPrev = before >= 0 ? mPackets[before].mPrev : mLast;
    (rAt.mPrev >= 0 ? mPackets[rAt.mPrev].mNext : mFirst) = at;
    (before >= 0 ? mPackets[before].mPrev : mLast) = at;
}

void DrawBufferShapeDrawer::unlink(s32 at) {
    const PacketInfo& rAt = mPackets[at];
    (rAt.mPrev >= 0 ? mPackets[rAt.mPrev].mNext : mFirst) = rAt.mNext;
    (rAt.mNext >= 0 ? mPackets[rAt.mNext].mPrev : mLast) = rAt.mPrev;
}

void DrawBufferShapeDrawer::unlinkHead(s32 at) {
    const PacketInfo& rAt = mPackets[at];
    (rAt.mHeadPrev >= 0 ? mPackets[rAt.mHeadPrev].mHeadNext : mFirstHead) = rAt.mHeadNext;
    (rAt.mHeadNext >= 0 ? mPackets[rAt.mHeadNext].mHeadPrev : mLastHead) = rAt.mHeadPrev;
}

// The mesh's packet: by its slot, or (a mesh added twice) the first in draw order.
s32 DrawBufferShapeDrawer::find(const MeshEntry* pShapePacket) const {
    const s32 at = static_cast< s32 >(pShapePacket->mDrawSlot) - 1;
    if (!mTwice) {
        return at >= 0 && at < mMaxPackets && mPackets[at].mShapePacket == pShapePacket ? at : -1;
    }
    for (s32 idx = mFirst; idx >= 0; idx = mPackets[idx].mNext) {
        if (mPackets[idx].mShapePacket == pShapePacket) {
            return idx;
        }
    }
    return -1;
}

// Where it goes: with no light, last (in the last run); with a blending light (it loads its own mix), last as a run of its
// own; else last in the first run of the same light, or last as a new run. The search walks the heads only.
void DrawBufferShapeDrawer::add(const MeshEntry* pShapePacket, const ActorLightCtrl* pLightCtrl) {
    if (mFree < 0) {
        NEBULA_PANIC("a draw buffer's drawer has no room for another mesh");
    }
    if (!mTwice && find(pShapePacket) >= 0) {
        mTwice = true;
    }
    const s32 at = mFree;
    mFree = mPackets[at].mNext;

    s32 before = -1;
    bool head = pLightCtrl != nullptr;
    if (pLightCtrl != nullptr && pLightCtrl->mBlendFrom == nullptr) {
        for (s32 idx = mFirstHead; idx >= 0; idx = mPackets[idx].mHeadNext) {
            if (pLightCtrl->isSameLight(mPackets[idx].mLightLoader)) {
                head = false;
                before = mPackets[idx].mHeadNext;
                break;
            }
        }
    }

    PacketInfo& rPacket = mPackets[at];
    rPacket.mShapePacket = const_cast< MeshEntry* >(pShapePacket);
    rPacket.mLightCtrl = const_cast< ActorLightCtrl* >(pLightCtrl);
    rPacket.mLightLoader = head ? rPacket.mLightCtrl : nullptr;
    link(at, before);
    if (head) {
        rPacket.mHeadPrev = mLastHead;
        rPacket.mHeadNext = -1;
        (mLastHead >= 0 ? mPackets[mLastHead].mHeadNext : mFirstHead) = at;
        mLastHead = at;
    }
    rPacket.mShapePacket->mDrawSlot = static_cast< u32 >(at) + 1;
    mNumPackets++;
}

// A removed run head hands the light load to the packet after it when that one has a light; one with none joins the run
// before, and a head after it stays one.
void DrawBufferShapeDrawer::remove(const MeshEntry* pShapePacket) {
    const s32 at = find(pShapePacket);
    if (at < 0) {
        return;
    }
    PacketInfo& rPacket = mPackets[at];
    if (rPacket.mLightLoader != nullptr) {
        const s32 next = rPacket.mNext;
        if (next >= 0 && mPackets[next].mLightLoader == nullptr && mPackets[next].mLightCtrl != nullptr) {
            PacketInfo& rNext = mPackets[next];
            rNext.mLightLoader = rNext.mLightCtrl;
            rNext.mHeadPrev = rPacket.mHeadPrev;
            rNext.mHeadNext = rPacket.mHeadNext;
            (rNext.mHeadPrev >= 0 ? mPackets[rNext.mHeadPrev].mHeadNext : mFirstHead) = next;
            (rNext.mHeadNext >= 0 ? mPackets[rNext.mHeadNext].mHeadPrev : mLastHead) = next;
        } else {
            unlinkHead(at);
        }
    }
    unlink(at);
    if (pShapePacket->mDrawSlot == static_cast< u32 >(at) + 1) {
        const_cast< MeshEntry* >(pShapePacket)->mDrawSlot = 0;
    }
    rPacket.mShapePacket = nullptr;
    rPacket.mLightLoader = nullptr;
    rPacket.mLightCtrl = nullptr;
    rPacket.mNext = mFree;
    mFree = at;
    mNumPackets--;
}

// An actor's packets here run together (added together, at one place, and moved together), so the light's are the run of
// packets around pHint's. Each goes out and in again in order, so they run together again after the run of their light.
// (The console moved only the first packet of the light per call, once for each material, so with a run of the new light
// before theirs a mesh of one material kept the old light.)
void DrawBufferShapeDrawer::resetLightSort(const ActorLightCtrl* pLightCtrl, const MeshEntry* pHint) {
    s32 at = find(pHint);
    if (at < 0 || mPackets[at].mLightCtrl != pLightCtrl) {
        return;
    }
    while (mPackets[at].mPrev >= 0 && mPackets[mPackets[at].mPrev].mLightCtrl == pLightCtrl) {
        at = mPackets[at].mPrev;
    }
    s32 count = 0;
    for (s32 idx = at; idx >= 0 && mPackets[idx].mLightCtrl == pLightCtrl; idx = mPackets[idx].mNext) {
        count++;
    }
    for (; count > 0; count--) {
        const s32 next = mPackets[at].mNext;
        MeshEntry* pPacket = mPackets[at].mShapePacket;
        remove(pPacket);
        add(pPacket, pLightCtrl);
        at = next;
    }
}

DrawBuffer::DrawBuffer(Model* pModel)
    : mModelData(pModel->mModelData), mModel(pModel), mMaxActors(0), mNumActors(0), mNumMaterials(0), mMaterialNos(nullptr), mNumShapeDrawers(0),
      mNumOpaShapeDrawers(0), mShapeDrawers(nullptr), mDrawerMaterials(nullptr) {
}

void DrawBuffer::init(int maxActors) {
    mMaxActors = maxActors;
    initTable();
}

void DrawBuffer::reserve(int maxActors) {
    mMaxActors = maxActors;
    for (s32 idx = 0; idx < mNumShapeDrawers; idx++) {
        mShapeDrawers[idx]->reserve(maxActors);
    }
}

void DrawBuffer::add(const LiveActor* pActor) {
    Model* model = MR::getModel(pActor);
    ActorLightCtrl* lightCtrl = MR::getLightCtrl(pActor);

    for (s32 idx = 0; idx < mNumMaterials; idx++) {
        getShapeDrawerByMatNo(idx)->add(model->getMeshEntry(mModelData->getMaterialAt(idx)->getMesh()->mIndex), lightCtrl);
    }
    mNumActors++;
}

void DrawBuffer::remove(const LiveActor* pActor) {
    Model* model = MR::getModel(pActor);

    for (s32 idx = 0; idx < mNumMaterials; idx++) {
        getShapeDrawerByMatNo(idx)->remove(model->getMeshEntry(mModelData->getMaterialAt(idx)->getMesh()->mIndex));
    }
    mNumActors--;
}

// Once for each drawer, with its first material's mesh of the light's actor.
void DrawBuffer::resetLightSort(const ActorLightCtrl* pLightCtrl) {
    Model* model = MR::getModel(pLightCtrl->mActor);
    for (s32 idx = 0; idx < mNumShapeDrawers; idx++) {
        const s32 matNo = mDrawerMaterials[idx];
        mShapeDrawers[idx]->resetLightSort(pLightCtrl, model->getMeshEntry(mModelData->getMaterialAt(matNo)->getMesh()->mIndex));
    }
}

void DrawBuffer::drawOpa() const {
    if (mNumActors > 0) {
        for (s32 idx = 0; idx < mNumOpaShapeDrawers; idx++) {
            getShapeDrawerByIndex(idx)->draw();
        }
    }
}

void DrawBuffer::drawXlu() const {
    if (mNumActors > 0) {
        for (s32 idx = mNumOpaShapeDrawers; idx < mNumShapeDrawers; idx++) {
            getShapeDrawerByIndex(idx)->draw();
        }
    }
}

namespace {
    s32 getSortedMaterialIndex(int materialIndex, Model* pModel) {
        Material* material;
        material = MR::getMaterial(pModel, materialIndex);
        for (s32 idx = 0; idx < materialIndex; idx++) {
            if (MR::getMaterial(pModel, idx)->getID() == material->getID()) {
                return idx;
            }
        }
        return -1;
    }
};  // namespace

void DrawBuffer::initTable() {
    mNumMaterials = MR::getMaterialNum(mModel);
    Model* model = mModel;
    s32 idx, numOpaMaterials;
    numOpaMaterials = 0;
    mNumShapeDrawers = 0;
    for (idx = 0; idx < MR::getMaterialNum(model); idx++) {
        if (::getSortedMaterialIndex(idx, model) < 0) {
            mNumShapeDrawers++;
            if (!MR::getMaterial(model, idx)->isTranslucent()) {
                numOpaMaterials++;
            }
        }
    }
    mNumOpaShapeDrawers = numOpaMaterials;

    mMaterialNos = new s32[mNumMaterials];
    for (s32 idx = 0; idx < mNumMaterials; idx++) {
        mMaterialNos[idx] = -1;
    }

    mShapeDrawers = new DrawBufferShapeDrawer*[mNumShapeDrawers];

    for (s32 idx = 0; idx < mNumShapeDrawers; idx++) {
        mShapeDrawers[idx] = nullptr;
    }

    s32 opaIndex = 0;
    s32 xluIndex = 0;
    for (s32 idx = 0; idx < mNumMaterials; idx++) {
        Material* material = MR::getMaterial(mModel, idx);
        s32 index = ::getSortedMaterialIndex(idx, mModel);

        if (index >= 0) {
            s32 matNo = mMaterialNos[index];
            mMaterialNos[idx] = matNo;
            mShapeDrawers[matNo]->mNumShapes++;
            continue;
        }

        if (!material->isTranslucent()) {
            mMaterialNos[idx] = opaIndex;
            mShapeDrawers[opaIndex] = new DrawBufferShapeDrawer(material, mModel->getMaterialEntry(idx));
            opaIndex++;
        } else {
            mMaterialNos[idx] = xluIndex + mNumOpaShapeDrawers;
            mShapeDrawers[xluIndex + mNumOpaShapeDrawers] = new DrawBufferShapeDrawer(material, mModel->getMaterialEntry(idx));
            xluIndex++;
        }
    }

    // sort Opa
    for (s32 idx = 0; idx < mNumOpaShapeDrawers - 1; idx++) {
        for (s32 idx2 = idx + 1; idx2 < mNumOpaShapeDrawers; idx2++) {
            sortShapeDrawer(idx, idx2);
        }
    }

    // sort Xlu
    for (s32 idx = mNumOpaShapeDrawers; idx < mNumShapeDrawers - 1; idx++) {
        for (s32 idx2 = idx + 1; idx2 < mNumShapeDrawers; idx2++) {
            sortShapeDrawer(idx, idx2);
        }
    }

    for (s32 idx = 0; idx < mNumShapeDrawers; idx++) {
        mShapeDrawers[idx]->init(mMaxActors);
    }

    mDrawerMaterials = new s32[mNumShapeDrawers];
    for (s32 idx = mNumMaterials - 1; idx >= 0; idx--) {
        mDrawerMaterials[mMaterialNos[idx]] = idx;
    }
}

void DrawBuffer::sortShapeDrawer(s32 matNo1, s32 matNo2) {
    DrawBufferShapeDrawer* drawerA = getShapeDrawerByIndex(matNo1);
    DrawBufferShapeDrawer* drawerB = getShapeDrawerByIndex(matNo2);
    const char* nameA = MR::getMaterialName(mModelData, drawerA->mMaterial->mIndex);
    const char* nameB = MR::getMaterialName(mModelData, drawerB->mMaterial->mIndex);

    if (nebula_stricmp(nameA, nameB) > 0) {
        drawerA->swap(drawerB);

        for (s32 idx = 0; idx < mNumMaterials; idx++) {
            if (matNo1 == mMaterialNos[idx]) {
                mMaterialNos[idx] = matNo2;
            } else if (matNo2 == mMaterialNos[idx]) {
                mMaterialNos[idx] = matNo1;
            }
        }
    }
}
