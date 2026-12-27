#pragma once

// A face's arithmetic, without a picture: which parts an expression or a change gives a Mii (faceOf), and where each
// part's quad lies on the face texture. MiiFaceTexture.cpp draws from it; native/tests/mii_face_math_tests.cpp runs it
// over every value a Mii may have.

#include "Game/Mii/Mii.hpp"

namespace Mii {
    // The faces past the Wii's seven (Mii::Expression), made of its parts: a face is an Expression or one of these.
    enum { FaceExcited = ExpressionCount, FaceShocked, FaceHurt, FaceSleep, FaceDetermined, FaceCount };

    // Parts in place of a face's own: a type of -1 keeps it, a delta of 0 changes nothing.
    struct FaceChange {
        s8 eyeType = -1, eyebrowType = -1, mouthType = -1;
        s8 eyeRotate = 0, eyebrowY = 0, eyebrowRotate = 0, mouthScale = 0;
    };

    namespace FaceMath {
        // The layout's units: a 64-unit face, its parts' sizes and offsets in those units.
        inline constexpr f32 cScaleX = 0.88961464f;
        inline constexpr f32 cScaleY = 0.9276675f;
        inline constexpr f32 cStepY = 1.16f * cScaleY;

        // Each eye and eyebrow type's own tilt, added to the Mii's.
        inline constexpr u8 cEyeTilt[50] = {29, 28, 28, 28, 29, 28, 28, 28, 29, 28, 28, 28, 28, 29, 29, 28, 28, 28, 29, 29, 28, 29, 28, 29, 29,
                                            28, 29, 28, 28, 29, 28, 28, 28, 29, 29, 29, 28, 28, 29, 29, 29, 28, 28, 29, 29, 29, 29, 29, 28, 28};
        inline constexpr u8 cEyebrowTilt[24] = {26, 26, 27, 25, 26, 25, 26, 25, 28, 25, 26, 24, 27, 27, 26, 26, 25, 25, 26, 26, 27, 26, 25, 27};

        inline f32 unit(f32 x) {
            return x / 64.0f;
        }

        inline f32 dimension(u32 scale) {
            return 1.0f + 0.4f * static_cast< f32 >(scale);
        }

        inline f32 angle(u32 rotate) {
            return (360.0f / 32.0f) * static_cast< f32 >(rotate % 32);
        }

        // A turn held to 0..most: it stops at the end, never goes round.
        inline u32 clampedTilt(s32 value, s32 most) {
            return static_cast< u32 >(value < 0 ? 0 : value > most ? most : value);
        }

        // Where a quad hangs from its point: its middle, its right edge, its left edge.
        enum Origin { OriginCenter, OriginRight, OriginLeft };

        struct Box {
            f32 x, y, width, height, angle;
            Origin origin;
        };

        struct Boxes {
            Box mustacheR, mustacheL, mouth, eyebrowR, eyebrowL, eyeR, eyeL, mole;
        };

        // The parts' quads on a face texture of `size` units.
        inline Boxes boxes(const Character& m, u32 size) {
            const f32 eyeX = cScaleX * m.eye_x;
            const f32 eyeY = 18.451525f + cStepY * m.eye_y;
            const f32 eyeW = unit(342) * dimension(m.eye_scale);
            const f32 eyeH = unit(288) * dimension(m.eye_scale);
            const f32 eyeA = angle(m.eye_rotate + cEyeTilt[m.eye_type]);

            const f32 eyebrowX = cScaleX * m.eyebrow_x;
            const f32 eyebrowY = 16.549807f + cStepY * m.eyebrow_y;
            const f32 eyebrowW = unit(324) * dimension(m.eyebrow_scale);
            const f32 eyebrowH = unit(288) * dimension(m.eyebrow_scale);
            const f32 eyebrowA = angle(m.eyebrow_rotate + cEyebrowTilt[m.eyebrow_type]);

            const f32 mouthY = 29.25885f + cStepY * m.mouth_y;
            const f32 mouthW = unit(396) * dimension(m.mouth_scale);
            const f32 mouthH = unit(288) * dimension(m.mouth_scale);

            const f32 mustacheY = 31.763554f + cStepY * m.beard_y;
            const f32 mustacheW = unit(288) * dimension(m.beard_scale);
            const f32 mustacheH = unit(576) * dimension(m.beard_scale);

            const f32 moleX = 17.766165f + 2.0f * cScaleX * m.mole_x;
            const f32 moleY = 17.95986f + cStepY * m.mole_y;
            const f32 moleSize = dimension(m.mole_scale);

            const f32 r = unit(static_cast< f32 >(size));
            Boxes f;
            f.eyeR = {r * (32.0f - eyeX), r * eyeY, r * eyeW, r * eyeH, eyeA, OriginRight};
            f.eyeL = {r * (32.0f + eyeX), r * eyeY, r * eyeW, r * eyeH, 360.0f - eyeA, OriginLeft};
            f.eyebrowR = {r * (32.0f - eyebrowX), r * eyebrowY, r * eyebrowW, r * eyebrowH, eyebrowA, OriginRight};
            f.eyebrowL = {r * (32.0f + eyebrowX), r * eyebrowY, r * eyebrowW, r * eyebrowH, 360.0f - eyebrowA, OriginLeft};
            f.mouth = {r * 32.0f, r * mouthY, r * mouthW, r * mouthH, 0.0f, OriginCenter};
            f.mustacheR = {r * 32.0f, r * mustacheY, r * mustacheW, r * mustacheH, 0.0f, OriginRight};
            f.mustacheL = {r * 32.0f, r * mustacheY, r * mustacheW, r * mustacheH, 0.0f, OriginLeft};
            f.mole = {r * moleX, r * moleY, r * moleSize, r * moleSize, 0.0f, OriginCenter};
            return f;
        }
    }  // namespace FaceMath

