#pragma once

#include "Game/Ui/UiData.hpp"
#include "Game/Ui/UiList.hpp"
#include <nebula_geometry.hpp>
#include <cstddef>
#include <cstring>
#include <NebulaGpu.h>
#include <nebula_game_api.h>
#include <nebula_math.h>

namespace Ui {
    // A pane's texture coordinates: four corners per coordinate set.
    typedef Vec2f (*TexCoordQuad)[4];
    typedef const Vec2f (*ConstTexCoordQuad)[4];



    // A material's colour register in the renderer's terms: 1.0 is the layout's 255, -4 to 4 (Material::mRegisterColors).
    struct StageColor {
        f32 r, g, b, a;
    };

    // A register value as the layout's integer: the nearest, 255 for 1.0.
    inline s32 StageColorInt(f32 value) {
        return static_cast< s32 >(value * 255.0f + (value < 0.0f ? -0.5f : 0.5f));
    }

    // A pane's alpha is kept as a float, 0 to 1 (P-218); the draw takes one 8-bit value from it, rounded, so a value
    // set as a byte comes back unchanged.
    inline f32 AlphaClamp(f32 opacity) {
        return opacity > 0.0f ? (opacity < 1.0f ? opacity : 1.0f) : 0.0f;
    }
    inline f32 AlphaOfByte(u8 value) {
        return value / 255.0f;
    }
    inline u8 AlphaByte(f32 opacity) {
        return static_cast< u8 >(opacity * 255.0f + 0.5f);
    }

    // The characters a name keeps in itself; a longer one is in a new array (NameText).
    constexpr u32 cNameInline = 24;

    // A name of any length: N characters with the terminator in itself, a longer one in a new array. It reads as a
    // const char*.
    template < u32 N >
    class NameText {
    public:
        NameText() : mText(mInline) {
            mInline[0] = '\0';
        }

        ~NameText() {
            if (mText != mInline) {
                delete[] mText;
            }
        }

        NameText(const NameText&) = delete;
        NameText& operator=(const NameText&) = delete;

        // pName may lie in this name's own text: it is copied before the old text goes.
        void set(const char* pName) {
            u32 length = 0;
            while (pName[length] != '\0') {
                length++;
            }

            char* const pOld = mText != mInline ? mText : nullptr;
            char* const pNew = length < N ? mInline : new char[length + 1];
            for (u32 i = 0; i <= length; i++) {
                pNew[i] = pName[i];
            }

            mText = pNew;
            delete[] pOld;
        }

        // `length` characters of pText, which needs no terminator (a layout's user data).
        void set(const char* pText, u32 length) {
            char* const pOld = mText != mInline ? mText : nullptr;
            char* const pNew = length < N ? mInline : new char[length + 1];
            for (u32 i = 0; i < length; i++) {
                pNew[i] = pText[i];
            }
            pNew[length] = '\0';
            mText = pNew;
            delete[] pOld;
        }

        operator const char*() const {
            return mText;
        }

    private:
        char* mText;
        char mInline[N];
    };

    namespace detail {
        template < typename T >
        inline void SetBit(T* pBits, int pos, bool val) {
            const T mask = T(~(1 << pos));
            *pBits &= mask;
            *pBits |= (val ? 1 : 0) << pos;
        }

        // Resource fields (host order, as the importer cooks layouts).
        typedef s16 ResS16;
        typedef u16 ResU16;
        typedef s32 ResS32;
        typedef u32 ResU32;

        template < typename T >
        inline const T* ConvertOffsToPtr(const void* baseAddr, unsigned int offs) {
            return reinterpret_cast< const T* >(static_cast< const u8* >(baseAddr) + offs);
        }

        template < typename T >
        inline T* ConvertOffsToPtr(void* baseAddress, unsigned int offset) {
            return reinterpret_cast< T* >(static_cast< u8* >(baseAddress) + offset);
        }

        template < typename T >
        inline bool TestBit(T bits, int pos) {
            const T mask = T(1 << pos);

            return 0 != (bits & mask);
        }

