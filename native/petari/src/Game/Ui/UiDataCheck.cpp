#include "Game/Ui/UiDataCheck.hpp"

#include <nebula_format.h>
#include <stdarg.h>
#include <string.h>

namespace {
    bool Refuse(UiProblem& rProblem, const char* pFormat, ...) {
        va_list args;
        va_start(args, pFormat);
        nebula_vsnprintf(rProblem.mText, sizeof(rProblem.mText), pFormat, args);
        va_end(args);
        return false;
    }

    // A cooked file's bytes: each table its readers follow lies inside them, aligned for its records.
    struct FileBytes {
        const u8* pFile;
        u32 size;

        // `count` records of `each` bytes at `offset` (any offset when there are none), aligned to `align`.
        bool Fits(u32 offset, u64 count, u32 each, u32 align) const {
            return count == 0 || (offset != 0 && offset % align == 0 && static_cast< u64 >(offset) + count * each <= size);
        }

        template < typename T >
        const T* At(u32 offset) const {
            return reinterpret_cast< const T* >(pFile + offset);
        }
    };

    // The string pool: every name an offset into it, the pool ending in a terminator so each name ends inside it.
    bool CheckPool(const FileBytes& rFile, u32 offset, u32 bytes, UiProblem& rProblem) {
        if (bytes == 0 || rFile.pFile[offset + bytes - 1] != '\0') {
            return Refuse(rProblem, "the strings (%u bytes) do not end in a terminator", bytes);
        }
        return true;
    }

    // A name table: a power of two of slots, at least one empty so a search ends, each entry 0 or a list index plus one.
    bool CheckTable(const FileBytes& rFile, const char* pWhat, u32 offset, u32 slots, u32 count, UiProblem& rProblem) {
        if (slots == 0 && count == 0) {
            return true;
        }
        if ((slots & (slots - 1)) != 0 || slots <= count) {
            return Refuse(rProblem, "the %s table: %u slots for %u names", pWhat, slots, count);
        }
        const u32* const pSlots = rFile.At< u32 >(offset);
        for (u32 i = 0; i < slots; ++i) {
            if (pSlots[i] > count) {
                return Refuse(rProblem, "the %s table: slot %u names %u of %u", pWhat, i, pSlots[i], count);
            }
        }
        return true;
    }

    bool CheckPicture(const FileBytes& rFile, const UiLayoutHeader& rHead, u32 offset, u32 pane, UiProblem& rProblem) {
        if (!rFile.Fits(offset, 1, sizeof(UiPictureData), 4)) {
            return Refuse(rProblem, "pane %u: its picture at %u past the file", pane, offset);
        }
        const UiPictureData& rPicture = *rFile.At< UiPictureData >(offset);
        if (rPicture.mMaterial >= rHead.mMaterialCount) {
            return Refuse(rProblem, "pane %u: material %u of %u", pane, rPicture.mMaterial, rHead.mMaterialCount);
        }
        if (!rFile.Fits(rPicture.mCoords.mOffset, rPicture.mCoords.mCount, 4 * 2 * sizeof(f32), 4)) {
            return Refuse(rProblem, "pane %u: %u coordinate sets past the file", pane, rPicture.mCoords.mCount);
        }
        return true;
    }

