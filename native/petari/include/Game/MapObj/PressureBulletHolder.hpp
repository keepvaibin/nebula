#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/Scene/ScenePools.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/LiveActorUtil.hpp"

// N made at init; a take asks for one more at the next step's start when all are out (P-247), and when all are out within
// one step callEmptyBullet makes it then.
template < class T, s32 N >
class PressureBulletHolder : public NameObj {
public:
    PressureBulletHolder(const char* pName, const char* pBulletName) : NameObj(pName), mBullet(), mBulletName(pBulletName) {}

    virtual void init(const TableIter& /*rIter*/) {
        mBullet.init(N);
        for (s32 i = 0; i < N; i++) {
            createBullet();
        }
    }

    T* callEmptyBullet() {
        ScenePools::ask(this, &growSpare);
        T* pBullet = findDead();
        if (pBullet == nullptr) {
            pBullet = createBullet();
            pBullet->initAfterPlacement();
        }

        return pBullet;
    }

private:
    T* findDead() const {
        for (s32 i = 0; i < mBullet.size(); i++) {
            if (MR::isDead(mBullet[i])) {
                return mBullet[i];
            }
        }

        return nullptr;
    }

    static void growSpare(void* pPool) {
        PressureBulletHolder* pHolder = static_cast< PressureBulletHolder* >(pPool);
        if (pHolder->findDead() == nullptr) {
            pHolder->createBullet()->initAfterPlacement();
        }
    }

    T* createBullet() {
        NebulaArena::CurrentScope scope(Arenas::scene());
        T* pBullet = new T(mBulletName);
        pBullet->initWithoutIter();
        mBullet.push_back(pBullet);
        return pBullet;
    }

    MR::Vector< MR::AssignableArray< T* > > mBullet;
    const char* mBulletName;
};