        enum {
            ANIMTARGET_MATCOLOR_MATCOLOR0_R,
            ANIMTARGET_MATCOLOR_MATCOLOR0_G,
            ANIMTARGET_MATCOLOR_MATCOLOR0_B,
            ANIMTARGET_MATCOLOR_MATCOLOR0_A,
            ANIMTARGET_MATCOLOR_TEVCOLOR0_R,
            ANIMTARGET_MATCOLOR_TEVCOLOR0_G,
            ANIMTARGET_MATCOLOR_TEVCOLOR0_B,
            ANIMTARGET_MATCOLOR_TEVCOLOR0_A,
            ANIMTARGET_MATCOLOR_TEVCOLOR1_R,
            ANIMTARGET_MATCOLOR_TEVCOLOR1_G,
            ANIMTARGET_MATCOLOR_TEVCOLOR1_B,
            ANIMTARGET_MATCOLOR_TEVCOLOR1_A,
            ANIMTARGET_MATCOLOR_TEVCOLOR2_R,
            ANIMTARGET_MATCOLOR_TEVCOLOR2_G,
            ANIMTARGET_MATCOLOR_TEVCOLOR2_B,
            ANIMTARGET_MATCOLOR_TEVCOLOR2_A,
            ANIMTARGET_MATCOLOR_TEVKONST0_R,
            ANIMTARGET_MATCOLOR_TEVKONST0_G,
            ANIMTARGET_MATCOLOR_TEVKONST0_B,
            ANIMTARGET_MATCOLOR_TEVKONST0_A,
            ANIMTARGET_MATCOLOR_TEVKONST1_R,
            ANIMTARGET_MATCOLOR_TEVKONST1_G,
            ANIMTARGET_MATCOLOR_TEVKONST1_B,
            ANIMTARGET_MATCOLOR_TEVKONST1_A,
            ANIMTARGET_MATCOLOR_TEVKONST2_R,
            ANIMTARGET_MATCOLOR_TEVKONST2_G,
            ANIMTARGET_MATCOLOR_TEVKONST2_B,
            ANIMTARGET_MATCOLOR_TEVKONST2_A,
            ANIMTARGET_MATCOLOR_TEVKONST3_R,
            ANIMTARGET_MATCOLOR_TEVKONST3_G,
            ANIMTARGET_MATCOLOR_TEVKONST3_B,
            ANIMTARGET_MATCOLOR_TEVKONST3_A,

        };
    };  // namespace detail

    struct Size {
        Size() : width(0.0f), height(0.0f) {
        }

        Size(f32 aWidth, f32 aHeight) : width(aWidth), height(aHeight) {
        }

        f32 width;
        f32 height;
    };

    inline bool operator==(const Size& a, const Size& b) {
        return a.width == b.width && a.height == b.height;
    }

    struct InflationLRTB {
        f32 l;
        f32 r;
        f32 t;
        f32 b;
    };

    struct WindowFrameSize {
        f32 l;
        f32 r;
        f32 t;
        f32 b;
    };

    struct ChanCtrl {
        ChanCtrl() : reserve1(0), reserve2(0) {
            Set(MODEL_FILE_SOURCE_VERTEX, MODEL_FILE_SOURCE_VERTEX);
        }

        ChanCtrl(u8 colSrc, u8 alpSrc) : reserve1(0), reserve2(0) {
            Set(colSrc, alpSrc);
        }

        void Set(u8 colSrc, u8 alpSrc) {
            matSrcCol = colSrc;
            matSrcAlp = alpSrc;
        }

        u8 GetColorSrc() const {
            return u8(matSrcCol);
        }

        u8 GetAlphaSrc() const {
            return u8(matSrcAlp);
        }

        u8 matSrcCol;
        u8 matSrcAlp;
        u8 reserve1;
        u8 reserve2;
    };

    struct TexSRT {
        Vec2f translate;
        f32 rotate;
        Vec2f scale;
    };

    // A texture coordinate generator as the draw uses it (UiGeneratorData): a 2x4 matrix generator or not, and its
    // matrix's slot among the material's texture matrices (cUiNoMatrix the identity). A new one is a 2x4 generator with
    // the identity.
    struct TexCoordGen {
        bool matrix2x4 = true;
        u8 slot = cUiNoMatrix;
    };

    // The alpha test's two compares (NEBULA_COMPARE_*), how they combine, and their references.
    struct AlphaCompare {
        u8 comp0 = NEBULA_COMPARE_ALWAYS;
        u8 comp1 = NEBULA_COMPARE_ALWAYS;
        u8 op = 0;
        u8 ref0 = 0;
        u8 ref1 = 0;
    };

    // The blend as the draw sets it: op, source and destination factors (NEBULA_BLEND_*, NEBULA_FACTOR_*). A new one is
    // source alpha over the destination.
    struct BlendMode {
        u8 op = NEBULA_BLEND_ADD;
        u8 src = NEBULA_FACTOR_SRC_ALPHA;
        u8 dst = NEBULA_FACTOR_INV_SRC_ALPHA;
    };

    class AnimTransform;

    class AnimationLink {
    public:
        AnimationLink() : mbDisable(false) {
            Reset();
        }

        void Reset() {
            Set(nullptr, 0);
        }

        void Set(AnimTransform* pTrans, u32 idx) {
            mAnimTrans = pTrans;
            mIdx = idx;
        }

        bool IsEnable() const {
            return !mbDisable;
        }

        void SetEnable(bool enable) {
            mbDisable = !enable;
        }

        u32 GetIndex() const {
            return mIdx;
        }
        AnimTransform* GetAnimTransform() const {
            return mAnimTrans;
        }

        UiLink< AnimationLink > mLink;
        AnimTransform* mAnimTrans;
        u32 mIdx;
        bool mbDisable;
    };

    typedef UiList< AnimationLink > AnimationList;
}  // namespace Ui