    bool CheckPane(const FileBytes& rFile, const UiLayoutHeader& rHead, u32 i, UiProblem& rProblem) {
        const u32 n = rHead.mPaneCount;
        const UiPaneData& rPane = rFile.At< UiPaneData >(rHead.mPanes)[i];
        const auto link = [n](u32 to) { return to == cUiNone || to < n; };
        if (i == 0 ? rPane.mParent != cUiNone : rPane.mParent >= i) {
            return Refuse(rProblem, "pane %u: its parent %u (a parent comes before its pane; only the first is a root)", i, rPane.mParent);
        }
        if (!link(rPane.mFirstChild) || !link(rPane.mNextSibling) || !link(rPane.mNextSameName) || rPane.mSubtreeEnd <= i ||
            rPane.mSubtreeEnd > n) {
            return Refuse(rProblem, "pane %u: a link past the %u panes", i, n);
        }
        if (rPane.mName >= rHead.mStringBytes) {
            return Refuse(rProblem, "pane %u: its name at %u past the strings", i, rPane.mName);
        }
        if (!rFile.Fits(rPane.mUserData.mOffset, rPane.mUserData.mCount, 1, 1)) {
            return Refuse(rProblem, "pane %u: %u bytes of user data past the file", i, rPane.mUserData.mCount);
        }
        switch (rPane.mKind) {
        case UiPaneKind_Pane:
        case UiPaneKind_Bounding:
            return true;
        case UiPaneKind_Picture:
            return CheckPicture(rFile, rHead, rPane.mPayload, i, rProblem);
        case UiPaneKind_TextBox: {
            if (!rFile.Fits(rPane.mPayload, 1, sizeof(UiTextBoxData), 4)) {
                return Refuse(rProblem, "pane %u: its text box past the file", i);
            }
            const UiTextBoxData& rText = *rFile.At< UiTextBoxData >(rPane.mPayload);
            if (rText.mMaterial >= rHead.mMaterialCount || rText.mFont >= rHead.mFontCount) {
                return Refuse(rProblem, "pane %u: material %u of %u, font %u of %u", i, rText.mMaterial, rHead.mMaterialCount, rText.mFont,
                              rHead.mFontCount);
            }
            if (!rFile.Fits(rText.mText, rText.mTextBytes, 1, 2) || rText.mTextBytes % 2 != 0) {
                return Refuse(rProblem, "pane %u: %u bytes of text past the file", i, rText.mTextBytes);
            }
            return true;
        }
        case UiPaneKind_Window: {
            if (!rFile.Fits(rPane.mPayload, 1, sizeof(UiWindowData), 4)) {
                return Refuse(rProblem, "pane %u: its window past the file", i);
            }
            const UiWindowData& rWindow = *rFile.At< UiWindowData >(rPane.mPayload);
            if (!CheckPicture(rFile, rHead, rWindow.mContent, i, rProblem)) {
                return false;
            }
            // A window's frames: one, two, four or eight (Window::GetFrameSize).
            if (rWindow.mFrames.mCount > 8 || !rFile.Fits(rWindow.mFrames.mOffset, rWindow.mFrames.mCount, sizeof(UiWindowFrameData), 4)) {
                return Refuse(rProblem, "pane %u: %u window frames", i, rWindow.mFrames.mCount);
            }
            const UiWindowFrameData* const pFrames = rFile.At< UiWindowFrameData >(rWindow.mFrames.mOffset);
            for (u32 f = 0; f < rWindow.mFrames.mCount; ++f) {
                if (pFrames[f].mMaterial >= rHead.mMaterialCount) {
                    return Refuse(rProblem, "pane %u: frame %u's material %u of %u", i, f, pFrames[f].mMaterial, rHead.mMaterialCount);
                }
            }
            return true;
        }
        default:
            return Refuse(rProblem, "pane %u: kind %u", i, static_cast< u32 >(rPane.mKind));
        }
    }

