#include "Game/Render/TypedDraw.hpp"
#include "Game/Ui/UiCommon.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Ui/TexMap.hpp"
#include "Game/Ui/UiDataCheck.hpp"
#include <NebulaGpuTypes.h>
#include <nebula_module.h>

namespace Ui {
    void TexMap::Get(SiteTexture* pTexObj) const {
        SiteTextures::init(pTexObj, mImage, mWidth, mHeight, GetWrapModeS(), GetWrapModeT());
        SiteTextures::setFilter(pTexObj, GetMinFilter(), GetMagFilter(), GetMinLOD(), GetMaxLOD(), GetLODBias(),
                                    IsEdgeLODEnable(), GetAnisotropy());
    }

    void TexMap::Set(const SiteTexture& texObj) {
        mImage = const_cast< void* >(texObj.mImage);
        SetSize(texObj.mWidth, texObj.mHeight);
        SetTexelFormat(TEXEL_I4);
        SetWrapMode(texObj.mWrapS, texObj.mWrapT);
        SetMipMap(false);
        SetFilter(texObj.mMinFilter, texObj.mMagFilter);
        SetLOD(texObj.mMinLod, texObj.mMaxLod);
        SetLODBias(texObj.mLodBias);
        SetBiasClampEnable(false);
        SetEdgeLODEnable(false);
        mBits.anisotropy = texObj.mMaxAniso;
    }

    const void* TexMap::CheckFile(const void* pFile, u32 bytes, const char* pName) {
        if (pFile == nullptr) {
            nebula_log("UiData: no layout texture %s\n", pName);
            return nullptr;
        }
        UiProblem problem;
        if (!uiCheckTextureFile(pFile, bytes, problem)) {
            nebula_log("UiData: the layout texture %s refused: %s\n", pName, problem.mText);
            return nullptr;
        }
        return pFile;
    }

    // The image's texture info names its record (the texture store's key for it) and its size; the map's sampler is
    // the material's.
    void TexMap::ReplaceImage(const void* pCheckedFile, u32 id) {
        const UiTextureFileHeader* const pHead = static_cast< const UiTextureFileHeader* >(pCheckedFile);
        if (id >= pHead->mCount) {
            return;
        }
        const NebulaTextureInfo* const pInfo = uiAt< NebulaTextureInfo >(pHead, sizeof(UiTextureFileHeader)) + id;
        mImage = const_cast< u8* >(reinterpret_cast< const u8* >(pInfo) + pInfo->image_at);
        SetSize(static_cast< u16 >(pInfo->width), static_cast< u16 >(pInfo->height));
        mBits.textureFormat = pInfo->format;
    }
}  // namespace Ui
