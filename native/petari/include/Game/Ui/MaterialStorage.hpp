#pragma once

#include "Game/Ui/TexMap.hpp"
#include "Game/Ui/UiTypes.hpp"
#include "Game/Util/Color.hpp"
#include <nebula_types.h>

namespace Ui {
    namespace detail {
        // How many of each a material holds (or has room for): the lists are counted, the single records 0 or 1.
        struct StorageNums {
            u32 texMap;
            u32 texSRT;
            u32 texCoordGen;
            u32 indSRT;
            u32 chanCtrl;
            u32 matCol;
            u32 alpComp;
            u32 blendMode;
        };

        // A material's storage block: its parts in this order, each entry 4-byte aligned. The block's size and every
        // part's place are read from this one layout, so an entry that grows moves what follows it and the block grows
        // with it.
        enum StoragePart : u32 {
            StoragePart_TexMap,
            StoragePart_TexSRT,
            StoragePart_TexCoordGen,
            StoragePart_ChanCtrl,
            StoragePart_MatCol,
            StoragePart_AlphaCompare,
            StoragePart_BlendMode,
            StoragePart_IndTexSRT,
            StoragePart_End
        };

        // A part's entry, aligned, and how many of them the block holds.
        inline u32 StorageEntryBytes(StoragePart part) {
            static const u32 cBytes[StoragePart_End] = {
                ROUND_UP(sizeof(TexMap), 4),       ROUND_UP(sizeof(TexSRT), 4),    ROUND_UP(sizeof(TexCoordGen), 4),
                ROUND_UP(sizeof(ChanCtrl), 4),     ROUND_UP(sizeof(Color8), 4),    ROUND_UP(sizeof(AlphaCompare), 4),
                ROUND_UP(sizeof(BlendMode), 4),    ROUND_UP(sizeof(TexSRT), 4),
            };
            return cBytes[part];
        }

        inline u32 StorageCount(const StorageNums& rNums, StoragePart part) {
            const u32 cCounts[StoragePart_End] = {rNums.texMap,   rNums.texSRT,  rNums.texCoordGen, rNums.chanCtrl,
                                                  rNums.matCol,   rNums.alpComp, rNums.blendMode,   rNums.indSRT};
            return cCounts[part];
        }

        // Where `part` starts in the block; StoragePart_End gives the block's bytes.
        inline u32 StorageOffset(const StorageNums& rNums, StoragePart part) {
            u32 at = 0;
            for (u32 i = 0; i < part; i++) {
                at += StorageCount(rNums, static_cast< StoragePart >(i)) * StorageEntryBytes(static_cast< StoragePart >(i));
            }
            return at;
        }

        inline u32 StorageBytes(const StorageNums& rNums) {
            return StorageOffset(rNums, StoragePart_End);
        }
    }  // namespace detail
}  // namespace Ui