    bool CheckMaterial(const FileBytes& rFile, const UiLayoutHeader& rHead, u32 i, UiProblem& rProblem) {
        const UiMaterialData& rMaterial = rFile.At< UiMaterialData >(rHead.mMaterials)[i];
        if (rMaterial.mName >= rHead.mStringBytes || (rMaterial.mNextSameName != cUiNone && rMaterial.mNextSameName >= rHead.mMaterialCount)) {
            return Refuse(rProblem, "material %u: its name or next of the same name past its list", i);
        }
        struct List {
            const char* pWhat;
            const UiDataList& rList;
            u32 each;
            u32 align;
        };
        const List lists[] = {
            {"maps", rMaterial.mMaps, sizeof(UiMapData), 4},
            {"texture matrices", rMaterial.mSrts, sizeof(UiSrtData), 4},
            {"coordinate generators", rMaterial.mGenerators, sizeof(UiGeneratorData), 4},
            {"indirect matrices", rMaterial.mIndirectSrts, sizeof(UiSrtData), 4},
            {"coordinate maps", rMaterial.mCoordMap, 1, 1},
        };
        for (const List& rList : lists) {
            if (!rFile.Fits(rList.rList.mOffset, rList.rList.mCount, rList.each, rList.align)) {
                return Refuse(rProblem, "material %u: %u %s past the file", i, rList.rList.mCount, rList.pWhat);
            }
        }
        const UiMapData* const pMaps = rFile.At< UiMapData >(rMaterial.mMaps.mOffset);
        for (u32 m = 0; m < rMaterial.mMaps.mCount; ++m) {
            if (pMaps[m].mTexture >= rHead.mTextureCount) {
                return Refuse(rProblem, "material %u: map %u's texture %u of %u", i, m, pMaps[m].mTexture, rHead.mTextureCount);
            }
        }
        for (u32 f = 0; f < 4; ++f) {
            const UiFormData& rForm = rMaterial.mForms[f];
            if (!rFile.Fits(rForm.mRows.mOffset, rForm.mRows.mCount, 4, 4) || rForm.mVertexRows > rForm.mRows.mCount ||
                !rFile.Fits(rForm.mTextures.mOffset, rForm.mTextures.mCount, 1, 1) ||
                !rFile.Fits(rForm.mInputs.mOffset, rForm.mInputs.mCount, 1, 1)) {
                return Refuse(rProblem, "material %u: form %u's lists past the file", i, f);
            }
        }
        return true;
    }

    bool CheckNames(const FileBytes& rFile, const UiLayoutHeader& rHead, const char* pWhat, u32 offset, u32 count, UiProblem& rProblem) {
        const u32* const pNames = rFile.At< u32 >(offset);
        for (u32 i = 0; i < count; ++i) {
            if (pNames[i] >= rHead.mStringBytes) {
                return Refuse(rProblem, "%s %u: its name at %u past the strings", pWhat, i, pNames[i]);
            }
        }
        return true;
    }
}  // namespace

bool uiCheckLayout(const void* pData, u32 bytes, UiProblem& rProblem) {
    const FileBytes file = {static_cast< const u8* >(pData), bytes};
    if (pData == nullptr || bytes < sizeof(UiLayoutHeader)) {
        return Refuse(rProblem, "%u bytes: shorter than a layout's header", bytes);
    }
    const UiLayoutHeader& rHead = *file.At< UiLayoutHeader >(0);
    if (rHead.mMagic != cUiLayoutMagic || rHead.mVersion != cUiDataVersion) {
        return Refuse(rProblem, "not a layout of version %u (version %u)", static_cast< u32 >(cUiDataVersion), rHead.mVersion);
    }
    struct Table {
        const char* pWhat;
        u32 offset;
        u32 count;
        u32 each;
        u32 align;
    };
    const Table tables[] = {
        {"panes", rHead.mPanes, rHead.mPaneCount, sizeof(UiPaneData), 4},
        {"materials", rHead.mMaterials, rHead.mMaterialCount, sizeof(UiMaterialData), 8},
        {"texture names", rHead.mTextures, rHead.mTextureCount, 4, 4},
        {"font names", rHead.mFonts, rHead.mFontCount, 4, 4},
        {"groups", rHead.mGroups, rHead.mGroupCount, sizeof(UiGroupData), 4},
        {"string bytes", rHead.mStrings, rHead.mStringBytes, 1, 1},
        {"pane slots", rHead.mPaneTable, rHead.mPaneSlots, 4, 4},
        {"material slots", rHead.mMaterialTable, rHead.mMaterialSlots, 4, 4},
        {"group slots", rHead.mGroupTable, rHead.mGroupSlots, 4, 4},
    };
    for (const Table& rTable : tables) {
        if (!file.Fits(rTable.offset, rTable.count, rTable.each, rTable.align)) {
            return Refuse(rProblem, "%u %s at %u past the file's %u bytes", rTable.count, rTable.pWhat, rTable.offset, bytes);
        }
    }
    if (rHead.mPaneCount == 0) {
        return Refuse(rProblem, "a layout without a pane");
    }
    if (!CheckPool(file, rHead.mStrings, rHead.mStringBytes, rProblem) ||
        !CheckTable(file, "pane", rHead.mPaneTable, rHead.mPaneSlots, rHead.mPaneCount, rProblem) ||
        !CheckTable(file, "material", rHead.mMaterialTable, rHead.mMaterialSlots, rHead.mMaterialCount, rProblem) ||
        !CheckTable(file, "group", rHead.mGroupTable, rHead.mGroupSlots, rHead.mGroupCount, rProblem) ||
        !CheckNames(file, rHead, "texture", rHead.mTextures, rHead.mTextureCount, rProblem) ||
        !CheckNames(file, rHead, "font", rHead.mFonts, rHead.mFontCount, rProblem)) {
        return false;
    }
    for (u32 i = 0; i < rHead.mPaneCount; ++i) {
        if (!CheckPane(file, rHead, i, rProblem)) {
            return false;
        }
    }
    for (u32 i = 0; i < rHead.mMaterialCount; ++i) {
        if (!CheckMaterial(file, rHead, i, rProblem)) {
            return false;
        }
    }
    const UiGroupData* const pGroups = file.At< UiGroupData >(rHead.mGroups);
    for (u32 g = 0; g < rHead.mGroupCount; ++g) {
        if (pGroups[g].mName >= rHead.mStringBytes || !file.Fits(pGroups[g].mPanes, pGroups[g].mPaneCount, 4, 4)) {
            return Refuse(rProblem, "group %u: its name or %u panes past the file", g, pGroups[g].mPaneCount);
        }
        const u32* const pMembers = file.At< u32 >(pGroups[g].mPanes);
        for (u32 m = 0; m < pGroups[g].mPaneCount; ++m) {
            if (pMembers[m] >= rHead.mPaneCount) {
                return Refuse(rProblem, "group %u: pane %u of %u", g, pMembers[m], rHead.mPaneCount);
            }
        }
    }
    return true;
}

