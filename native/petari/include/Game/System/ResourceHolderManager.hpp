#pragma once

#include "Game/Util/Array.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/StringUtil.hpp"

class CreateResourceHolderArgs;
class NebulaArena;
class LayoutHolder;
class ResourceHolder;
class ResourceHolderManager;

namespace MR {
    class FormattedName;
}

typedef bool (*MakeArchiveFileNameFuncPtr)(MR::FormattedName&, const char*);

class CreateResourceHolderArgs {
public:
    CreateResourceHolderArgs();

    ResourceHolder* mResourceHolder;
    LayoutHolder* mLayoutHolder;
    NebulaArena* mArena;
};

class ResourceHolderManagerName2Resource {
public:
    ResourceHolderManagerName2Resource() : mResourceHolder(), mLayoutHolder(), mHash(), mName(), mArena() {
    }

    /// @brief Copies the contents from `other` to `this`.
    /// @param other A reference to the `ResourceHolderManagerName2Resource` to copy.
    /// @return A reference to `this`.
    ResourceHolderManagerName2Resource& operator=(const ResourceHolderManagerName2Resource& other);

    // Whether this is the archive named pName (its file name, case-free) whose lower-case hash is `hash`: the hash
    // first, then the name, so two names with one hash are two archives.
    bool isNamed(const char* pName, u32 hash) const {
        return mHash == hash && MR::isEqualStringCase(mName, pName);
    }

    // An archive held both as a model's and as a layout's has an entry for each.
    bool isKind(bool layout) const {
        return layout ? mLayoutHolder != nullptr : mResourceHolder != nullptr;
    }

    ResourceHolder* mResourceHolder;
    LayoutHolder* mLayoutHolder;
    u32 mHash;
    char* mName;  // its own copy, in the root arena; given back when the entry goes
    NebulaArena* mArena;
};

class ResourceHolderManager {
public:
    ResourceHolderManager();

    ResourceHolder* createAndAdd(const char* pArcName, NebulaArena*);
    // Whether createAndAdd would find the archive and it holds the model of its name (MR::getArchiveModelName).
    bool isModel(const char* pArcName);
    LayoutHolder* createAndAddLayoutHolder(const char* pArcName, NebulaArena*);
    LayoutHolder* createAndAddLayoutHolderRawData(const char* pArcPath);
    LayoutHolder* createAndAddGameLayoutHolder(const char* pArcName);
    // Drops the holders made in pArena (it is going).
    void removeArenaHolders(NebulaArena* pArena);

    // The entry of [pBegin, pEnd) named pName (ResourceHolderManagerName2Resource::isNamed) that holds a layout's
    // archive, or a model's; null when none.
    static ResourceHolderManagerName2Resource* findIn(ResourceHolderManagerName2Resource* pBegin,
                                                      ResourceHolderManagerName2Resource* pEnd, const char* pName, bool layout) {
        const u32 hash = MR::getHashCodeLower(pName);
        for (ResourceHolderManagerName2Resource* pIter = pBegin; pIter != pEnd; pIter++) {
            if (pIter->isNamed(pName, hash) && pIter->isKind(layout)) {
                return pIter;
            }
        }
        return nullptr;
    }

private:
    typedef void (ResourceHolderManager::*CreateHolderFunc)(const char*, CreateResourceHolderArgs*);

    ResourceHolderManagerName2Resource* createAndAddInner(const char* pArcName, MakeArchiveFileNameFuncPtr, CreateHolderFunc create,
                                                          bool layout);
    void createResourceHolder(const char* pArcPath, CreateResourceHolderArgs*);
    void createLayoutHolder(const char* pArcPath, CreateResourceHolderArgs*);
    ResourceHolderManagerName2Resource* add(const char* pPath, const CreateResourceHolderArgs&);
    ResourceHolderManagerName2Resource* find(const char* pName, bool layout);

private:
    MR::InlineVector< ResourceHolderManagerName2Resource, 512 > mResourceArray;
};
