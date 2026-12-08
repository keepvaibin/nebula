#pragma once

#include <NebulaGpu.h>
#include <nebula_cooked_texture.h>
#include <nebula_frame_list.h>
#include <nebula_math.h>

namespace SiteTextures {
    void resample(SiteTexture* pTexture);  // Game/Render/TypedDraw.hpp
}

// Input edge for BTI and particle files; never a model's native texture API.
struct CookedResTIMG {
    u8 format, transparency;
    u16 width, height;
    u8 wrapS, wrapT;
    u64 reserved;
    u8 mipmap, edgeLod, biasClamp, anisotropy, minFilter, magFilter;
    s8 minLod, maxLod;
    u8 levels, pad;
    s16 bias;
    s32 imageOffset;
};
static_assert(sizeof(CookedResTIMG) == 32);

struct ResTIMG {
    u8 mFormat, mTransparency;
    u32 mWidth, mHeight;
    u8 mWrapS, mWrapT;
    const u8* mImage;
    bool mMipmap;
    u8 mMaxAnisotropy, mMinType, mMagType;
    f32 mMinLod, mMaxLod, mLodBias;
    u32 mImageNum;
    s32 mImageDataOffset;

    const u8* image() const {
        return mImage != nullptr ? mImage : reinterpret_cast< const u8* >(this) +
            (mImageDataOffset != 0 ? mImageDataOffset : sizeof(ResTIMG));
    }
    static ResTIMG fromNative(const NebulaTextureInfo& rSource) {
        if (rSource.magic != NEBULA_TEXTURE_INFO_MAGIC || rSource.version != NEBULA_TEXTURE_INFO_VERSION) {
            NEBULA_PANIC("a texture metadata file the importer did not write");
        }
        ResTIMG out{};
        out.mFormat = rSource.format; out.mTransparency = rSource.transparency;
        out.mWidth = rSource.width; out.mHeight = rSource.height;
        out.mWrapS = rSource.wrap_s; out.mWrapT = rSource.wrap_t;
        out.mImage = reinterpret_cast< const u8* >(&rSource) + rSource.image_at;
        out.mMipmap = rSource.mipmap != 0; out.mMaxAnisotropy = rSource.anisotropy;
        out.mMinType = rSource.min_filter; out.mMagType = rSource.mag_filter;
        out.mMinLod = rSource.min_lod; out.mMaxLod = rSource.max_lod;
        out.mLodBias = rSource.lod_bias; out.mImageNum = rSource.levels;
        return out;
    }
    static ResTIMG fromCooked(const CookedResTIMG& rSource) {
        ResTIMG out{};
        out.mFormat = rSource.format; out.mTransparency = rSource.transparency;
        out.mWidth = rSource.width; out.mHeight = rSource.height;
        out.mWrapS = rSource.wrapS; out.mWrapT = rSource.wrapT;
        out.mImage = reinterpret_cast< const u8* >(&rSource) + (rSource.imageOffset != 0 ? rSource.imageOffset : 32);
        out.mMipmap = rSource.mipmap != 0; out.mMaxAnisotropy = 1u << (rSource.anisotropy < 2u ? rSource.anisotropy : 2u);
        out.mMinType = rSource.minFilter; out.mMagType = rSource.magFilter;
        out.mMinLod = rSource.minLod * 0.125f; out.mMaxLod = rSource.maxLod * 0.125f;
        out.mLodBias = rSource.bias * 0.01f; out.mImageNum = rSource.levels;
        return out;
    }
};

struct ModelTexture;

// A picture the game draws with: the renderer's texture for an image and how it is sampled. The image is a texture file's
// (set), one the game writes (made with a size: its own pixels, black to start) or a share of the frame the game draws into
// (a target: no pixels, its image is the key the frame passes name).
class GameTexture {
public:
    GameTexture() {}
    explicit GameTexture(const ResTIMG* pInfo) {
        set(pInfo);
    }
    // A model's texture (ModelData::getTexture), sampled as its cook decoded.
    explicit GameTexture(const ModelTexture& rTexture) {
        set(rTexture);
    }
    // An image the game writes: `layout` is how (NEBULA_TEXTURE_LINEAR_*).
    GameTexture(u32 width, u32 height, u8 layout = NEBULA_TEXTURE_LINEAR_L8);
    ~GameTexture();
    GameTexture(const GameTexture&) = delete;
    GameTexture& operator=(const GameTexture&) = delete;