bool uiCheckAnimation(const void* pData, u32 bytes, UiProblem& rProblem) {
    const FileBytes file = {static_cast< const u8* >(pData), bytes};
    if (pData == nullptr || bytes < sizeof(UiAnimationHeader)) {
        return Refuse(rProblem, "%u bytes: shorter than a layout animation's header", bytes);
    }
    const UiAnimationHeader& rHead = *file.At< UiAnimationHeader >(0);
    if (rHead.mMagic != cUiAnimationMagic || rHead.mVersion != cUiDataVersion) {
        return Refuse(rProblem, "not a layout animation of version %u (version %u)", static_cast< u32 >(cUiDataVersion), rHead.mVersion);
    }
    if (!file.Fits(rHead.mFiles, rHead.mFileCount, 4, 4) || !file.Fits(rHead.mContents, rHead.mContentCount, sizeof(UiAnimContentData), 4) ||
        !file.Fits(rHead.mStrings, rHead.mStringBytes, 1, 1)) {
        return Refuse(rProblem, "%u images, %u contents or %u string bytes past the file's %u bytes", rHead.mFileCount, rHead.mContentCount,
                      rHead.mStringBytes, bytes);
    }
    if ((rHead.mFileCount > 0 || rHead.mContentCount > 0) && !CheckPool(file, rHead.mStrings, rHead.mStringBytes, rProblem)) {
        return false;
    }
    const u32* const pFiles = file.At< u32 >(rHead.mFiles);
    for (u32 i = 0; i < rHead.mFileCount; ++i) {
        if (pFiles[i] >= rHead.mStringBytes) {
            return Refuse(rProblem, "image %u: its name past the strings", i);
        }
    }
    const UiAnimContentData* const pContents = file.At< UiAnimContentData >(rHead.mContents);
    for (u32 c = 0; c < rHead.mContentCount; ++c) {
        const UiAnimContentData& rContent = pContents[c];
        if (rContent.mName >= rHead.mStringBytes || !file.Fits(rContent.mInfos, rContent.mInfoCount, sizeof(UiAnimInfoData), 4)) {
            return Refuse(rProblem, "content %u: its name or %u animations past the file", c, rContent.mInfoCount);
        }
        const UiAnimInfoData* const pInfos = file.At< UiAnimInfoData >(rContent.mInfos);
        for (u32 a = 0; a < rContent.mInfoCount; ++a) {
            const UiAnimInfoData& rInfo = pInfos[a];
            if (!file.Fits(rInfo.mTargets, rInfo.mTargetCount, sizeof(UiAnimTargetData), 4)) {
                return Refuse(rProblem, "content %u: animation %u's %u targets past the file", c, a, rInfo.mTargetCount);
            }
            const bool pattern = rInfo.mKind == UiAnimKind_TexturePattern;
            const UiAnimTargetData* const pTargets = file.At< UiAnimTargetData >(rInfo.mTargets);
            for (u32 t = 0; t < rInfo.mTargetCount; ++t) {
                const UiAnimTargetData& rTarget = pTargets[t];
                const u32 each = rTarget.mStep != 0 ? sizeof(UiStepKey) : sizeof(UiHermiteKey);
                if (rTarget.mKeyCount == 0 || rTarget.mStep > 1 || (pattern && rTarget.mStep == 0) ||
                    !file.Fits(rTarget.mKeys, rTarget.mKeyCount, each, 4)) {
                    return Refuse(rProblem, "content %u: animation %u target %u: %u keys", c, a, t, rTarget.mKeyCount);
                }
                // A texture-pattern key: one of the animation's images.
                const UiStepKey* const pKeys = file.At< UiStepKey >(rTarget.mKeys);
                for (u32 k = 0; pattern && k < rTarget.mKeyCount; ++k) {
                    if (pKeys[k].mValue >= rHead.mFileCount) {
                        return Refuse(rProblem, "content %u: a texture-pattern key names image %u of %u", c, pKeys[k].mValue, rHead.mFileCount);
                    }
                }
            }
        }
    }
    return true;
}

