#include "Game/System/NebulaTextReplace.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/TextRunBuffer.hpp"

#include <cstring>

namespace NebulaTextReplace {
    u32 sRuleNum = 0;
}

namespace {
    using TextReplaceMatch::Rule;

    struct Slot {
        const void* mOwner;  // null: free
        u64 mHandle;
        s32 mOrder;
        Rule mRule;
    };

    // One text a message has been shown as.
    struct Variant {
        TextRunBuffer* mRuns;
        Variant* mNext;
    };

    // A message's results, found by where its runs are. A source's memory may hold another text later (a text built at
    // run time, an archive's room used again), so the source is taken again at each look and its results stand only
    // while its content's hash does: an old source is never read.
    struct Entry {
        TextRuns mSource;
        u64 mHash;
        u32 mGeneration;
        const Variant* mShown;  // null: as the source
        Variant* mVariants;
        Entry* mNext;
    };

    const u32 cBuckets = 4096;

    Slot* sSlots = nullptr;               // cRulesMost of them, made at the first rule
    const Rule* sOrder[NebulaTextReplace::cRulesMost];  // the standing rules as they are tried
    Entry** sBuckets = nullptr;
    TextRunBuffer* sScratch = nullptr;
    u64 sLastHandle = 0;
    u32 sGeneration = 0;
    u32 sOriginal = 0;

    // The rules in their order: the mods' list order, then the order of the calls (handles rise).
    void changed() {
        u32 num = 0;
        const Slot* sorted[NebulaTextReplace::cRulesMost];
        for (u32 i = 0; i < NebulaTextReplace::cRulesMost; i++) {
            const Slot* const pSlot = &sSlots[i];
            if (pSlot->mOwner == nullptr) {
                continue;
            }
            u32 at = num++;
            for (; at > 0 && (sorted[at - 1]->mOrder > pSlot->mOrder ||
                              (sorted[at - 1]->mOrder == pSlot->mOrder && sorted[at - 1]->mHandle > pSlot->mHandle));
                 at--) {
                sorted[at] = sorted[at - 1];
            }
            sorted[at] = pSlot;
        }
        for (u32 i = 0; i < num; i++) {
            sOrder[i] = &sorted[i]->mRule;
        }
        NebulaTextReplace::sRuleNum = num;
        sGeneration++;
    }

    Slot* freeSlot() {
        if (sSlots == nullptr) {
            sSlots = new (NebulaArena::kept(), 0) Slot[NebulaTextReplace::cRulesMost]();
            sBuckets = new (NebulaArena::kept(), 0) Entry*[cBuckets]();
            sScratch = new (NebulaArena::kept(), 0) TextRunBuffer();
        }
        for (u32 i = 0; i < NebulaTextReplace::cRulesMost; i++) {
            if (sSlots[i].mOwner == nullptr) {
                return &sSlots[i];
            }
        }
        return nullptr;
    }

    Slot* playerSlot(const void* pOwner) {
        for (u32 i = 0; sSlots != nullptr && i < NebulaTextReplace::cRulesMost; i++) {
            if (sSlots[i].mOwner == pOwner && (sSlots[i].mRule.mFlags & TextReplaceMatch::Rule_PlayerName) != 0) {
                return &sSlots[i];
            }
        }
        return nullptr;
    }

    struct BufferSink {
        TextRunBuffer* mOut;
        const TextRuns* mSource;
        void code(char32_t c) {
            mOut->addCode(c);
        }
        void tag(const MessageTagRecord& rTag) {
            mOut->addRecord(*mSource, rTag);
        }
    };

