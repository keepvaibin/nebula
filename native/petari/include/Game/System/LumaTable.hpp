#pragma once

// A mod's cooked table (NTBL: a movie's .subs, a clip's .events, a model's .params) checked against its file's length
// before any cell is read (M-088). A .luma can carry a hand-made file under such a name instead of the cook's output,
// and Table reads its cells as they are (Table::getValueFast: a text cell is text() + the cell), so every offset is
// checked here once, at load: the header, the columns, the cells and the words inside the file, the words ending with a
// NUL, and each text cell starting inside the words.

#include "Game/Util/Table.hpp"

#include <cstring>

namespace luma {

    inline bool tableFits(const void* pFile, u32 length) {
        if (pFile == nullptr || length < sizeof(TableData) || std::memcmp(pFile, "NTBL", 4) != 0) {
            return false;
        }
        const TableData* const pData = static_cast< const TableData* >(pFile);
        if (pData->mColumns > 64u || sizeof(TableData) + pData->mColumns * sizeof(TableColumn) > length) {
            return false;
        }
        const u64 cells = static_cast< u64 >(pData->mRows) * pData->mColumns * sizeof(u32);
        if (pData->mRowsAt > length || cells > length - pData->mRowsAt || pData->mTextAt > length ||
            pData->mTextSize > length - pData->mTextAt || (pData->mRowsAt & 3u) != 0u) {
            return false;
        }
        if (pData->mTextSize != 0u && pData->text()[pData->mTextSize - 1u] != '\0') {
            return false;
        }
        const TableColumn* const pColumns = pData->columns();
        const u32* const pCells = pData->cells();
        for (u32 column = 0; column < pData->mColumns; column++) {
            if (pColumns[column].mKind != TableKind_Text) {
                continue;
            }
            for (u32 row = 0; row < pData->mRows; row++) {
                if (pCells[static_cast< u64 >(row) * pData->mColumns + column] >= pData->mTextSize) {
                    return false;  // past the words (none at all when mTextSize is 0)
                }
            }
        }
        return true;
    }

    // The holder's file `pName` (its archive's, else its lender's, as ResourceHolder::findFile finds it) with its
    // length in *pLength; null with none. A template so the unit test needs no ResourceHolder.
    template < class Holder >
    const void* holderFile(const Holder* pHolder, const char* pName, u32* pLength) {
        const auto* pInfo = pHolder->mFileInfoTable->findFileInfo(pName);
        if (pInfo == nullptr && pHolder->mLender != nullptr) {
            pInfo = pHolder->mLender->mFileInfoTable->findFileInfo(pName);
        }
        if (pInfo == nullptr || pInfo->mResource == nullptr) {
            return nullptr;
        }
        *pLength = pInfo->mSize;
        return pInfo->mResource;
    }

}  // namespace luma
