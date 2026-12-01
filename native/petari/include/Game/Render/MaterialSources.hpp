#pragma once

// A material's sources (FRAME-MODEL 2.11): the values its constant rows are made from, held as floats: the stages'
// registers, the constant, material and ambient colours, the fog, each map's texture, each coordinate's matrix place and
// the coordinate matrices. A clip, a game call or added content writes a source through a setter, and a setter that
// gives a source another value marks the change: the material's stamp moves (getStamp). A coordinate matrix is marked by
// its own setters and made again by its calc, which reports whether it was (calcMatrices marks the material then).
// Readers read through const getters and mark nothing (P-173). Colours keep the console's rounding in this landing: a
// clip's or a call's value is rounded to the console's byte or 11-bit form before it is written (FRAME-MODEL 2.11,
// "Clip colours"). native/tests/material_sources_tests.cpp.

#include <NebulaGpu.h>
#include <nebula_limits.h>
#include <nebula_math.h>
#include "Game/Render/Clip.hpp"

// Values fog is drawn with.
struct FogInfo {
    u8 mType;
    f32 mStartZ;
    f32 mEndZ;
    f32 mNearZ;
    f32 mFarZ;
    NebulaColor8 mColor;
};

// A material's texture matrix: its animated part and how it is made.
struct CoordMatrixInfo {
    u8 mProjection;
    u8 mInfo;
    Vec mCenter;
    TextureTransform mSRT;
    Mtx44 mEffectMtx;
};

// The coordinate matrix mode numbers of the cooked material table.
enum CoordMatrixMode {
    CoordMatrixMode_None,
    CoordMatrixMode_EnvmapBasic,
    CoordMatrixMode_ProjmapBasic,
    CoordMatrixMode_ViewProjmapBasic,
    CoordMatrixMode_ViewProjmapBasic2,  // made as ViewProjmapBasic
    CoordMatrixMode_ProjmapBasic2,      // made as ProjmapBasic
    CoordMatrixMode_EnvmapOld,
    CoordMatrixMode_Envmap,
    CoordMatrixMode_Projmap,
    CoordMatrixMode_ViewProjmap,
    CoordMatrixMode_EnvmapOldEffectMtx,
    CoordMatrixMode_EnvmapEffectMtx,
};

// A matrix place in a material's coordinate: the identity, or matrix n at NEBULA_COORD_MATRIX0 + n * 3.
enum : u32 {
    NEBULA_COORD_IDENTITY = NEBULA_NONE32,
};

// A texture matrix: what it is made from, set through its setters, and the matrix its calc made from that.
class CoordMatrix {
public:
    CoordMatrix();

    // The matrix made again when what it is made from changed since the last calc: true when it was.
    bool calc();
    // A setter gave it another value since the last calc.
    bool isPending() const {
        return mPending;
    }

    // mInfo.mInfo: the mode in bits 0-5, the Maya SRT order in bit 7.
    u32 getMode() const {
        return mInfo.mInfo & 0x3F;
    }

    bool isMaya() const {
        return ((mInfo.mInfo >> 7) & 1) != 0;
    }

    // Every other mode with a matrix has eye space as its input.
    bool readsEye() const {
        return getMode() != CoordMatrixMode_None && !followsView();
    }

    bool followsView() const {
        const u32 mode = getMode();
        return mode == CoordMatrixMode_ProjmapBasic || mode == CoordMatrixMode_ProjmapBasic2 || mode == CoordMatrixMode_Projmap ||
               mode == CoordMatrixMode_EnvmapOldEffectMtx || mode == CoordMatrixMode_EnvmapEffectMtx;
    }

    const CoordMatrixInfo& getInfo() const {
        return mInfo;
    }
    const f32 (*getMtx() const)[4] {
        return mMtx;
    }

    void setInfo(const CoordMatrixInfo& rInfo);
    void setSRT(const TextureTransform& rSRT);
    void setCenter(const Vec& rCenter);
    // The SRT order bits of a texture clip (its coordinate mode) over bits 7 and up of mInfo.
    void setOrder(u8 order);
    // A 3x4 effect matrix; the fourth row 0, 0, 0, 1.
    void setEffectMtx(const Mtx mtx);
    void setEffectMtx44(const Mtx44 mtx);
    // Another matrix's values and its matrix as it stands, made again at the next calc; true when the values were others
    // (the same values leave this one as it is).
    bool copyFrom(const CoordMatrix& rOther);

private:
    void make();

    CoordMatrixInfo mInfo;
    Mtx mMtx;
    bool mPending;
};

// A coordinate of a material: what generates it and through which of its matrices.
struct MaterialCoord {
    u8 mType;
    u8 mSource;
    u32 mMatrix;
};

// A material's slot n: map n, coordinate n and matrix n.
struct MaterialSlot {
    u32 mTextureIndex;     // NEBULA_NONE32: no texture
    MaterialCoord mCoord;
    CoordMatrix* mMatrix;  // null: none; set once, its place kept while the slots grow
};

// A material's slots, as many as anything names; a slot past them grows them. A copy owns its slots and matrices.
class MaterialSlots {
public:
    MaterialSlots() : mSlots(nullptr), mCount(0) {}
    MaterialSlots(const MaterialSlots& rOther);
    MaterialSlots& operator=(const MaterialSlots&) = delete;
    ~MaterialSlots();

    u32 count() const {
        return mCount;
    }
    const MaterialSlot* find(u32 n) const {
        return n < mCount ? &mSlots[n] : nullptr;
    }
    MaterialSlot& at(u32 n) {
        if (n >= mCount) {
            grow(n + 1);
        }
        return mSlots[n];
    }
    void grow(u32 count);

private:
    MaterialSlot* mSlots;
    u32 mCount;
};

