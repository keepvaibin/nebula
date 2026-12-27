#include "Game/System/LumaAchievements.hpp"

#include "Game/System/LumaGrowTable.hpp"
#include "Game/System/LumaSaveSession.hpp"
#include "Game/System/NebulaAchievements.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/Util/StringUtil.hpp"
#include <luma_achievements.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <nebula_game_api.h>
#include <nebula_module.h>
#include <string.h>

namespace luma {
    namespace achievements {
        namespace {
            const LumaServiceKernel* sKernel = nullptr;
            // The mods that hold the game's achievements; a slot is null once given back.
            struct Holder {
                const LumaMod* mMod;
            };
            GrowTable<Holder> sHolders;
            u32 sHolderSlots = 0;
            u32 sHolding = 0;

            // One achievement made here, given to the mod through copy_out.
            LumaAchievement sGiven;

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg) {
                const char* args[1] = {pArg};
                sKernel->report(pMod, pWhere, code, args, pArg != nullptr ? 1u : 0u);
            }

            s32 argument(const LumaMod* pMod, const char* pWhere, const char* pArg) {
                report(pMod, pWhere, 101u, pArg);
                return LUMA_E_ARGUMENT;
            }

            s32 enter(const LumaMod* pMod, const char* pWhere) {
                if (pMod == nullptr || sKernel->mod_id(pMod) == nullptr) {
                    sKernel->unknown_mod(pWhere);
                    return LUMA_E_ARGUMENT;
                }
                if (sKernel->mod_live(pMod) == 0) {
                    return LUMA_E_CANCELLED;
                }
                if (sKernel->game_thread() == 0) {
                    report(pMod, pWhere, 100u, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            // The mod's text through the kernel into pOut (cap bytes with the 0). False: null, unreadable, longer, or
            // a control character in it.
            bool takeText(const LumaMod* pMod, const char* pGiven, char* pOut, u32 cap) {
                uint64_t length = 0;
                if (pGiven == nullptr || sKernel->copy_text(pMod, pGiven, pOut, cap, &length) != LUMA_OK) {
                    return false;
                }
                for (uint64_t i = 0; i < length; i++) {
                    if (static_cast< u8 >(pOut[i]) < 0x20) {
                        return false;
                    }
                }
                return true;
            }

            bool isOwnId(const char* pId) {
                const size_t length = strlen(pId);
                if (length == 0 || length > LUMA_ACHIEVEMENT_ID_MOST) {
                    return false;
                }
                for (size_t i = 0; i < length; i++) {
                    const char c = pId[i];
                    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
                        return false;
                    }
                }
                return true;
            }

            // A mod's achievement with this key is listed.
            bool isListed(const char* pKey) {
                for (s32 i = NebulaAchievements::getNum() - NebulaAchievements::getModNum(); i < NebulaAchievements::getNum(); i++) {
                    const char* const pId = NebulaAchievements::getId(i);
                    if (pId != nullptr && strcmp(pId, pKey) == 0) {
                        return true;
                    }
                }
                return false;
            }

            // The id a mod gave, resolved: the key of one it named (its own first), else the game's id. False: none.
            bool resolve(const LumaMod* pMod, const char* pId, char (&rKey)[160], bool* pVanilla) {
                *pVanilla = false;
                if (strncmp(pId, "mod:", 4) == 0) {
                    nebula_snprintf(rKey, sizeof(rKey), "%s", pId);
                    return isListed(rKey);
                }
                if (isOwnId(pId)) {
                    nebula_snprintf(rKey, sizeof(rKey), "mod:%s/%s", sKernel->mod_id(pMod), pId);
                    if (isListed(rKey)) {
                        return true;
                    }
                }
                if (!NebulaAchievements::isVanillaId(pId)) {
                    return false;
                }
                nebula_snprintf(rKey, sizeof(rKey), "%s", pId);
                *pVanilla = true;
                return true;
            }

            // The call's id resolved into rKey. LUMA_OK, or the status.
            s32 named(const LumaMod* pMod, const char* pWhere, const char* pGiven, char (&rKey)[160], bool* pVanilla) {
                char id[160];
                if (!takeText(pMod, pGiven, id, sizeof(id)) || id[0] == '\0') {
                    return argument(pMod, pWhere, "id");
                }
                return resolve(pMod, id, rKey, pVanilla) ? LUMA_OK : LUMA_E_NOT_FOUND;
            }

            int32_t svcAdd(const LumaMod* pMod, const char* pIdGiven, const char* pNameGiven, const char* pDescriptionGiven,
                           uint32_t hidden) {
                const char* const pWhere = "achievements.add";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char id[LUMA_ACHIEVEMENT_ID_MOST + 2];
                char name[LUMA_ACHIEVEMENT_NAME_MOST + 1];
                char description[LUMA_ACHIEVEMENT_DESCRIPTION_MOST + 1];
                if (!takeText(pMod, pIdGiven, id, sizeof(id)) || !isOwnId(id)) {
                    return argument(pMod, pWhere, "id");
                }
                if (!takeText(pMod, pNameGiven, name, sizeof(name)) || name[0] == '\0') {
                    return argument(pMod, pWhere, "name");
                }
                description[0] = '\0';
                if (pDescriptionGiven != nullptr && !takeText(pMod, pDescriptionGiven, description, sizeof(description))) {
                    return argument(pMod, pWhere, "description");
                }
                if (nebula_host()->achievement_register(nebula_host()->user, sKernel->mod_id(pMod), id, name, description,
                                                        hidden != 0 ? 1u : 0u) == 0) {
                    char most[8];
                    nebula_snprintf(most, sizeof(most), "%u", 256u);
                    report(pMod, pWhere, 104u, most);
                    return LUMA_E_LIMIT;
                }
                return LUMA_OK;
            }

            int32_t svcUnlock(const LumaMod* pMod, const char* pIdGiven, const char* pByGiven) {
                const char* const pWhere = "achievements.unlock";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char by[LUMA_ACHIEVEMENT_BY_MOST + 1];
                by[0] = '\0';
                if (pByGiven != nullptr && !takeText(pMod, pByGiven, by, sizeof(by))) {
                    return argument(pMod, pWhere, "by");
                }
                char key[160];
                bool vanilla = false;
                if (const s32 status = named(pMod, pWhere, pIdGiven, key, &vanilla); status != LUMA_OK) {
                    return status;
                }
                // Another mod's is that mod's to give.
                const char* const pModId = sKernel->mod_id(pMod);
                if (!vanilla) {
                    const size_t length = strlen(pModId);
                    if (strncmp(key + 4, pModId, length) != 0 || key[4 + length] != '/') {
                        return argument(pMod, pWhere, "id");
                    }
                }
                if (vanilla && held()) {
                    return LUMA_E_DENIED;
                }
                const bool newly = vanilla ? NebulaAchievements::unlockNow(key)
                                           : nebula_host()->achievement_mod_unlock(nebula_host()->user, key) == 1;
                if (newly) {
                    char who[160];
                    nebula_snprintf(who, sizeof(who), by[0] != '\0' ? "%s: %s" : "%s", pModId, by);
                    nebula_host()->achievement_by(nebula_host()->user, key, who);
                } else if (NebulaHost::achievementDate(key) == 0) {
                    return LUMA_E_BUSY;  // the host unlocks nothing now: a benchmark
                }
                return LUMA_OK;
            }

            int64_t svcUnlockedDate(const LumaMod* pMod, const char* pIdGiven) {
                const char* const pWhere = "achievements.unlocked_date";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char key[160];
                bool vanilla = false;
                if (const s32 status = named(pMod, pWhere, pIdGiven, key, &vanilla); status != LUMA_OK) {
                    return status;
                }
                return NebulaHost::achievementDate(key);
            }

            int64_t svcUnlocked(const LumaMod* pMod, const char* pIdGiven) {
                const int64_t date = svcUnlockedDate(pMod, pIdGiven);
                return date > 0 ? 1 : date;
            }

            int64_t svcCount(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "achievements.count"); status != LUMA_OK) {
                    return status;
                }
                return NebulaAchievements::getNum();
            }

