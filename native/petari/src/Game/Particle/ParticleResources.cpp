#include "Game/Particle/ParticleResources.hpp"
#include "Game/Particle/ChildShape.hpp"
#include "Game/Particle/EmitterDynamics.hpp"
#include "Game/Particle/ExTexShape.hpp"
#include "Game/Particle/ExtraShape.hpp"
#include "Game/Particle/ParticleField.hpp"
#include "Game/Particle/ParticleKey.hpp"
#include "Game/Particle/ParticleResource.hpp"
#include "Game/Particle/ParticleShape.hpp"
#include "Game/Particle/ParticleSubstance.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/StringUtil.hpp"
#include <cstring>
#include <nebula_module.h>

namespace {
    void refusePlace(u32 resource, const char* pWhat, u32 place, u32 count) {
        NEBULA_PANIC("particle resource %u: its %s names texture place %u of %u", resource, pWhat, place, count);
    }

    // P-192: a place past the resource's list, or a list entry past the file's textures, was read past its table.
    void checkTexturePlaces(const ParticleResourceData& rData, const void* pFile, u32 textures, u32 resource) {
        const u32 places = rData.mTextureIndexCount;
        const u32* pList = particleRecord< u32 >(pFile, rData.mTextureIndices);
        for (u32 k = 0; k < places; k++) {
            if (pList[k] >= textures) {
                NEBULA_PANIC("particle resource %u: texture list entry %u is texture %u of %u", resource, k, pList[k], textures);
            }
        }
        const ParticleShapeData* pShape = particleRecord< ParticleShapeData >(pFile, rData.mShape);
        if (places != 0 && pShape->mTexIdx >= places) {
            refusePlace(resource, "sprite", pShape->mTexIdx, places);
        }
        if (pShape->mTexIdxTable != 0) {
            const u32* pKeys = particleRecord< u32 >(pFile, pShape->mTexIdxTable);
            for (u32 k = 0; k < pShape->mTexAnmKeyNum; k++) {
                if (pKeys[k] >= places) {
                    refusePlace(resource, "texture animation", pKeys[k], places);
                }
            }
        } else if (pShape->mTexAnm != 0 && pShape->mTexAnmKeyNum != 0) {
            NEBULA_PANIC("particle resource %u: a texture animation of %u keys with no table", resource, pShape->mTexAnmKeyNum);
        }
        if (rData.mChild != 0) {
            const ChildShapeData* pChild = particleRecord< ChildShapeData >(pFile, rData.mChild);
            if (places != 0 && pChild->mTexIdx >= places) {
                refusePlace(resource, "child", pChild->mTexIdx, places);
            }
        }
        if (rData.mExTex != 0) {
            const ExTexShapeData* pExTex = particleRecord< ExTexShapeData >(pFile, rData.mExTex);
            if (pExTex->mUseIndirect != 0 && pExTex->mIndTexIdx >= places) {
                refusePlace(resource, "indirect texture", pExTex->mIndTexIdx, places);
            }
            if (pExTex->mUseSecTex != 0 && pExTex->mSecTexIdx >= places) {
                refusePlace(resource, "second texture", pExTex->mSecTexIdx, places);
            }
        }
    }
}  // namespace

