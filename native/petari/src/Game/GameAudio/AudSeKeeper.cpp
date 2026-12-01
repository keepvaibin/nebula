#include "Game/GameAudio/AudSeKeeper.hpp"
#include "Game/AudioLib/AudSoundObject.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Util/StringUtil.hpp"
#include <cstring>

AudSeKeeperBox::AudSeKeeperBox() : mSoundObj(nullptr), mJoint(nullptr), mHash(0), mName(nullptr) {
}

AudSeKeeperBox::~AudSeKeeperBox() {
    if (mSoundObj != nullptr) {
        mSoundObj->dispose();
        delete mSoundObj;
    }
    delete[] mName;
}

void AudSeKeeperBox::update() {
    updateJointPos();
    if (mSoundObj != nullptr) {
        mSoundObj->process();
    }
}

void AudSeKeeperBox::add(Joint* pJoint, const char* pName) {
    mJoint = pJoint;
    mHash = MR::getHashCode(pName);
    const u32 size = static_cast< u32 >(strlen(pName)) + 1;
    char* pCopy = new (NebulaArena::findFromRoot(this), 0) char[size];
    memcpy(pCopy, pName, size);
    mName = pCopy;
    updateJointPos();
    mSoundObj = new AudSoundObject(&mPos, 8, NebulaArena::current());
}

bool AudSeKeeperBox::isEqualName(const char* pName, u32 hash) const {
    return mHash == hash && MR::isEqualString(mName, pName);
}

void AudSeKeeperBox::updateJointPos() {
    mPos.x = MR::getJointTransX(mJoint);
    mPos.y = MR::getJointTransY(mJoint);
    mPos.z = MR::getJointTransZ(mJoint);
}

AudSeKeeper::AudSeKeeper(LiveActor* pActor, int boxNumHint) : ArenaOwned(), mActor(pActor) {
    mBoxes.init(boxNumHint > 0 ? boxNumHint : 1);
}

AudSeKeeper::~AudSeKeeper() {
    for (int idx = 0; idx < mBoxes.size(); idx++) {
        delete mBoxes[idx];
    }
}

void AudSeKeeper::update() {
    for (int idx = 0; idx < mBoxes.size(); idx++) {
        mBoxes[idx]->update();
    }
}

// A box is named by pJointName2 when given, else by its joint.
void AudSeKeeper::makeBox(const char* pJointName, const char* pJointName2) {
    Joint* joint = MR::getJoint(mActor, pJointName);
    const char* pName = pJointName2 != nullptr ? pJointName2 : pJointName;

    if (getBoxEqualName(pName) >= 0) {
        return;
    }

    AudSeKeeperBox* pBox = new AudSeKeeperBox();
    pBox->add(joint, pName);
    mBoxes.push_back(pBox);
}

bool AudSeKeeper::playLevel(const char* pJointName, const char* pSoundName) {
    const int idx = getBoxEqualName(pJointName);
    if (idx < 0) {
        return false;
    }
    MR::startSoundObjectLevel(mBoxes[idx]->mSoundObj, pSoundName);
    return true;
}

int AudSeKeeper::getBoxEqualName(const char* pJointName) {
    const u32 hash = MR::getHashCode(pJointName);
    for (int idx = 0; idx < mBoxes.size(); idx++) {
        if (mBoxes[idx]->isEqualName(pJointName, hash)) {
            return idx;
        }
    }
    return -1;
}
