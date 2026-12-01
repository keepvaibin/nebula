#include "Game/System/StoryEvent.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/Table.hpp"

namespace {
    const char* const cStoryEventNames[StoryEvent_Num] = {
        "クッパ襲来後",
        "ピーチ城浮上後",
        "チコガイドデモ終了",
        "スピン権利",
        "天球儀レクチャー",
        "ギャラクシー移動レクチャー",
        "スターピースレクチャー",
        "バトラー情報Ａ",
        "クッパＪｒロボプラント発見",
        "クッパスタープラント発見",
        "クッパＪｒシッププラント発見",
        "クッパダークマタープラント発見",
        "クッパＪｒクリーチャープラント発見",
    };
};  // namespace

StoryEventTable::StoryEventTable(const Table& rTable) : mTable(rTable) {
    const char* pMissing = resolve(rTable, mProgress);
    if (pMissing != nullptr) {
        NEBULA_PANIC("story: the story progress table has no event %s", pMissing);
    }
}

u32 StoryEventTable::findProgress(const char* pName) const {
    u32 progress = 0;
    if (!findRow(mTable, pName, &progress)) {
        NEBULA_PANIC("story: the story progress table has no event %s", pName != nullptr ? pName : "(none)");
    }
    return progress;
}

const char* StoryEventTable::getName(StoryEvent event) {
    return cStoryEventNames[event];
}

const char* StoryEventTable::resolve(const Table& rTable, u32* pProgress) {
    for (s32 i = 0; i < StoryEvent_Num; i++) {
        if (!findRow(rTable, cStoryEventNames[i], &pProgress[i])) {
            return cStoryEventNames[i];
        }
    }
    return nullptr;
}

bool StoryEventTable::findRow(const Table& rTable, const char* pName, u32* pProgress) {
    const s32 nameColumn = rTable.searchItemInfo("name");
    const s32 progressColumn = rTable.searchItemInfo("progress");
    if (pName == nullptr || nameColumn < 0 || progressColumn < 0) {
        return false;
    }

    for (s32 row = 0; row < rTable.getNumEntries(); row++) {
        const char* pRowName = nullptr;
        rTable.getValueFast(row, nameColumn, &pRowName);
        if (MR::isEqualString(pRowName, pName)) {
            return rTable.getValueFast(row, progressColumn, pProgress);
        }
    }
    return false;
}