ParticleResources::ParticleResources(void const* pFile, NebulaArena* pHeap) : mpHeap(pHeap) {
    const ParticleFileHeader* pHeader = static_cast< const ParticleFileHeader* >(pFile);
    if (pHeader->mMagic != cParticleFileMagic || pHeader->mVersion != cParticleFileVersion) {
        NEBULA_PANIC("ParticleResources: not a cooked particle file of this version (the importer cooks it)");
    }
    mResNum = pHeader->mResourceCount;
    mTexNum = pHeader->mTextureCount;
    mpSubstances = particleRecord< ParticleSubstanceData >(pFile, pHeader->mSubstances);
    mSubstanceCount = pHeader->mSubstances != 0 ? pHeader->mSubstanceCount : 0;
    mpResArr = new (pHeap, 0) ParticleResource*[mResNum];
    mpTexArr = new (pHeap, 0) ParticleTexture*[mTexNum];

    const ParticleResourceData* pResources = particleRecord< ParticleResourceData >(pFile, pHeader->mResources);
    mUserIndexCount = 0;
    for (u32 i = 0; i < mResNum; i++) {
        if (pResources[i].mUserIndex >= mUserIndexCount) {
            mUserIndexCount = pResources[i].mUserIndex + 1;
        }
    }
    mpByUserIndex = new (pHeap, 0) ParticleResource*[mUserIndexCount];
    for (u32 i = 0; i < mUserIndexCount; i++) {
        mpByUserIndex[i] = nullptr;
    }

    for (u32 i = 0; i < mResNum; i++) {
        const ParticleResourceData& data = pResources[i];
        ParticleResource* pRes = new (pHeap, 0) ParticleResource();
        pRes->mUsrIdx = data.mUserIndex;
        pRes->mpDynamicsBlock = new (pHeap, 0) EmitterDynamics(particleRecord< EmitterDynamicsData >(pFile, data.mDynamics));
        pRes->mpBaseShape = new (pHeap, 0) ParticleShape(pFile, particleRecord< ParticleShapeData >(pFile, data.mShape));
        if (data.mExtra != 0) {
            pRes->mpExtraShape = new (pHeap, 0) ExtraShape(particleRecord< ExtraShapeData >(pFile, data.mExtra));
        }
        if (data.mChild != 0) {
            pRes->mpChildShape = new (pHeap, 0) ChildShape(particleRecord< ChildShapeData >(pFile, data.mChild));
        }
        if (data.mExTex != 0) {
            pRes->mpExTexShape = new (pHeap, 0) ExTexShape(particleRecord< ExTexShapeData >(pFile, data.mExTex));
        }
        pRes->mFieldBlockNum = 0;
        if (data.mFieldCount != 0) {
            const ParticleFieldData* pFields = particleRecord< ParticleFieldData >(pFile, data.mFields);
            pRes->mpFieldBlocks = new (pHeap, 0) ParticleField*[data.mFieldCount];
            for (u32 k = 0; k < data.mFieldCount; k++) {
                if (!ParticleField::isKnownType(pFields[k])) {
                    nebula_log("particle resource %u: field %u is of type %u, which the game does not know; it is left out\n", i, k,
                               pFields[k].mType);
                    continue;
                }
                pRes->mpFieldBlocks[pRes->mFieldBlockNum++] = new (pHeap, 0) ParticleField(&pFields[k], pHeap);
            }
        }
        pRes->mKeyBlockNum = data.mKeyCount;
        if (data.mKeyCount != 0) {
            const u32* pKeys = particleRecord< u32 >(pFile, data.mKeys);
            pRes->mpKeyBlocks = new (pHeap, 0) ParticleKey*[data.mKeyCount];
            for (u32 k = 0; k < data.mKeyCount; k++) {
                pRes->mpKeyBlocks[k] = new (pHeap, 0) ParticleKey(particleRecord< ParticleKeyData >(pFile, pKeys[k]));
            }
        }
        pRes->mpTDB1 = particleRecord< u32 >(pFile, data.mTextureIndices);
        checkTexturePlaces(data, pFile, mTexNum, i);
        pRes->init();
        mpResArr[i] = pRes;
        if (mpByUserIndex[data.mUserIndex] == nullptr) {
            mpByUserIndex[data.mUserIndex] = pRes;
        }
    }

    const ParticleTextureEntry* pTextures = particleRecord< ParticleTextureEntry >(pFile, pHeader->mTextures);
    for (u32 i = 0; i < mTexNum; i++) {
        mpTexArr[i] = new (pHeap, 0) ParticleTexture(particleRecord< char >(pFile, pTextures[i].mName),
                                                     particleRecord< NebulaTextureInfo >(pFile, pTextures[i].mInfo));
    }
}

const ParticleSubstanceData* ParticleResources::substanceOf(u32 effectHash) const {
    return ParticleSubstance::find(mpSubstances, mSubstanceCount, effectHash);
}

void ParticleResources::swapTexture(const GameTexture& rTexture, const char* pName) {
    for (u32 i = 0; i < mTexNum; i++) {
        if (MR::isEqualString(pName, mpTexArr[i]->getName())) {
            mpTexArr[i]->getTexture()->set(rTexture);
            return;
        }
    }
}