            // UTF-16 to UTF-8 into pOut (cap bytes with the 0), cut at a whole character.
            void toUtf8(char* pOut, u32 cap, const char16_t* pText) {
                u32 length = 0;
                while (*pText != 0) {
                    u32 code = *pText++;
                    if (code >= 0xD800 && code < 0xDC00 && *pText >= 0xDC00 && *pText < 0xE000) {
                        code = 0x10000 + ((code - 0xD800) << 10) + (*pText++ - 0xDC00);
                    }
                    const u32 bytes = code < 0x80 ? 1 : code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
                    if (length + bytes >= cap) {
                        break;
                    }
                    if (bytes == 1) {
                        pOut[length++] = static_cast< char >(code);
                        continue;
                    }
                    pOut[length++] = static_cast< char >(((0xF00 >> bytes) & 0xFF) | (code >> (6 * (bytes - 1))));
                    for (s32 shift = 6 * (static_cast< s32 >(bytes) - 2); shift >= 0; shift -= 6) {
                        pOut[length++] = static_cast< char >(0x80 | ((code >> shift) & 0x3F));
                    }
                }
                pOut[length] = '\0';
            }

            int32_t svcAt(const LumaMod* pMod, uint32_t index, LumaAchievement* pOut) {
                const char* const pWhere = "achievements.at";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (pOut == nullptr || sKernel->copy_in(pMod, &size, &pOut->size, sizeof(size)) != LUMA_OK ||
                    size < sizeof(LumaAchievement)) {
                    return argument(pMod, pWhere, "out");
                }
                if (index >= static_cast< u32 >(NebulaAchievements::getNum())) {
                    return LUMA_E_NOT_FOUND;
                }
                const s32 at = static_cast< s32 >(index);
                const char* const pKey = NebulaAchievements::getId(at);
                if (pKey == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                memset(&sGiven, 0, sizeof(sGiven));
                sGiven.size = size;
                sGiven.vanilla = NebulaAchievements::isMod(at) ? 0u : 1u;
                // The mod's own are named as it named them, without "mod:<mod>/".
                const char* const pModId = sKernel->mod_id(pMod);
                const size_t length = strlen(pModId);
                const bool own = sGiven.vanilla == 0 && strncmp(pKey + 4, pModId, length) == 0 && pKey[4 + length] == '/';
                nebula_snprintf(sGiven.id, sizeof(sGiven.id), "%s", own ? pKey + 5 + length : pKey);
                MR::Text16 text;
                (void)NebulaAchievements::getName(text, pKey);
                toUtf8(sGiven.name, sizeof(sGiven.name), text.c_str());
                NebulaAchievements::getDescription(text, at);
                toUtf8(sGiven.description, sizeof(sGiven.description), text.c_str());
                sGiven.date = NebulaHost::achievementDate(pKey);
                sGiven.hidden = NebulaAchievements::isShownLocked(at) ? 0u : 1u;
                return sKernel->copy_out(pMod, pOut, &sGiven, sizeof(sGiven)) == LUMA_OK ? LUMA_OK
                                                                                         : argument(pMod, pWhere, "out");
            }

            void release(u32 slot) {
                sHolders.at(slot).mMod = nullptr;
                if (--sHolding == 0) {
                    NebulaAchievements::recheck();
                }
            }

            int32_t holdFor(const LumaMod* pMod, bool on) {
                u32 free = sHolderSlots;
                for (u32 i = 0; i < sHolderSlots; i++) {
                    if (sHolders.at(i).mMod == pMod) {
                        if (!on) {
                            release(i);
                        }
                        return LUMA_OK;
                    }
                    if (sHolders.at(i).mMod == nullptr && free == sHolderSlots) {
                        free = i;
                    }
                }
                if (!on) {
                    return LUMA_OK;
                }
                if (free == sHolderSlots) {
                    if (sHolders.reserve(sHolderSlots) == nullptr) {
                        return LUMA_E_MEMORY;
                    }
                    sHolderSlots++;
                }
                sHolders.at(free).mMod = pMod;
                sHolding++;
                return LUMA_OK;
            }

            int32_t svcHold(const LumaMod* pMod, uint32_t on) {
                if (const s32 status = enter(pMod, "achievements.hold_vanilla"); status != LUMA_OK) {
                    return status;
                }
                return holdFor(pMod, on != 0);
            }

            void achievementsRegistered(void*, const LumaServiceKernel* pKernel) {
                sKernel = pKernel;
            }

            void achievementsGone(void*, const LumaMod* pMod) {
                (void)holdFor(pMod, false);
            }

            const LumaAchievementsService cTable = {
                {sizeof(LumaAchievementsService), LUMA_ACHIEVEMENTS_MAJOR, LUMA_ACHIEVEMENTS_MINOR},
                svcAdd,
                svcUnlock,
                svcUnlocked,
                svcUnlockedDate,
                svcCount,
                svcAt,
                svcHold,
            };

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_ACHIEVEMENTS_NAME,
                &cTable.base,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                achievementsGone,
                nullptr,
                achievementsRegistered,
            };
        }  // namespace

        bool held() {
            return sHolding != 0 || luma::save::sessionOn();
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }
    }  // namespace achievements
}  // namespace luma