bool uiCheckTextureFile(const void* pData, u32 bytes, UiProblem& rProblem) {
    const FileBytes file = {static_cast< const u8* >(pData), bytes};
    if (pData == nullptr || bytes < sizeof(UiTextureFileHeader)) {
        return Refuse(rProblem, "%u bytes: shorter than a layout texture file's header", bytes);
    }
    const UiTextureFileHeader& rHead = *file.At< UiTextureFileHeader >(0);
    if (rHead.mMagic != cUiTextureFileMagic || rHead.mVersion != cUiTextureFileVersion) {
        return Refuse(rProblem, "not a layout texture file of version %u", static_cast< u32 >(cUiTextureFileVersion));
    }
    if (rHead.mCount == 0 || !file.Fits(sizeof(UiTextureFileHeader), rHead.mCount, sizeof(NebulaTextureInfo), 4)) {
        return Refuse(rProblem, "%u images past the file's %u bytes", rHead.mCount, bytes);
    }
    for (u32 i = 0; i < rHead.mCount; ++i) {
        const u32 at = sizeof(UiTextureFileHeader) + i * sizeof(NebulaTextureInfo);
        const NebulaTextureInfo& rInfo = *file.At< NebulaTextureInfo >(at);
        if (rInfo.magic != NEBULA_TEXTURE_INFO_MAGIC || rInfo.version != NEBULA_TEXTURE_INFO_VERSION || rInfo.width == 0 || rInfo.height == 0) {
            return Refuse(rProblem, "image %u: not a texture info", i);
        }
        const u64 record = static_cast< u64 >(at) + rInfo.image_at;
        if (record > 0xFFFFFFFFu || !file.Fits(static_cast< u32 >(record), 1, sizeof(NebulaTexture), 8)) {
            return Refuse(rProblem, "image %u: its record past the file", i);
        }
        const NebulaTexture& rRecord = *file.At< NebulaTexture >(static_cast< u32 >(record));
        if (memcmp(rRecord.magic, NEBULA_TEXTURE_MAGIC, 8) != 0 || rRecord.size < sizeof(NebulaTexture) || record + rRecord.size > bytes) {
            return Refuse(rProblem, "image %u: its record is not whole", i);
        }
    }
    return true;
}
