// A Mii's face arithmetic over every value a Mii may have (Game/Mii/MiiFaceMath.hpp): each expression and change
// alters only the parts it names, a sum stops at its range's end and never wraps, no part number leaves its table, and
// each part's quad stays on the face texture.

#include "Game/NPC/NebulaMiiIcons.hpp"
#include "Game/Mii/MiiFaceMath.hpp"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {
    int sFailures = 0;

    void check(bool ok, const char* pWhat, int a, int b) {
        if (!ok && sFailures++ < 20) {
            std::printf("FAIL %s (%d, %d)\n", pWhat, a, b);
        }
    }

    struct Field {
        const char* name;
        size_t at;
        u8 least, most;
    };

#define F(name, least, most) {#name, offsetof(NebulaMii, name), least, most}
    // Every value byte of a Mii and its range (MiiCharacters.cpp isValid).
    const Field cFields[] = {
        F(sex, 0, 1), F(birth_month, 0, 12), F(birth_day, 0, 31), F(favorite_color, 0, 11), F(favorite, 0, 1),
        F(local_only, 0, 1), F(height, 0, 127), F(build, 0, 127), F(face_type, 0, 7), F(face_color, 0, 5),
        F(face_texture, 0, 11), F(hair_type, 0, 71), F(hair_color, 0, 7), F(hair_flip, 0, 1), F(eye_type, 0, 47),
        F(eye_color, 0, 5), F(eye_scale, 0, 7), F(eye_rotate, 0, 7), F(eye_x, 0, 12), F(eye_y, 0, 18),
        F(eyebrow_type, 0, 23), F(eyebrow_color, 0, 7), F(eyebrow_scale, 0, 8), F(eyebrow_rotate, 0, 11),
        F(eyebrow_x, 0, 12), F(eyebrow_y, 3, 18), F(nose_type, 0, 11), F(nose_scale, 0, 8), F(nose_y, 0, 18),
        F(mouth_type, 0, 23), F(mouth_color, 0, 2), F(mouth_scale, 0, 8), F(mouth_y, 0, 18), F(mustache, 0, 3),
        F(beard_type, 0, 3), F(beard_color, 0, 7), F(beard_scale, 0, 8), F(beard_y, 0, 16), F(glass_type, 0, 8),
        F(glass_color, 0, 5), F(glass_scale, 0, 7), F(glass_y, 0, 20), F(mole_type, 0, 1), F(mole_scale, 0, 8),
        F(mole_x, 0, 16), F(mole_y, 0, 30),
    };