    // Two results of one source: the same characters and the same tags in the same places.
    bool isSame(const TextRuns& rA, const TextRuns& rB) {
        const TextRunPos endA = TextRunReader::end(rA);
        TextRunReader a(rA, endA);
        TextRunReader b(rB, TextRunReader::end(rB));
        for (;;) {
            u32 codeA = 0;
            u32 codeB = 0;
            const MessageTagRecord* pTagA = nullptr;
            const MessageTagRecord* pTagB = nullptr;
            const TextRunReader::Item itemA = a.Next(&codeA, &pTagA);
            const TextRunReader::Item itemB = b.Next(&codeB, &pTagB);
            if (itemA != itemB || codeA != codeB) {
                return false;
            }
            if (itemA == TextRunReader::Item_End) {
                return true;
            }
            if (itemA == TextRunReader::Item_Tag &&
                (pTagA->mGroup != pTagB->mGroup || pTagA->mTag != pTagB->mTag || pTagA->mParamNum != pTagB->mParamNum ||
                 (pTagA->mParamNum != 0 && memcmp(rA.getParams(*pTagA), rB.getParams(*pTagB), pTagA->mParamNum * sizeof(u16)) != 0))) {
                return false;
            }
        }
    }

    const Variant* match(Entry* pEntry) {
        sScratch->clear();
        BufferSink sink = {sScratch, &pEntry->mSource};
        TextReplaceMatch::Matcher matcher(sOrder, NebulaTextReplace::sRuleNum);
        if (matcher.run(pEntry->mSource, sink) == 0) {
            return nullptr;
        }
        const TextRuns result = sScratch->view();
        for (const Variant* pVariant = pEntry->mVariants; pVariant != nullptr; pVariant = pVariant->mNext) {
            if (isSame(pVariant->mRuns->view(), result)) {
                return pVariant;
            }
        }
        Variant* const pVariant = new (NebulaArena::kept(), 0) Variant();
        pVariant->mRuns = new (NebulaArena::kept(), 0) TextRunBuffer();
        pVariant->mRuns->assign(*sScratch);
        pVariant->mNext = pEntry->mVariants;
        pEntry->mVariants = pVariant;
        return pVariant;
    }

    u64 mix(u64 hash, u64 value) {
        return (hash ^ value) * 0x100000001B3ull;
    }

    // Everything of a text a result is made from: its runs, code points, tags, parameters, strings and arguments.
    u64 hashOf(const TextRuns& rText, u64 hash) {
        hash = mix(hash, rText.mRunNum);
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            hash = mix(mix(hash, rRun.mKind), rRun.mCount);
            if (rRun.mKind == MessageRunKind_Text) {
                for (u32 i = 0; i < rRun.mCount; i++) {
                    hash = mix(hash, rText.getText(rRun)[i]);
                }
                continue;
            }
            const MessageTagRecord& rTag = rText.getTag(rRun);
            hash = mix(mix(mix(mix(hash, rTag.mGroup), rTag.mTag), rTag.mStringForm), rTag.mParamNum);
            for (u32 i = 0; i < rTag.mParamNum; i++) {
                hash = mix(hash, rText.getParams(rTag)[i]);
            }
            if (rTag.mStringForm == MessageTagString_Runs) {
                hash = hashOf(rText.getArgument(rTag), hash);
                continue;
            }
            hash = mix(hash, rTag.mStringNum);
            for (u32 i = 0; i < rTag.mStringNum; i++) {
                hash = mix(hash, rText.getString(rTag)[i]);
            }
        }
        return hash;
    }

    u32 bucketOf(const TextRuns& rText) {
        const u64 key = static_cast< u64 >(reinterpret_cast< uintptr_t >(rText.mRuns));
        return static_cast< u32 >((key * 0x9E3779B97F4A7C15ull) >> 52) % cBuckets;
    }
}  // namespace

namespace NebulaTextReplace {
    u64 add(const void* pOwner, s32 order, const Rule& rRule) {
        Slot* const pSlot = freeSlot();
        if (pSlot == nullptr) {
            return 0;
        }
        pSlot->mOwner = pOwner;
        pSlot->mHandle = ++sLastHandle;
        pSlot->mOrder = order;
        pSlot->mRule = rRule;
        changed();
        return pSlot->mHandle;
    }

