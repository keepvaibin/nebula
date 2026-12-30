// svc.mii 1.2's part looks (Game/Mii/MiiPartLook.hpp) and the service's ABI, which only grows at its end.
#include "Game/Mii/MiiPartLook.hpp"

#include <luma_mii.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <limits>

static_assert(LUMA_MII_MINOR == 3u);
static_assert(sizeof(LumaMiiPartLook) == 40u && offsetof(LumaMiiPartLook, visible) == 4u && offsetof(LumaMiiPartLook, tint) == 8u &&
              offsetof(LumaMiiPartLook, tint_mix) == 24u && offsetof(LumaMiiPartLook, emissive) == 28u);
static_assert(offsetof(LumaMiiService, set_part_visible) == offsetof(LumaMiiService, icon_bytes) + sizeof(void*));
static_assert(offsetof(LumaMiiService, set_part_look) == offsetof(LumaMiiService, set_part_visible) + sizeof(void*));
static_assert(offsetof(LumaMiiService, set_opacity) == offsetof(LumaMiiService, set_part_look) + sizeof(void*));
static_assert(offsetof(LumaMiiService, active_save_mii) == offsetof(LumaMiiService, set_opacity) + sizeof(void*));
static_assert(sizeof(LumaMiiService) == offsetof(LumaMiiService, active_save_mii) + sizeof(void*));
static_assert(LUMA_MII_PART_ALL == -1 && LUMA_MII_PART_BEARD == 0 && LUMA_MII_PART_GLASSES == 8 && LUMA_MII_PART_COUNT == 9);

static int sFailed = 0;

static void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        sFailed++;
    }
}

int main() {
    using Mii::PartLook;
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    expect(Mii::lookValid(PartLook()), "the default look is good");
    for (int c = 0; c < 4; c++) {
        for (const float bad : {-0.001f, 1.001f, nan, inf}) {
            PartLook look;
            look.tint[c] = bad;
            expect(!Mii::lookValid(look), "a tint or opacity outside 0 to 1 is refused");
        }
    }
    for (const float bad : {-0.001f, 1.001f, nan, inf}) {
        PartLook look;
        look.tintMix = bad;
        expect(!Mii::lookValid(look), "a tint_mix outside 0 to 1 is refused");
    }
    for (int c = 0; c < 3; c++) {
        for (const float bad : {-0.001f, nan, inf}) {
            PartLook look;
            look.emissive[c] = bad;
            expect(!Mii::lookValid(look), "a negative or endless emissive is refused");
        }
    }
    PartLook bright;
    bright.emissive[1] = 4.0f;
    expect(Mii::lookValid(bright), "an emissive past 1 is good");

    PartLook half;
    half.tint[3] = 0.5f;
    expect(Mii::partAlpha(half, 0.5f) == 0.25f, "the part's opacity times the head's");
    PartLook hidden;
    hidden.visible = false;
    expect(Mii::partShown(Mii::partAlpha(hidden, 1.0f)) == Mii::PartHidden, "a hidden part is hidden");
    expect(Mii::partShown(0.0f) == Mii::PartHidden && Mii::partShown(nan) == Mii::PartHidden, "no opacity is hidden");
    expect(Mii::partShown(1.0f) == Mii::PartSolid && Mii::partShown(0.999f) == Mii::PartSolid, "full is solid");
    expect(Mii::partShown(0.998f) == Mii::PartFaded && Mii::partShown(0.001f) == Mii::PartFaded, "between is faded");

    float rows[8];
    Mii::lookConstants(PartLook(), 1.0f, rows);
    const float none[8] = {1, 1, 1, 1, 0, 0, 0, 0};
    bool same = true;
    for (int i = 0; i < 8; i++) {
        same = same && rows[i] == none[i];
    }
    expect(same, "the default look's constants change nothing");
    Mii::lookConstants(half, 0.7f, rows);
    expect(rows[3] == 0.7f * 0.5f, "a faded part's alpha is in its constants");
    Mii::lookConstants(PartLook(), 0.9995f, rows);
    expect(rows[3] == 1.0f, "a part as good as solid draws at 1");
    std::printf(sFailed == 0 ? "PASS\n" : "%d failed\n", sFailed);
    return sFailed == 0 ? 0 : 1;
}