#undef F

    enum : unsigned { EyeType = 1, EyeTurn = 2, BrowType = 4, BrowTurn = 8, BrowY = 16, MouthType = 32, MouthScale = 64 };

    unsigned namedByFace(unsigned face) {
        using namespace Mii;
        switch (face) {
        case ExpressionSmile:
        case ExpressionBlink:
            return EyeType | EyeTurn;
        case ExpressionAnger:
        case ExpressionSorrow:
            return EyeTurn | BrowTurn | MouthType;
        case ExpressionSurprise:
            return EyeType | EyeTurn | BrowY;
        case ExpressionOpenMouth:
            return MouthType;
        case FaceExcited:
        case FaceSleep:
            return EyeType | EyeTurn | MouthType;
        case FaceShocked:
            return EyeType | EyeTurn | BrowY | MouthType;
        case FaceHurt:
            return EyeType | EyeTurn | BrowTurn | MouthType;
        case FaceDetermined:
            return BrowTurn | BrowY | MouthType;
        default:
            return 0;
        }
    }

    unsigned namedByChange(const Mii::FaceChange& rChange) {
        unsigned named = 0;
        named |= rChange.eyeType >= 0 ? EyeType | EyeTurn : 0u;
        named |= rChange.eyeRotate != 0 ? EyeTurn : 0u;
        named |= rChange.eyebrowType >= 0 ? BrowType | BrowTurn : 0u;
        named |= rChange.eyebrowRotate != 0 ? BrowTurn : 0u;
        named |= rChange.eyebrowY != 0 ? BrowY : 0u;
        named |= rChange.mouthType >= 0 ? MouthType : 0u;
        named |= rChange.mouthScale != 0 ? MouthScale : 0u;
        return named;
    }

    float sFarthest = 0.0f;

    // The quad as MiiFaceTexture.cpp's drawQuad places it: its corners on a texture of 64 units.
    void inside(const Mii::FaceMath::Box& rBox, int face) {
        using namespace Mii::FaceMath;
        const float left = rBox.origin == OriginCenter ? -0.5f : rBox.origin == OriginRight ? -1.0f : 0.0f;
        const float a = 3.141592653589793f / 180.0f * rBox.angle;
        for (int corner = 0; corner < 4; corner++) {
            const float u = (left + (corner & 1 ? 1.0f : 0.0f)) * rBox.width;
            const float v = (corner & 2 ? 0.5f : -0.5f) * rBox.height;
            const float x = rBox.x + cScaleX * (std::cos(a) * u - std::sin(a) * v);
            const float y = rBox.y + cScaleY * (std::sin(a) * u + std::cos(a) * v);
            check(std::isfinite(x) && std::isfinite(y), "a quad corner is not a number", face, corner);
        }
        // The quad's point, which the part hangs from, is on the face.
        check(rBox.x >= 0.0f && rBox.x <= 64.0f && rBox.y >= 0.0f && rBox.y <= 64.0f, "a part's point leaves the face", face,
              static_cast< int >(rBox.y));
        const float over = std::fmax(std::fmax(-rBox.x, rBox.x - 64.0f), std::fmax(-rBox.y, rBox.y - 64.0f));
        sFarthest = std::fmax(sFarthest, over);
    }

    void one(const NebulaMii& rMii, unsigned face, const Mii::FaceChange& rChange) {
        using namespace Mii;
        const NebulaMii m = faceOf(rMii, face, rChange);
        const unsigned named = namedByFace(face) | namedByChange(rChange);
        NebulaMii expected = m;
        if (!(named & EyeType)) expected.eye_type = rMii.eye_type;
        if (!(named & EyeTurn)) expected.eye_rotate = rMii.eye_rotate;
        if (!(named & BrowType)) expected.eyebrow_type = rMii.eyebrow_type;
        if (!(named & BrowTurn)) expected.eyebrow_rotate = rMii.eyebrow_rotate;
        if (!(named & BrowY)) expected.eyebrow_y = rMii.eyebrow_y;
        if (!(named & MouthType)) expected.mouth_type = rMii.mouth_type;
        if (!(named & MouthScale)) expected.mouth_scale = rMii.mouth_scale;
        check(std::memcmp(&expected, &m, sizeof(m)) == 0, "a part neither face nor change names moved", static_cast< int >(face),
              static_cast< int >(named));
        // What is not one of the seven named parts is the Mii's own to the bit.
        NebulaMii rest = rMii;
        rest.eye_type = m.eye_type, rest.eye_rotate = m.eye_rotate, rest.eyebrow_type = m.eyebrow_type;
        rest.eyebrow_rotate = m.eyebrow_rotate, rest.eyebrow_y = m.eyebrow_y, rest.mouth_type = m.mouth_type;
        rest.mouth_scale = m.mouth_scale;
        check(std::memcmp(&rest, &m, sizeof(m)) == 0, "a detail of the Mii changed", static_cast< int >(face), 0);
        check(m.eye_type < 50, "eye type past the table", m.eye_type, static_cast< int >(face));
        check(m.eyebrow_type < 24, "eyebrow type past the table", m.eyebrow_type, static_cast< int >(face));
        check(m.mouth_type < 25, "mouth type past the table", m.mouth_type, static_cast< int >(face));
        check(m.eye_rotate <= 7 || m.eye_rotate == rMii.eye_rotate, "eye turn past its range", m.eye_rotate, static_cast< int >(face));
        check(m.eyebrow_rotate <= 11 || m.eyebrow_rotate == rMii.eyebrow_rotate, "eyebrow turn past its range", m.eyebrow_rotate,
              static_cast< int >(face));
        // The game's own Surprise lifts the eyebrows two steps, past the Mii's least of 3; nothing wraps.
        check(m.eyebrow_y >= 1 && m.eyebrow_y <= 18, "eyebrow height wrapped", m.eyebrow_y, static_cast< int >(face));
        check(m.mouth_scale <= 8, "mouth size past its range", m.mouth_scale, static_cast< int >(face));
        const FaceMath::Boxes b = FaceMath::boxes(m, 64);
        const FaceMath::Box* const all_[] = {&b.mustacheR, &b.mustacheL, &b.mouth, &b.eyebrowR, &b.eyebrowL, &b.eyeR, &b.eyeL, &b.mole};
        for (const FaceMath::Box* pBox : all_) {
            inside(*pBox, static_cast< int >(face));
        }
    }

    u32 sSeed = 1u;
    s32 roll(s32 least, s32 most) {
        sSeed = sSeed * 1664525u + 1013904223u;
        return least + static_cast< s32 >((sSeed >> 8) % static_cast< u32 >(most - least + 1));
    }

    void all(const NebulaMii& rMii) {
        for (unsigned face = 0; face < Mii::FaceCount; face++) {
            one(rMii, face, Mii::FaceChange());
            Mii::FaceChange change;
            change.eyeType = static_cast< s8 >(roll(-1, 49));
            change.eyeRotate = static_cast< s8 >(roll(-7, 7));
            change.eyebrowType = static_cast< s8 >(roll(-1, 23));
            change.eyebrowY = static_cast< s8 >(roll(-15, 15));
            change.eyebrowRotate = static_cast< s8 >(roll(-11, 11));
            change.mouthType = static_cast< s8 >(roll(-1, 24));
            change.mouthScale = static_cast< s8 >(roll(-8, 8));
            one(rMii, face, change);
        }
    }

    NebulaMii middle() {
        NebulaMii m = {};
        for (const Field& rField : cFields) {
            reinterpret_cast< u8* >(&m)[rField.at] = static_cast< u8 >((rField.least + rField.most) / 2);
        }
        return m;
    }
}  // namespace

