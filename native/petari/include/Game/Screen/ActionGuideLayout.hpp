#pragma once

#include "Game/Screen/LayoutActor.hpp"
#ifdef NEBULA_GAME_MODULE
#include <nebula_format.h>
#else
#include <cstdio>
#endif
#include <cstring>

// One row inside the Help -> Action Guide tab (ActionGuideItem.arc).
// Note: intentionally omits draw() const override so LayoutActor::draw() handles drawing cleanly.
class ActionGuideItem : public LayoutActor {
public:
    ActionGuideItem();

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;
    virtual void control() override;

    void setEntryIndex(s32 entryIndex);

private:
    void refreshText();

    s32 mEntryIndex;
};

// Scrollable 14-entry Action Guide controller attached to the HelpActionGuide tab (10 visible rows).
class ActionGuideLayout : public LayoutActor {
public:
    static const s32 cEntryCount = 14;
    static const s32 cVisibleRowCount = 10;

    ActionGuideLayout();

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;
    virtual void kill() override;
    virtual void control() override;

    void syncToHelp(LayoutActor* pHelpLayout);
    void setScrollOffset(s32 offset);
    s32 getScrollOffset() const { return mScrollOffset; }

    static inline s32 clampScrollOffset(s32 offset);
    static inline f32 rowOffsetY(s32 visibleRowIndex, f32 containerHeight);
    static inline const char* formatActionKey(char* pDst, u32 dstSize, s32 entryIndex);
    static inline const char* formatInstructionKey(char* pDst, u32 dstSize, s32 entryIndex);
    static inline const char* selectActionPane(const char* pLanguagePrefix);
    static inline const char* selectInstructionPane(const char* pLanguagePrefix);

private:
    void refreshRows();
    static inline s32 clampEntryIndex(s32 entryIndex);

    ActionGuideItem* mItems[cVisibleRowCount];
    LayoutActor* mHelpLayout;
    s32 mScrollOffset;
    s32 mHoldRepeatTimer;
};

inline s32 ActionGuideLayout::clampScrollOffset(s32 offset) {
    const s32 maxOffset = cEntryCount - cVisibleRowCount;
    if (offset < 0) {
        return 0;
    }
    if (offset > maxOffset) {
        return maxOffset;
    }
    return offset;
}

inline f32 ActionGuideLayout::rowOffsetY(s32 visibleRowIndex, f32 containerHeight) {
    if (cVisibleRowCount <= 1) {
        return 0.0f;
    }
    const f32 step = containerHeight / static_cast< f32 >(cVisibleRowCount - 1);
    const f32 y = containerHeight * 0.5f - static_cast< f32 >(visibleRowIndex) * step;
    return static_cast< f32 >(static_cast< s32 >(y));
}

inline s32 ActionGuideLayout::clampEntryIndex(s32 entryIndex) {
    if (entryIndex < 1) {
        return 1;
    }
    if (entryIndex > cEntryCount) {
        return cEntryCount;
    }
    return entryIndex;
}

inline const char* ActionGuideLayout::formatActionKey(char* pDst, u32 dstSize, s32 entryIndex) {
    if (pDst == nullptr || dstSize == 0) {
        return "";
    }
#ifdef NEBULA_GAME_MODULE
    nebula_snprintf(pDst, dstSize, "ZZZ_Layout_ActionGuideItem_Action_%02d", clampEntryIndex(entryIndex));
#else
    std::snprintf(pDst, dstSize, "ZZZ_Layout_ActionGuideItem_Action_%02d", clampEntryIndex(entryIndex));
#endif
    return pDst;
}

inline const char* ActionGuideLayout::formatInstructionKey(char* pDst, u32 dstSize, s32 entryIndex) {
    if (pDst == nullptr || dstSize == 0) {
        return "";
    }
#ifdef NEBULA_GAME_MODULE
    nebula_snprintf(pDst, dstSize, "ZZZ_Layout_ActionGuideItem_Instruction_%02d", clampEntryIndex(entryIndex));
#else
    std::snprintf(pDst, dstSize, "ZZZ_Layout_ActionGuideItem_Instruction_%02d", clampEntryIndex(entryIndex));
#endif
    return pDst;
}

inline const char* ActionGuideLayout::selectActionPane(const char* pLanguagePrefix) {
    (void)pLanguagePrefix;
    // LayoutManager::removeUnnecessaryPanes strips other languages and removes the 4-char suffix from the active child.
    return "Action";
}

inline const char* ActionGuideLayout::selectInstructionPane(const char* pLanguagePrefix) {
    (void)pLanguagePrefix;
    // LayoutManager::removeUnnecessaryPanes strips other languages and removes the 4-char suffix from the active child.
    return "Instruction";
}
