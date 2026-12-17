#include "Game/NameObj/NameObjCategoryList.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/System/LumaPlayer.hpp"

NameObjCategoryList::NameObjCategoryList(u32 categoryNum, NameObjMethod pMethod, s32 placeSlot)
    : mCategoryInfo(categoryNum), mMethod(pMethod), mMethodConst(nullptr), mPlaceSlot(placeSlot), mRunning(-1), mChanges() {
}

NameObjCategoryList::NameObjCategoryList(u32 categoryNum, NameObjMethodConst pMethod, s32 placeSlot)
    : mCategoryInfo(categoryNum), mMethod(nullptr), mMethodConst(pMethod), mPlaceSlot(placeSlot), mRunning(-1), mChanges() {
}

void NameObjCategoryList::execute(int idx) {
    CategoryInfo* pCategoryInfo = &mCategoryInfo[idx];

    if (pCategoryInfo->mNameObjArr.size() == 0) {
        return;
    }

    if (pCategoryInfo->mExecuteBeforeFunction != nullptr) {
        (*pCategoryInfo->mExecuteBeforeFunction)();
    }

    // By index: the list neither moves nor changes during the run (its adds and removes wait in mChanges).
    MR::Vector< MR::AssignableArray< NameObj* > >& rArray = pCategoryInfo->mNameObjArr;
    const s32 outer = mRunning;
    mRunning = idx;
    if (mMethodConst != nullptr) {
        for (s32 i = 0; i < rArray.size(); i++) {
            NameObj* pObj = rArray[i];
            MotionSignal::drawObject(pObj->mDrawSlot, pObj->mMotionEpoch);
            (pObj->*mMethodConst)();
        }
    } else if (luma::player::count() == 0) {
        for (s32 i = 0; i < rArray.size(); i++) {
            (rArray[i]->*mMethod)();
        }
    } else {
        // An object that holds a mod's extra player runs for that one.
        for (s32 i = 0; i < rArray.size(); i++) {
            const MarioAccess::ActingPlayer acting(luma::player::heldBy(rArray[i]));
            (rArray[i]->*mMethod)();
        }
    }
    mRunning = outer;

    // The run's changes, in the order made (a change one makes waits for the next of them).
    if (outer < 0) {
        for (s32 i = 0; i < mChanges.size(); i++) {
            const Change change = mChanges[i];
            if (change.mAdd) {
                addNow(change.mObj, change.mCategory);
            } else {
                removeNow(change.mObj, change.mCategory);
            }
        }
        mChanges.clear();
    }
}

void NameObjCategoryList::incrementCheck(NameObj*, int index) {
    mCategoryInfo[index].mCheck++;
}

void NameObjCategoryList::allocateBuffer() {
    for (CategoryInfo& rInfo : mCategoryInfo) {
        if (rInfo.mCheck != 0) {
            rInfo.mNameObjArr.mArray.init(static_cast< s32 >(rInfo.mCheck));
        }
    }
}

void NameObjCategoryList::add(NameObj* pObj, int idx) {
    if (mRunning >= 0) {
        const Change change = {pObj, idx, true};
        mChanges.push_back(change);
        return;
    }
    addNow(pObj, idx);
}

void NameObjCategoryList::remove(NameObj* pObj, int idx) {
    if (mRunning >= 0) {
        const Change change = {pObj, idx, false};
        mChanges.push_back(change);
        return;
    }
    removeNow(pObj, idx);
}

void NameObjCategoryList::addNow(NameObj* pObj, int idx) {
    MR::Vector< MR::AssignableArray< NameObj* > >& rArray = mCategoryInfo[idx].mNameObjArr;
    pObj->mListPlace[mPlaceSlot] = rArray.size();
    rArray.push_back(pObj);
}

// The last object takes the removed one's place.
void NameObjCategoryList::removeNow(NameObj* pObj, int idx) {
    MR::Vector< MR::AssignableArray< NameObj* > >& rArray = mCategoryInfo[idx].mNameObjArr;
    const s32 size = rArray.size();
    s32 place = pObj->mListPlace[mPlaceSlot];
    if (place < 0 || place >= size || rArray[place] != pObj) {
        for (place = 0; place < size && rArray[place] != pObj; place++) {
        }
        if (place == size) {
            return;
        }
    }

    NameObj* pLast = rArray[size - 1];
    rArray[place] = pLast;
    pLast->mListPlace[mPlaceSlot] = place;
    pObj->mListPlace[mPlaceSlot] = -1;
    rArray.pop_back();
}

void NameObjCategoryList::registerExecuteBeforeFunction(const MR::FunctorBase& rFunc, int idx) {
    NameObjCategoryList::CategoryInfo* pCategoryInfo = &mCategoryInfo[idx];

    pCategoryInfo->mExecuteBeforeFunction = rFunc.clone(nullptr);
}

NameObjCategoryList::CategoryInfo::CategoryInfo() : mNameObjArr(), mExecuteBeforeFunction(nullptr), mCheck(0) {
}

NameObjCategoryList::CategoryInfo::~CategoryInfo() {
}
