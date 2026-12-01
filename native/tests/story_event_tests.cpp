// SPDX-License-Identifier: GPL-3.0-only
// The story events by id (Game/System/StoryEvent.hpp, P-189): each event the code names is read from the story progress
// table once, by name, at load; a table that lacks one is refused there (an ask scanned the table by name, and a name
// it lacked read as passed).
#include "Game/System/StoryEvent.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/Table.hpp"

#include <stdio.h>
#include <string.h>
#include <vector>

// The one string compare the table and the events need (StringUtil.cpp brings the message system with it).
namespace MR {
    bool isEqualString(const char* pStr1, const char* pStr2) {
        return strcmp(pStr1, pStr2) == 0;
    }
}  // namespace MR

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // A cooked story progress table (NTBL): a "name" text column and a "progress" int column, a row for each event but
    // `skip` (StoryEvent_Num for none), event i at progress 10 * i + 3; without the progress column when `noProgress`.
    std::vector< u32 > makeTable(s32 skip, bool noProgress = false) {
        std::vector< const char* > names;
        for (s32 i = 0; i < StoryEvent_Num; i++) {
            if (i != skip) {
                names.push_back(StoryEventTable::getName(static_cast< StoryEvent >(i)));
            }
        }
        const u32 columns = noProgress ? 1 : 2;
        const u32 rows = static_cast< u32 >(names.size());
        std::vector< char > text;
        std::vector< u32 > offsets;
        for (const char* pName : names) {
            offsets.push_back(static_cast< u32 >(text.size()));
            text.insert(text.end(), pName, pName + strlen(pName) + 1);
        }
        const u32 headerWords = sizeof(TableData) / 4;
        const u32 columnWords = columns * sizeof(TableColumn) / 4;
        const u32 rowsAt = (headerWords + columnWords) * 4;
        const u32 textAt = rowsAt + rows * columns * 4;
        std::vector< u32 > words((textAt + text.size() + 3) / 4, 0);
        TableData* pData = reinterpret_cast< TableData* >(words.data());
        memcpy(pData->mMagic, "NTBL", 4);
        pData->mRows = rows;
        pData->mColumns = columns;
        pData->mRowsAt = rowsAt;
        pData->mTextAt = textAt;
        pData->mTextSize = static_cast< u32 >(text.size());
        TableColumn* pColumns = reinterpret_cast< TableColumn* >(pData + 1);
        pColumns[0] = {MR::getHashCode("name"), 0xFFFFFFFFu, TableKind_Text, 32};
        if (!noProgress) {
            pColumns[1] = {MR::getHashCode("progress"), 0xFFFFFFFFu, TableKind_Int, 32};
        }
        u32* pCells = &words[rowsAt / 4];
        s32 event = 0;
        for (u32 row = 0; row < rows; row++, event++) {
            if (event == skip) {
                event++;
            }
            pCells[row * columns] = offsets[row];
            if (!noProgress) {
                pCells[row * columns + 1] = static_cast< u32 >(10 * event + 3);
            }
        }
        memcpy(reinterpret_cast< char* >(words.data()) + textAt, text.data(), text.size());
        return words;
    }
}  // namespace

int main() {
    {
        std::vector< u32 > words = makeTable(StoryEvent_Num);
        Table table;
        table.attach(words.data());
        u32 progress[StoryEvent_Num] = {};
        expect(StoryEventTable::resolve(table, progress) == nullptr, "a full table: every event found");
        bool same = true;
        for (s32 i = 0; i < StoryEvent_Num; i++) {
            same = same && progress[i] == static_cast< u32 >(10 * i + 3);
        }
        expect(same, "a full table: each event's progress its row's");
        StoryEventTable events(table);
        expect(events.getProgress(StoryEvent_StarPieceLecture) == 10 * StoryEvent_StarPieceLecture + 3,
               "the table's progress for an event by id");
        expect(events.findProgress("バトラー情報Ａ") == 10 * StoryEvent_ButlerInfoA + 3, "a name read at load finds its row");
        u32 unknown = 77;
        expect(!StoryEventTable::findRow(table, "まだない出来事", &unknown) && unknown == 77,
               "a name the table lacks finds no row");
        expect(!StoryEventTable::findRow(table, nullptr, &unknown), "no name finds no row");
    }
    {
        std::vector< u32 > words = makeTable(StoryEvent_DomeLecture);
        Table table;
        table.attach(words.data());
        u32 progress[StoryEvent_Num] = {};
        const char* pMissing = StoryEventTable::resolve(table, progress);
        expect(pMissing != nullptr && strcmp(pMissing, "天球儀レクチャー") == 0,
               "a table without an event the code names is refused, naming it");
    }
    {
        std::vector< u32 > words = makeTable(StoryEvent_Num, true);
        Table table;
        table.attach(words.data());
        u32 progress[StoryEvent_Num] = {};
        expect(StoryEventTable::resolve(table, progress) != nullptr, "a table without the progress column is refused");
    }
    {
        Table table;
        u32 progress[StoryEvent_Num] = {};
        expect(StoryEventTable::resolve(table, progress) != nullptr, "no table is refused");
    }
    if (sFailures == 0) {
        printf("story events: pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