    bool remove(const void* pOwner, u64 handle) {
        for (u32 i = 0; sSlots != nullptr && i < cRulesMost; i++) {
            if (sSlots[i].mOwner == pOwner && sSlots[i].mHandle == handle) {
                sSlots[i].mOwner = nullptr;
                changed();
                return true;
            }
        }
        return false;
    }

    bool setPlayerName(const void* pOwner, s32 order, const char32_t* pText, u32 textNum) {
        Slot* pSlot = playerSlot(pOwner);
        if (textNum == 0) {
            if (pSlot != nullptr) {
                pSlot->mOwner = nullptr;
                changed();
            }
            return true;
        }
        if (pSlot == nullptr) {
            pSlot = freeSlot();
            if (pSlot == nullptr) {
                return false;
            }
            pSlot->mOwner = pOwner;
            pSlot->mHandle = ++sLastHandle;
            pSlot->mOrder = order;
        }
        pSlot->mRule.mFlags = TextReplaceMatch::Rule_PlayerName;
        pSlot->mRule.mTargetNum = 0;
        pSlot->mRule.mTextNum = textNum < TextReplaceMatch::cWordMost ? textNum : TextReplaceMatch::cWordMost;
        for (u32 i = 0; i < pSlot->mRule.mTextNum; i++) {
            pSlot->mRule.mText[i] = pText[i];
        }
        changed();
        return true;
    }

    bool hasPlayerName(const void* pOwner) {
        return playerSlot(pOwner) != nullptr;
    }

    void removeOwner(const void* pOwner) {
        bool any = false;
        for (u32 i = 0; sSlots != nullptr && i < cRulesMost; i++) {
            if (sSlots[i].mOwner == pOwner) {
                sSlots[i].mOwner = nullptr;
                any = true;
            }
        }
        if (any) {
            changed();
        }
    }

    u32 count(const void* pOwner) {
        u32 num = 0;
        for (u32 i = 0; sSlots != nullptr && i < cRulesMost; i++) {
            num += sSlots[i].mOwner == pOwner ? 1 : 0;
        }
        return num;
    }

    TextRuns shown(const TextRuns& rText) {
        if (sRuleNum == 0 || sOriginal != 0 || rText.isNone()) {
            return rText;
        }
        const u32 bucket = bucketOf(rText);
        Entry* pEntry = sBuckets[bucket];
        while (pEntry != nullptr && pEntry->mSource.mRuns != rText.mRuns) {
            pEntry = pEntry->mNext;
        }
        const u64 hash = hashOf(rText, 0xCBF29CE484222325ull);
        if (pEntry == nullptr) {
            pEntry = new (NebulaArena::kept(), 0) Entry();
            pEntry->mGeneration = sGeneration - 1;
            pEntry->mNext = sBuckets[bucket];
            sBuckets[bucket] = pEntry;
        } else if (pEntry->mHash != hash) {
            pEntry->mGeneration = sGeneration - 1;
        }
        pEntry->mSource = rText;
        pEntry->mHash = hash;
        if (pEntry->mGeneration != sGeneration) {
            pEntry->mShown = match(pEntry);
            pEntry->mGeneration = sGeneration;
        }
        return pEntry->mShown != nullptr ? pEntry->mShown->mRuns->view() : rText;
    }

    void beginScene() {
        for (u32 i = 0; sBuckets != nullptr && i < cBuckets; i++) {
            for (Entry* pEntry = sBuckets[i]; pEntry != nullptr; pEntry = pEntry->mNext) {
                for (Variant** ppVariant = &pEntry->mVariants; *ppVariant != nullptr;) {
                    Variant* const pVariant = *ppVariant;
                    if (pVariant == pEntry->mShown) {
                        ppVariant = &pVariant->mNext;
                        continue;
                    }
                    *ppVariant = pVariant->mNext;
                    delete pVariant->mRuns;
                    delete pVariant;
                }
            }
        }
    }

    Original::Original() {
        sOriginal++;
    }

    Original::~Original() {
        sOriginal--;
    }
}  // namespace NebulaTextReplace
