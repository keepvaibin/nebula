#include "Game/Boss/SkeletalFishBossFunc.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Map/NamePosHolder.hpp"
#include <cstring>

namespace {
    static const char* sNamePosName = "ガード出現ポイント";

    // One past the highest guard point id the stage's positions name (P-192: ids 0 to 15 were read, more ignored).
    s32 getGuardPosIDEnd() {
        const NamePosHolder* pHolder = MR::getNamePosHolder();
        const size_t prefix = strlen(::sNamePosName);
        s32 end = 0;
        for (s32 i = 0; pHolder != nullptr && i < pHolder->mPosNum; i++) {
            const char* pDigits = pHolder->mInfos[i].mName;
            if (strncmp(pDigits, ::sNamePosName, prefix) != 0 || pDigits[prefix] == '\0') {
                continue;
            }
            s32 id = 0;
            const char* p = pDigits + prefix;
            for (; *p >= '0' && *p <= '9' && id < 0x10000000; p++) {
                id = id * 10 + (*p - '0');
            }
            if (*p == '\0' && id + 1 > end) {
                end = id + 1;
            }
        }
        return end;
    }
};  // namespace

s32 SkeletalFishBossFunc::getNearestGuardPosID(const Vec3f& rVec) {
    f32 closest = 100000.0f;
    s32 posID = -1;

    const s32 end = ::getGuardPosIDEnd();
    for (s32 i = 0; i < end; i++) {
        Vec3f pos;

        if (!copyGuardPos(&pos, i)) {
            continue;
        }

        f32 dist = rVec.distance(pos);

        if (dist < closest) {
            closest = dist;
            posID = i;
        }
    }

    return posID;
}

bool SkeletalFishBossFunc::copyGuardPos(Vec3f* pOut, s32 idx) {
    MR::FormattedName name("%s%d", ::sNamePosName, idx);

    return MR::tryFindNamePos(name.c_str(), pOut, nullptr);
}
