#pragma once

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Util/Array.hpp"
#include "Game/System/NebulaArena.hpp"

class AudSoundObject;
class Joint;

class AudSeKeeperBox {
public:
    AudSeKeeperBox();

    ~AudSeKeeperBox();
    void update();
    // At pJoint, named pName (copied).
    void add(Joint* pJoint, const char* pName);
    void updateJointPos();
    // By name and its full hash (P-204: a box was found by the low 16 bits of its name's hash).
    bool isEqualName(const char* pName, u32 hash) const;

    AudSoundObject* mSoundObj;
    Joint* mJoint;
    Vec3f mPos;
    u32 mHash;
    const char* mName;
};

// Level sounds at an actor's joints, one box per joint. Each box is allocated alone: its sound object holds a
// pointer to the box's position.
class AudSeKeeper : public ArenaOwned {
public:
    AudSeKeeper(LiveActor* pActor, int boxNumHint);

    ~AudSeKeeper();
    void update();
    void makeBox(const char* pJointName, const char* pJointName2);
    bool playLevel(const char* pJointName, const char* pSoundName);
    int getBoxEqualName(const char* pJointName);

    LiveActor* mActor;
    MR::Vector< MR::AssignableArray< AudSeKeeperBox* > > mBoxes;
};