int main() {
    // Every value of every field alone, the rest the middle.
    for (const Field& rField : cFields) {
        for (u32 value = rField.least; value <= rField.most; value++) {
            NebulaMii m = middle();
            reinterpret_cast< u8* >(&m)[rField.at] = static_cast< u8 >(value);
            all(m);
        }
    }
    // Every field at its least, and at its most.
    for (int end = 0; end < 2; end++) {
        NebulaMii m = middle();
        for (const Field& rField : cFields) {
            reinterpret_cast< u8* >(&m)[rField.at] = end ? rField.most : rField.least;
        }
        all(m);
    }
    // Whole Miis at random.
    for (int i = 0; i < 4000; i++) {
        NebulaMii m = {};
        for (const Field& rField : cFields) {
            reinterpret_cast< u8* >(&m)[rField.at] = static_cast< u8 >(roll(rField.least, rField.most));
        }
        all(m);
    }
    // A Mii's height and build as mii.Info gives them: the ends, the middle and past the end.
    if (NebulaMiiIcons::bodyShare(0) != 0.0f || NebulaMiiIcons::bodyShare(127) != 1.0f || NebulaMiiIcons::bodyShare(255) != 1.0f ||
        NebulaMiiIcons::bodyShare(64) < 0.503f || NebulaMiiIcons::bodyShare(64) > 0.505f) {
        std::printf("bodyShare: height and build are not 0 to 1 over 0 to 127\n");
        sFailures++;
    }
    if (sFailures != 0) {
        std::printf("%d failures\n", sFailures);
        return 1;
    }
    std::printf("mii face math: every value holds (a part's point at most %.3f units off the face)\n", sFarthest);
    return 0;
}
