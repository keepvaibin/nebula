#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/NameObj/NameObjHolder.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/MotionSignal.hpp"

namespace MR {
    class FunctorBase;
};  // namespace MR

/// @brief Organizes NameObjs by execution category.
class NameObjCategoryList {
public:
    class CategoryInfo {
    public:
        CategoryInfo();

        ~CategoryInfo();

        MR::Vector< MR::AssignableArray< NameObj* > > mNameObjArr;
        MR::FunctorBase* mExecuteBeforeFunction;
        u32 mCheck;  // objects registered before allocateBuffer
    };

    // placeSlot: the NameObj::mListPlace entry this list keeps (an object is in at most one category of a list).
    NameObjCategoryList(u32 categoryNum, NameObjMethod, s32 placeSlot);
    NameObjCategoryList(u32 categoryNum, NameObjMethodConst, s32 placeSlot);

    // Runs a category: each object's method in list order. An add or remove made during the run (MR::connectNow from
    // a call of it) waits for the run's end and is then made, in the order made: the run sees the list it started with.
    void execute(int);
    // Nothing to run in the category (its waiting adds are made at a run's end, so a run of it would do nothing).
    bool isEmpty(int idx) const {
        return mCategoryInfo[idx].mNameObjArr.size() == 0;
    }
    void incrementCheck(NameObj*, int);
    // Sizes each category to the objects counted into it.
    void allocateBuffer();
    void add(NameObj*, int);
    void remove(NameObj*, int);
    // An add or remove waiting for the run of its category to end.
    struct Change {
        NameObj* mObj;
        s32 mCategory;
        bool mAdd;
    };
    void registerExecuteBeforeFunction(const MR::FunctorBase&, int);

    MR::AssignableArray< NameObjCategoryList::CategoryInfo > mCategoryInfo;

    // One of the two is set. The draw list is the only list of const methods: before each draw it names the object the
    // draws belong to (MotionSignal::drawObject).
    NameObjMethod mMethod;
    NameObjMethodConst mMethodConst;
    s32 mPlaceSlot;
    s32 mRunning;  // the category whose run is on, else -1
    MR::Vector< MR::AssignableArray< Change > > mChanges;

private:
    void addNow(NameObj*, int);
    void removeNow(NameObj*, int);
};
