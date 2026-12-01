// Stand-ins for what AudSeKeeper.cpp calls past its lookup: joints, sound objects and the arena. The test makes its
// boxes with no joint or sound object, so none of these runs but the arena's; each that should not run aborts.
// The sound object classes are declared here alone (their headers would ask for their whole vtables).
#include "Game/Util/JointUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include <cstdlib>
#include <cstring>

class SoundHandle;

class SoundObject {
public:
    void dispose();
    void process();
};

class AudSoundObject {
public:
    AudSoundObject(Vec3f*, u8, NebulaArena*);
};

void SoundObject::dispose() {
    abort();
}

void SoundObject::process() {
    abort();
}

AudSoundObject::AudSoundObject(Vec3f*, u8, NebulaArena*) {
    abort();
}

namespace MR {
    Joint* getJoint(const LiveActor*, const char*) {
        abort();
    }
    f32 getJointTransX(const Joint*) {
        abort();
    }
    f32 getJointTransY(const Joint*) {
        abort();
    }
    f32 getJointTransZ(const Joint*) {
        abort();
    }
    SoundHandle* startSoundObjectLevel(AudSoundObject*, const char*, s32) {
        abort();
    }
    bool isEqualString(const char* pA, const char* pB) {
        return strcmp(pA, pB) == 0;
    }
}  // namespace MR

NebulaArena* NebulaArena::sCurrent = nullptr;

NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}

void* operator new[](size_t size, NebulaArena*, int) {
    return malloc(size);
}

ArenaOwned::ArenaOwned() : mArena(nullptr) {
}

ArenaOwned::~ArenaOwned() {
    (void)mArena;
}