// A colour's floats from the console's bytes or 16-bit register, and back (exact for a value written from them).
inline void colorFromBytes(NebulaColor8 color, f32* pOut) {
    pOut[0] = color.r / 255.0f;
    pOut[1] = color.g / 255.0f;
    pOut[2] = color.b / 255.0f;
    pOut[3] = color.a / 255.0f;
}
inline void colorFromRegister(NebulaColor16 color, f32* pOut) {
    pOut[0] = color.r / 255.0f;
    pOut[1] = color.g / 255.0f;
    pOut[2] = color.b / 255.0f;
    pOut[3] = color.a / 255.0f;
}
inline s32 colorStep(f32 value, s32 low, s32 high) {
    const f32 steps = value * 255.0f;
    const s32 step = static_cast< s32 >(steps < 0.0f ? steps - 0.5f : steps + 0.5f);
    return step < low ? low : step > high ? high : step;
}
inline NebulaColor8 colorBytes(const f32* pColor) {
    NebulaColor8 out;
    out.r = static_cast< u8 >(colorStep(pColor[0], 0, 255));
    out.g = static_cast< u8 >(colorStep(pColor[1], 0, 255));
    out.b = static_cast< u8 >(colorStep(pColor[2], 0, 255));
    out.a = static_cast< u8 >(colorStep(pColor[3], 0, 255));
    return out;
}
inline NebulaColor16 colorRegister(const f32* pColor) {
    NebulaColor16 out;
    out.r = static_cast< s16 >(colorStep(pColor[0], -32768, 32767));
    out.g = static_cast< s16 >(colorStep(pColor[1], -32768, 32767));
    out.b = static_cast< s16 >(colorStep(pColor[2], -32768, 32767));
    out.a = static_cast< s16 >(colorStep(pColor[3], -32768, 32767));
    return out;
}

class MaterialSources {
public:
    enum {
        cRegisters = 4,  // registers 1 to 3 of the stages are rows; the fourth is kept for what writes it
        cConstants = 4,
        cColors = 2,
    };

    MaterialSources();

    // Colours, rgba as 0-1 floats (a register's from its signed 16 bits, of which the clips write 11: -1024/255 to 1023/255).
    const f32* getRegister(u32 n) const {
        return mRegisters[n];
    }
    void setRegister(u32 n, const f32* pRgba) {
        write(mRegisters[n], pRgba);
    }
    const f32* getConstant(u32 n) const {
        return mConstants[n];
    }
    void setConstant(u32 n, const f32* pRgba) {
        write(mConstants[n], pRgba);
    }
    const f32* getMaterialColor(u32 n) const {
        return mMaterialColors[n];
    }
    void setMaterialColor(u32 n, const f32* pRgba) {
        write(mMaterialColors[n], pRgba);
    }
    const f32* getAmbientColor(u32 n) const {
        return mAmbientColors[n];
    }
    void setAmbientColor(u32 n, const f32* pRgba) {
        write(mAmbientColors[n], pRgba);
    }

    // The fog: row 0 its start, end, near and far; row 1 its colour and its type (the colour's alpha is not held:
    // nothing draws with it).
    const f32* getFogRow(u32 row) const {
        return mFog[row];
    }
    u8 getFogType() const {
        return static_cast< u8 >(mFog[1][3]);
    }
    FogInfo getFog() const;
    void setFog(const FogInfo& rFog);

    // The slots: each map's texture, each coordinate and its matrix place, the coordinate matrices.
    u32 getSlotCount() const {
        return mSlots.count();
    }
    void growSlots(u32 count) {
        mSlots.grow(count);
    }
    u32 getTextureIndex(u32 map) const {
        const MaterialSlot* pSlot = mSlots.find(map);
        return pSlot != nullptr ? pSlot->mTextureIndex : NEBULA_NONE32;
    }
    // Moves the texture stamp too (the maps' table).
    void setTextureIndex(u32 map, u32 number);
    const MaterialCoord* findCoord(u32 coord) const {
        const MaterialSlot* pSlot = mSlots.find(coord);
        return pSlot != nullptr ? &pSlot->mCoord : nullptr;
    }
    void setCoord(u32 coord, const MaterialCoord& rCoord);
    void setCoordMatrixPlace(u32 coord, u32 matrix);
    // A matrix's setters mark the matrix; calcMatrices reports it.
    CoordMatrix* getCoordMatrix(u32 slot) const {
        const MaterialSlot* pSlot = mSlots.find(slot);
        return pSlot != nullptr ? pSlot->mMatrix : nullptr;
    }
    void setCoordMatrix(u32 slot, const CoordMatrix& rMatrix);
    // Each matrix's calc; marks the material when one was made again, and says so.
    bool calcMatrices();

    // Moves when a source takes another value.
    u32 getStamp() const {
        return mStamp;
    }
    // Moves when a map takes another texture.
    u32 getTextureStamp() const {
        return mTextureStamp;
    }

private:
    void mark() {
        mStamp++;
    }
    void write(f32* pTo, const f32* pFrom);

    f32 mRegisters[cRegisters][4];
    f32 mConstants[cConstants][4];
    f32 mMaterialColors[cColors][4];
    f32 mAmbientColors[cColors][4];
    f32 mFog[2][4];
    MaterialSlots mSlots;
    u32 mStamp;
    u32 mTextureStamp;
};
