#pragma once

#include <nebula_math.h>

class Table;

// The story events the game's code names. Each one's progress is read from the story progress table once, by name, when
// the game data is made, and a name the table lacks is refused there (P-189: each ask scanned the table by name, and a
// name it lacked read as passed).
enum StoryEvent : u16 {
    StoryEvent_AfterKoopaAttack,           // クッパ襲来後
    StoryEvent_AfterPeachCastleRise,       // ピーチ城浮上後
    StoryEvent_TicoGuideDemoEnd,           // チコガイドデモ終了
    StoryEvent_SpinPermission,             // スピン権利
    StoryEvent_DomeLecture,                // 天球儀レクチャー
    StoryEvent_GalaxyMoveLecture,          // ギャラクシー移動レクチャー
    StoryEvent_StarPieceLecture,           // スターピースレクチャー
    StoryEvent_ButlerInfoA,                // バトラー情報Ａ
    StoryEvent_FoundKoopaJrRobotPlant,     // クッパＪｒロボプラント発見
    StoryEvent_FoundKoopaStarPlant,        // クッパスタープラント発見
    StoryEvent_FoundKoopaJrShipPlant,      // クッパＪｒシッププラント発見
    StoryEvent_FoundKoopaDarkMatterPlant,  // クッパダークマタープラント発見
    StoryEvent_FoundKoopaJrCreaturePlant,  // クッパＪｒクリーチャープラント発見
    StoryEvent_Num
};

class StoryEventTable {
public:
    // Every StoryEvent's progress from `rTable` (its "name" and "progress" columns); a StoryEvent the table lacks is
    // refused.
    explicit StoryEventTable(const Table& rTable);

    u32 getProgress(StoryEvent event) const {
        return mProgress[event];
    }

    // The progress of the event a name read at load names (a mod's story-event flag); a name the table lacks is refused.
    u32 findProgress(const char* pName) const;

    // The table's name for an event.
    static const char* getName(StoryEvent event);

    // Fills pProgress[StoryEvent_Num] from `rTable`: null, or the first StoryEvent's name the table lacks.
    static const char* resolve(const Table& rTable, u32* pProgress);
    // *pProgress for the row named pName: false when the table has no such row or no name or progress column.
    static bool findRow(const Table& rTable, const char* pName, u32* pProgress);

private:
    const Table& mTable;
    u32 mProgress[StoryEvent_Num];
};