    // `rMii` as the face `face` shows it, then `rChange`'s parts. Only what the face or the change names differs from
    // the Mii's own; a sum past a part's range stops at its end.
    inline Character faceOf(const Character& rMii, u32 face, const FaceChange& rChange) {
        using namespace FaceMath;
        Character m = rMii;
        // Other eyes and eyebrows keep the angle the face had: each type has a tilt of its own.
        const auto eyes = [&m](u8 type) {
            m.eye_rotate = static_cast< u8 >(clampedTilt(cEyeTilt[m.eye_type] - cEyeTilt[type] + m.eye_rotate, 7));
            m.eye_type = type;
        };
        const auto brows = [&m](u8 type) {
            m.eyebrow_rotate = static_cast< u8 >(clampedTilt(cEyebrowTilt[m.eyebrow_type] - cEyebrowTilt[type] + m.eyebrow_rotate, 11));
            m.eyebrow_type = type;
        };
        const auto tiltEyes = [&m](s32 by) { m.eye_rotate = static_cast< u8 >(clampedTilt(m.eye_rotate + by, 7)); };
        const auto tiltBrows = [&m](s32 by) { m.eyebrow_rotate = static_cast< u8 >(clampedTilt(m.eyebrow_rotate + by, 11)); };
        const auto moveBrows = [&m](s32 by) {
            const s32 y = m.eyebrow_y + by;
            m.eyebrow_y = static_cast< u8 >(y < 3 ? 3 : y > 18 ? 18 : y);
        };
        // The part numbers are those of the game's own parts (docs/modding/reference/services/mii.md).
        switch (face) {
        case ExpressionSmile:
            eyes(48);
            break;
        case ExpressionAnger:
            tiltBrows(2);
            tiltEyes(2);
            m.mouth_type = 10;
            break;
        case ExpressionSorrow:
            tiltBrows(-2);
            tiltEyes(-2);
            m.mouth_type = 12;
            break;
        case ExpressionSurprise:
            m.eyebrow_y = static_cast< u8 >(m.eyebrow_y - 2);
            eyes(49);
            break;
        case ExpressionBlink:
            eyes(26);
            break;
        case ExpressionOpenMouth:
            m.mouth_type = 24;
            break;
        case FaceExcited:
            eyes(48);
            m.mouth_type = 14;
            break;
        case FaceShocked:
            moveBrows(-3);
            eyes(49);
            m.mouth_type = 24;
            break;
        case FaceHurt:
            tiltBrows(-2);
            eyes(47);
            m.mouth_type = 16;
            break;
        case FaceSleep:
            eyes(26);
            m.mouth_type = 19;
            break;
        case FaceDetermined:
            tiltBrows(3);
            moveBrows(1);
            m.mouth_type = 15;
            break;
        default:
            break;
        }
        if (rChange.eyeType >= 0) {
            eyes(static_cast< u8 >(rChange.eyeType));
        }
        tiltEyes(rChange.eyeRotate);
        if (rChange.eyebrowType >= 0) {
            brows(static_cast< u8 >(rChange.eyebrowType));
        }
        if (rChange.eyebrowY != 0) {
            moveBrows(rChange.eyebrowY);
        }
        tiltBrows(rChange.eyebrowRotate);
        if (rChange.mouthType >= 0) {
            m.mouth_type = static_cast< u8 >(rChange.mouthType);
        }
        if (rChange.mouthScale != 0) {
            const s32 scale = m.mouth_scale + rChange.mouthScale;
            m.mouth_scale = static_cast< u8 >(scale < 0 ? 0 : scale > 8 ? 8 : scale);
        }
        return m;
    }
}  // namespace Mii