    // A target `across` x `down` of the frame (sized in NebulaFrameClock's effect texels), or one of a size in pixels.
    static GameTexture* createTarget(f32 across, f32 down);
    static GameTexture* createPixelTarget(u32 width, u32 height);

    // A file's image, sampled as the file says.
    void set(const ResTIMG* pInfo);
    // A model's texture: no file record (info() is null).
    void set(const ModelTexture& rTexture);
    // Another picture's image and sampling (a frame copy put in a file texture's place): what it draws from now on.
    void set(const GameTexture& rOther) {
        mInfo = rOther.mInfo;
        mImage = rOther.mImage;
        mSite = rOther.mSite;
        mShareAcross = rOther.mShareAcross;
        mShareDown = rOther.mShareDown;
        decide();
    }
    void set(const CookedResTIMG* pSource) {
        mSourceInfo = ResTIMG::fromCooked(*pSource);
        set(&mSourceInfo);
    }
    // A cooked file's texture (its NebulaTextureInfo and the record after it), sampled as the file says.
    void set(const NebulaTextureInfo* pSource) {
        mSourceInfo = ResTIMG::fromNative(*pSource);
        set(&mSourceInfo);
    }
    // How it is sampled from now on (NEBULA_WRAP_*, NEBULA_FILTER_*).
    void setSampling(u8 wrapS, u8 wrapT, u8 minFilter, u8 magFilter) {
        mSite.mWrapS = wrapS;
        mSite.mWrapT = wrapT;
        mSite.mMinFilter = minFilter;
        mSite.mMagFilter = magFilter;
        SiteTextures::resample(&mSite);  // the frame reads mSite.mSampler, not the numbers (since R4.9)
        decide();
    }
    void setFilter(u8 minFilter, u8 magFilter) {
        mSite.mMinFilter = minFilter;
        mSite.mMagFilter = magFilter;
        SiteTextures::resample(&mSite);
        decide();
    }
    // Its image moved (a copy the game made of it).
    void setImage(u8* pImage) {
        mImage = pImage;
        mSite.mImage = pImage;
        decide();
    }
    // The renderer's texture and the sampler decided when it was set (P-155, R4.0): what a draw's table names. The id is
    // found by the image once and kept while RenderTexture's generation stays.
    const NebulaFrameTexture& frameTexture() const;
    // The frame as drawn so far into an image the game writes; `listOnly`: read by this frame's draws and the next
    // frame's before its own copy, never later (Frame::copyFrame).
    void copyFrame(bool listOnly = false);

    const SiteTexture& site() const {
        return mSite;
    }
    // The file record it was set from or made with (null for a model's texture).
    const ResTIMG* info() const {
        return mInfo;
    }
    // The image: an image the game writes is its pixels; a target's is its key.
    u8* image() const {
        return mImage;
    }
    u32 getWidth() const {
        return mSite.mWidth;
    }
    u32 getHeight() const {
        return mSite.mHeight;
    }
    // A target's share of the frame (1 for any other).
    f32 shareAcross() const {
        return mShareAcross;
    }
    f32 shareDown() const {
        return mShareDown;
    }

private:
    void makeImage(u32 width, u32 height, u8 layout);
    // The sampler of mSite in the renderer's terms, decided once; the id found again at the next frameTexture().
    void decide();

    SiteTexture mSite = {};
    const ResTIMG* mInfo = nullptr;
    u8* mImage = nullptr;
    // The record and pixels this texture made (freed with it).
    u8* mOwned = nullptr;
    f32 mShareAcross = 1.0f;
    f32 mShareDown = 1.0f;
    ResTIMG mSourceInfo = {};
    mutable NebulaFrameTexture mFrame = {};
    mutable u32 mFrameGeneration = 0xFFFFFFFFu;
};
