#include "Game/System/LumaInspect.hpp"

#include "Game/AreaObj/AreaForm.hpp"
#include "Game/AreaObj/AreaObj.hpp"
#include "Game/AreaObj/AreaObjContainer.hpp"
#include "Game/Gravity/ConeGravity.hpp"
#include "Game/Gravity/CubeGravity.hpp"
#include "Game/Gravity/DiskGravity.hpp"
#include "Game/Gravity/DiskTorusGravity.hpp"
#include "Game/Gravity/GravityInfo.hpp"
#include "Game/Gravity/ParallelGravity.hpp"
#include "Game/Gravity/PlanetGravity.hpp"
#include "Game/Gravity/PlanetGravityManager.hpp"
#include "Game/Gravity/PointGravity.hpp"
#include "Game/Gravity/SegmentGravity.hpp"
#include "Game/Gravity/WireGravity.hpp"
#include "Game/LiveActor/AllLiveActorGroup.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/HitSensorInfo.hpp"
#include "Game/LiveActor/HitSensorKeeper.hpp"
#include "Game/LiveActor/RailRider.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/LiveActor/Spine.hpp"
#include "Game/Map/CollisionCategorizedKeeper.hpp"
#include "Game/Map/CollisionCode.hpp"
#include "Game/Map/CollisionDirector.hpp"
#include "Game/Map/CollisionParts.hpp"
#include "Game/Map/HitInfo.hpp"
#include "Game/Map/KCollision.hpp"
#include "Game/Map/StageSwitch.hpp"
#include "Game/Scene/SceneFactory.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Scene/StageDataHolder.hpp"
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaServices.hpp"
#include "Game/System/LumaTypes.hpp"
#include "Game/System/SaveDataHandleSequence.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MapUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SequenceUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/Table.hpp"
#include <luma.h>
#include <luma_assets.h>
#include <luma_inspect.h>
#include <luma_service_provider.h>
#include <luma_system.h>
#include <nebula_format.h>
#include <cmath>
#include <new>

// The inspect service (luma_inspect.h). Game thread throughout. It reads what the game holds and keeps nothing of a
// scene between calls: the scene's lists are walked at each call, the answers copied into the mod's memory through the
// kernel. Two things last the session: the Grand Star count set_grand_stars set (GameDataHolder::sShownGrandStars,
// which hasGrandStar reads) and the stage name stage_reload asked for.
//
// No cost with no mod: hasGrandStar's one load.

namespace luma {
    namespace inspect {
        namespace {
            const LumaServiceKernel* sKernel = nullptr;

            // The report row of the service's block (700 to 719).
            const u32 kProgressDenied = 700u;

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1,
                        const char* pArg2) {
                const char* args[3] = {pArg0, pArg1, pArg2};
                u32 count = 0;
                while (count < 3 && args[count] != nullptr) {
                    count++;
                }
                sKernel->report(pMod, pWhere, code, args, count);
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
                    report(pMod, pWhere, 100u, nullptr, nullptr, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pName) {
                report(pMod, pWhere, 101u, pName, nullptr, nullptr);
                return LUMA_E_ARGUMENT;
            }

            s32 badSize(const LumaMod* pMod, const char* pWhere, const char* pStruct, u32 found, u32 expected) {
                char foundText[16];
                char expectedText[16];
                nebula_snprintf(foundText, sizeof(foundText), "%u", found);
                nebula_snprintf(expectedText, sizeof(expectedText), "%u", expected);
                report(pMod, pWhere, 103u, pStruct, foundText, expectedText);
                return LUMA_E_ARGUMENT;
            }

            // The size field of the mod's array of structs T at pOut (each entry that far from the last), checked
            // against 1.0's. LUMA_OK with *pSize; otherwise reported. A capacity of 0 reads nothing.
            template < typename T >
            s32 arraySize(const LumaMod* pMod, const char* pWhere, const char* pStruct, T* pOut, u32 capacity, u32* pSize) {
                *pSize = 0;
                if (pOut == nullptr && capacity != 0) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (capacity == 0) {
                    return LUMA_OK;
                }
                if (luma_struct_size(sKernel, pMod, pOut, pSize) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (*pSize < sizeof(T)) {
                    return badSize(pMod, pWhere, pStruct, *pSize, static_cast< u32 >(sizeof(T)));
                }
                return LUMA_OK;
            }

            // Entry `index` of the mod's array at the stride `size`.
            template < typename T >
            s32 entryOut(const LumaMod* pMod, void* pOut, u32 size, u32 index, const T& rValue) {
                unsigned char* const pAt = static_cast< unsigned char* >(pOut) + static_cast< size_t >(index) * size;
                return luma_struct_out(sKernel, pMod, pAt, size, rValue);
            }

            // A point the mod gave (3 floats), each finite. False: unreadable or not finite.
            bool pointIn(const LumaMod* pMod, const float* pPoint, float* pOut) {
                if (pPoint == nullptr || sKernel->copy_in(pMod, pOut, pPoint, sizeof(float) * 3u) != LUMA_OK) {
                    return false;
                }
                return std::isfinite(pOut[0]) && std::isfinite(pOut[1]) && std::isfinite(pOut[2]);
            }

            // A game scene that runs, its objects there: a stage (the Observatory too), not the title, the file
            // select or a load.
            bool inStage() {
                const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                const GameSystemSceneController* const pController = pSystem != nullptr ? pSystem->mSceneController : nullptr;
                return pController != nullptr && pController->isExistSceneObjHolder() && pController->isNerveNormal() &&
                       pController->mCurrSceneControlInfo.mScene == SceneKind_Game && MR::isExistSceneObj(SceneObj_AllLiveActorGroup) &&
                       MR::isExistSceneObj(SceneObj_StageDataHolder);
            }

            // ---- Texts ----

            // pText into pOut (size bytes with its 0), cut at a character's end.
            void copyText(char* pOut, u32 size, const char* pText) {
                u32 n = 0;
                if (pText != nullptr) {
                    while (pText[n] != 0 && n + 1 < size) {
                        n++;
                    }
                    if (pText[n] != 0) {
                        while (n > 0 && (static_cast< u8 >(pText[n]) & 0xC0u) == 0x80u) {
                            n--;
                        }
                    }
                    for (u32 i = 0; i < n; i++) {
                        pOut[i] = pText[i];
                    }
                }
                pOut[n] = 0;
            }

            // The first n bytes of pText into pOut, cut to fit.
            void copyPart(char* pOut, u32 size, const char* pText, u32 n) {
                if (n + 1 > size) {
                    n = size - 1;
                }
                for (u32 i = 0; i < n; i++) {
                    pOut[i] = pText[i];
                }
                pOut[n] = 0;
            }

            // A message's text runs as UTF-8 into pOut, cut at a character's end; its tags are left out and a line's
            // end is a space. "" for no text.
            void copyRuns(char* pOut, u32 size, const TextRuns& rText) {
                u32 at = 0;
                pOut[0] = 0;
                if (rText.isNone()) {
                    return;
                }
                for (u32 r = 0; r < rText.mRunNum; r++) {
                    const MessageRun& rRun = rText.mRuns[r];
                    if (rRun.mKind != MessageRunKind_Text) {
                        continue;
                    }
                    for (u32 i = 0; i < rRun.mCount; i++) {
                        u32 code = static_cast< u32 >(rText.mCodes[rRun.mFirst + i]);
                        if (code < 0x20u) {
                            code = 0x20u;
                        } else if (code > 0x10FFFFu || (code >= 0xD800u && code <= 0xDFFFu)) {
                            code = 0xFFFDu;
                        }
                        char bytes[4];
                        u32 n;
                        if (code < 0x80u) {
                            bytes[0] = static_cast< char >(code);
                            n = 1;
                        } else if (code < 0x800u) {
                            bytes[0] = static_cast< char >(0xC0u | (code >> 6));
                            bytes[1] = static_cast< char >(0x80u | (code & 0x3Fu));
                            n = 2;
                        } else if (code < 0x10000u) {
                            bytes[0] = static_cast< char >(0xE0u | (code >> 12));
                            bytes[1] = static_cast< char >(0x80u | ((code >> 6) & 0x3Fu));
                            bytes[2] = static_cast< char >(0x80u | (code & 0x3Fu));
                            n = 3;
                        } else {
                            bytes[0] = static_cast< char >(0xF0u | (code >> 18));
                            bytes[1] = static_cast< char >(0x80u | ((code >> 12) & 0x3Fu));
                            bytes[2] = static_cast< char >(0x80u | ((code >> 6) & 0x3Fu));
                            bytes[3] = static_cast< char >(0x80u | (code & 0x3Fu));
                            n = 4;
                        }
                        if (at + n + 1 > size) {
                            pOut[at] = 0;
                            return;
                        }
                        for (u32 b = 0; b < n; b++) {
                            pOut[at++] = bytes[b];
                        }
                    }
                }
                pOut[at] = 0;
            }

            // The innermost name of a class's type_info name: Microsoft's ".?AVName@Outer@@" and the Itanium ABI's
            // "N5Outer4NameE" or "4Name" give "Name". "" for any other form.
            void innermostName(const char* pName, char* pOut, u32 size) {
                pOut[0] = 0;
                if (pName == nullptr) {
                    return;
                }
                if (pName[0] == '.' && pName[1] == '?' && pName[2] == 'A' && (pName[3] == 'V' || pName[3] == 'U')) {
                    const char* const pStart = pName + 4;
                    u32 n = 0;
                    while (pStart[n] != 0 && pStart[n] != '@') {
                        n++;
                    }
                    copyPart(pOut, size, pStart, n);
                    return;
                }
                const char* p = pName[0] == 'N' ? pName + 1 : pName;
                const char* pLast = nullptr;
                u32 lastLength = 0;
                while (*p >= '0' && *p <= '9') {
                    u32 length = 0;
                    while (*p >= '0' && *p <= '9') {
                        length = length * 10u + static_cast< u32 >(*p - '0');
                        p++;
                        if (length > 4096u) {
                            return;
                        }
                    }
                    for (u32 i = 0; i < length; i++) {
                        if (p[i] == 0) {
                            return;
                        }
                    }
                    pLast = p;
                    lastLength = length;
                    p += length;
                }
                if (pLast != nullptr) {
                    copyPart(pOut, size, pLast, lastLength);
                }
            }

            // The class name of a polymorphic object, as its type_info gives it; "" without one (a build with no RTTI).
            void className(const void* pObject, char* pOut, u32 size) {
                const void* pComplete = nullptr;
                const void* const pInfo = pObject != nullptr ? luma::ownTypeInfo(pObject, &pComplete) : nullptr;
                innermostName(pInfo != nullptr ? luma::typeInfoName(pInfo) : nullptr, pOut, size);
            }

            bool sameText(const char* pA, const char* pB) {
                while (*pA != 0 && *pA == *pB) {
                    pA++;
                    pB++;
                }
                return *pA == *pB;
            }

            // ---- Stages ----

            const LumaAssetsService* assetsService() {
                return static_cast< const LumaAssetsService* >(luma::services::find(LUMA_ASSETS_NAME, 1u, 0u, nullptr));
            }

            // A mod's file in the stage's folder (its scenario, its map, a zone), or the folder new: the assets service's
            // answer, asked as the calling mod.
            bool stageModded(const LumaMod* pMod, const LumaAssetsService* pAssets, const char* pStage) {
                if (pAssets == nullptr) {
                    return false;
                }
                char path[96];
                nebula_snprintf(path, sizeof(path), "StageData/%s", pStage);
                LumaAssetInfo info = {};
                info.size = sizeof(info);
                if (pAssets->find(pMod, path, 0u, &info) != LUMA_OK) {
                    return false;
                }
                if (info.from_mod != 0u) {
                    return true;
                }
                for (u32 i = 0; i < 1024u; i++) {
                    char name[128];
                    LumaAssetInfo child = {};
                    child.size = sizeof(child);
                    const int32_t status = pAssets->entry(pMod, path, 0u, i, name, sizeof(name), nullptr, &child);
                    if (status == LUMA_E_NOT_FOUND) {
                        break;
                    }
                    if ((status == LUMA_OK || status == LUMA_E_TOO_LARGE) && child.from_mod != 0u) {
                        return true;
                    }
                    if (status != LUMA_OK && status != LUMA_E_TOO_LARGE) {
                        break;
                    }
                }
                return false;
            }

            int32_t svcStageList(const LumaMod* pMod, LumaInspectStage* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "inspect.stage_list";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                u32 size = 0;
                if (const s32 status = arraySize(pMod, pWhere, "LumaInspectStage", pOut, capacity, &size); status != LUMA_OK) {
                    return status;
                }
                const ScenarioDataParser* const pParser = ScenarioDataFunction::getScenarioDataParser();
                const LumaAssetsService* const pAssets = capacity != 0 ? assetsService() : nullptr;
                const s32 total = pParser != nullptr ? pParser->getScenarioDataNum() : 0;
                u32 count = 0;
                for (s32 i = 0; i < total; i++) {
                    const ScenarioData* const pData = pParser->getScenarioData(i);
                    if (pData == nullptr) {
                        continue;
                    }
                    if (count < capacity) {
                        const GalaxyStatusAccessor accessor(pData);
                        const char* const pName = accessor.getName();
                        LumaInspectStage stage = {};
                        copyText(stage.name, sizeof(stage.name), pName);
                        copyRuns(stage.display, sizeof(stage.display), MR::getGalaxyNameOnCurrentLanguage(pName));
                        if (stage.display[0] == 0) {
                            copyText(stage.display, sizeof(stage.display), pName);
                        }
                        s32 scenarios = accessor.getScenarioNum();
                        scenarios = scenarios < 1 ? 1 : scenarios > 8 ? 8 : scenarios;
                        stage.scenarios = static_cast< u32 >(scenarios);
                        for (s32 s = 0; s < scenarios; s++) {
                            copyRuns(stage.stars[s], sizeof(stage.stars[s]), MR::getScenarioNameOnCurrentLanguage(pName, s + 1));
                        }
                        stage.modded = stageModded(pMod, pAssets, pName) ? 1u : 0u;
                        if (entryOut(pMod, pOut, size, count, stage) != LUMA_OK) {
                            return badArgument(pMod, pWhere, "out");
                        }
                    }
                    count++;
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            // The Grand Stars the Observatory counts: set_grand_stars's for the session, else the save's (1 to 6; the
            // last one is not a dome's). 0 with no save chosen.
            u32 grandStarCount() {
                if (GameDataHolder::sShownGrandStars >= 0) {
                    return static_cast< u32 >(GameDataHolder::sShownGrandStars);
                }
                const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                const GameSequenceDirector* const pDirector = pSystem != nullptr ? pSystem->mSequenceDirector : nullptr;
                SaveDataHandleSequence* const pSaves = pDirector != nullptr ? pDirector->mSaveDataHandleSequence : nullptr;
                const UserFile* const pFile = pSaves != nullptr ? pSaves->getCurrentUserFile() : nullptr;
                const GameDataHolder* const pHolder = pFile != nullptr ? pFile->mGameDataHolder : nullptr;
                if (pHolder == nullptr) {
                    return 0;
                }
                u32 count = 0;
                for (int i = 1; i <= static_cast< int >(LUMA_INSPECT_GRAND_STARS_MOST); i++) {
                    char flag[32];
                    nebula_snprintf(flag, sizeof(flag), "SpecialStarGrand%1d", i);
                    if (pHolder->isOnGameEventFlag(flag)) {
                        count++;
                    }
                }
                return count;
            }

            int32_t svcStageCurrent(const LumaMod* pMod, LumaInspectNow* pOut) {
                const char* const pWhere = "inspect.stage_current";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (luma_struct_size(sKernel, pMod, pOut, &size) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (size < sizeof(LumaInspectNow)) {
                    return badSize(pMod, pWhere, "LumaInspectNow", size, static_cast< u32 >(sizeof(LumaInspectNow)));
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                LumaInspectNow now = {};
                copyText(now.stage, sizeof(now.stage), MR::getCurrentStageName());
                const s32 scenario = MR::getCurrentScenarioNo();
                now.scenario = scenario > 0 ? static_cast< u32 >(scenario) : 1u;
                const s32 zones = MR::getZoneNum();
                now.zone_count = zones > 0 ? static_cast< u32 >(zones) : 0u;
                now.grand_stars = grandStarCount();
                if (luma_struct_out(sKernel, pMod, pOut, size, now) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            // The stage stage_reload asked for: the request may read the name after the scene it came from went.
            char sReloadStage[64];

            int32_t svcStageReload(const LumaMod* pMod) {
                const char* const pWhere = "inspect.stage_reload";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                copyText(sReloadStage, sizeof(sReloadStage), MR::getCurrentStageName());
                // As the game moves within the game (a dome's door, a pipe): the scene made again from its start, no
                // save written.
                MR::requestChangeStageInGameMoving(sReloadStage, MR::getCurrentScenarioNo(), MR::getInitializeStartIdInfo());
                return LUMA_OK;
            }

            int32_t svcGrandStars(const LumaMod* pMod, uint32_t* pOut) {
                const char* const pWhere = "inspect.grand_stars";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_value_out(sKernel, pMod, pOut, static_cast< uint32_t >(grandStarCount())) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            // Dev Mode, as the system service's facts say it to the mod.
            bool devMode(const LumaMod* pMod) {
                const LumaSystemService* const pSystem =
                    static_cast< const LumaSystemService* >(luma::services::find(LUMA_SYSTEM_NAME, 1u, 2u, nullptr));
                if (pSystem == nullptr) {
                    return false;
                }
                LumaSystemFacts facts = {};
                facts.size = sizeof(facts);
                return pSystem->facts(pMod, &facts) == LUMA_OK && facts.dev_mode != 0u;
            }

            int32_t svcSetGrandStars(const LumaMod* pMod, uint32_t count) {
                const char* const pWhere = "inspect.set_grand_stars";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (count > LUMA_INSPECT_GRAND_STARS_MOST) {
                    return badArgument(pMod, pWhere, "count");
                }
                if (!devMode(pMod) && sKernel->granted(pMod, LUMA_INSPECT_PROGRESS_PERMISSION) == 0) {
                    report(pMod, pWhere, kProgressDenied, nullptr, nullptr, nullptr);
                    return LUMA_E_DENIED;
                }
                GameDataHolder::sShownGrandStars = static_cast< s32 >(count);
                return LUMA_OK;
            }

            // ---- Actors ----

            // The object name table's Japanese names (an actor's name as its creator was given it) to the English
            // ones the stages' tables place, by the Japanese text's address, sorted by it. Made at each call that
            // names actors: a table goes with its scene.
            const u32 kNameRows = 4096u;
            const char* sJapanese[kNameRows];
            const char* sEnglish[kNameRows];
            u32 sNameCount = 0;

            void makeNames() {
                sNameCount = 0;
                StageDataHolder* const pHolder = MR::getStageDataHolder();
                const ::Table* const pTable = pHolder != nullptr ? pHolder->mObjNameTbl : nullptr;
                if (pTable == nullptr) {
                    return;
                }
                const s32 japanese = pTable->searchItemInfo("jp_name");
                const s32 english = pTable->searchItemInfo("en_name");
                if (japanese < 0 || english < 0) {
                    return;
                }
                for (s32 row = 0; row < pTable->getNumEntries() && sNameCount < kNameRows; row++) {
                    const char* pJapanese = nullptr;
                    const char* pEnglish = nullptr;
                    pTable->getValueFast(row, japanese, &pJapanese);
                    pTable->getValueFast(row, english, &pEnglish);
                    if (pJapanese == nullptr || pEnglish == nullptr) {
                        continue;
                    }
                    // Kept sorted as it grows (a few thousand rows, once a call).
                    u32 at = sNameCount;
                    while (at > 0 && sJapanese[at - 1] > pJapanese) {
                        sJapanese[at] = sJapanese[at - 1];
                        sEnglish[at] = sEnglish[at - 1];
                        at--;
                    }
                    sJapanese[at] = pJapanese;
                    sEnglish[at] = pEnglish;
                    sNameCount++;
                }
            }

            // The actor's placement name: the English name of the row its name came from, else its name as given.
            const char* placementName(const LiveActor* pActor) {
                const char* const pName = pActor->mName;
                u32 low = 0;
                u32 high = sNameCount;
                while (low < high) {
                    const u32 middle = (low + high) / 2u;
                    if (sJapanese[middle] < pName) {
                        low = middle + 1u;
                    } else {
                        high = middle;
                    }
                }
                return low < sNameCount && sJapanese[low] == pName ? sEnglish[low] : pName;
            }

            HitSensor* bodySensor(const LiveActor* pActor) {
                return pActor->mSensorKeeper != nullptr ? pActor->getSensor("body") : nullptr;
            }

            void copy3(float* pOut, const Vec3f& rValue) {
                pOut[0] = rValue.x;
                pOut[1] = rValue.y;
                pOut[2] = rValue.z;
            }

            LumaInspectActor describe(const LiveActor* pActor) {
                LumaInspectActor actor = {};
                actor.alive = MR::isDead(pActor) ? 0u : 1u;
                actor.handle = static_cast< uint64_t >(reinterpret_cast< uintptr_t >(pActor));
                copyText(actor.name, sizeof(actor.name), placementName(pActor));
                const u32 classId = lumacore::classOf(pActor);
                if (classId != 0) {
                    copyText(actor.klass, sizeof(actor.klass), lumacore::classRow(classId).name);
                } else {
                    className(pActor, actor.klass, sizeof(actor.klass));
                }
                const Nerve* const pNerve = pActor->mSpine != nullptr ? pActor->mSpine->getCurrentNerve() : nullptr;
                if (pNerve != nullptr) {
                    className(pNerve, actor.nerve, sizeof(actor.nerve));
                }
                copy3(actor.pos, pActor->mPosition);
                copy3(actor.rot, pActor->mRotation);
                copy3(actor.scale, pActor->mScale);
                copy3(actor.velocity, pActor->mVelocity);
                actor.clipped = MR::isClipped(pActor) ? 1u : 0u;
                const HitSensor* const pBody = bodySensor(pActor);
                actor.sensor_radius = pBody != nullptr ? pBody->mRadius : 0.0f;
                return actor;
            }

            int32_t svcSceneActors(const LumaMod* pMod, LumaInspectActor* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "inspect.scene_actors";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                u32 size = 0;
                if (const s32 status = arraySize(pMod, pWhere, "LumaInspectActor", pOut, capacity, &size); status != LUMA_OK) {
                    return status;
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                if (capacity != 0) {
                    makeNames();
                }
                const AllLiveActorGroup* const pGroup = MR::getAllLiveActorGroup();
                const s32 total = pGroup->getObjNum();
                u32 count = 0;
                for (s32 i = 0; i < total; i++) {
                    const LiveActor* const pActor = pGroup->getActor(i);
                    if (pActor == nullptr) {
                        continue;
                    }
                    if (count < capacity && entryOut(pMod, pOut, size, count, describe(pActor)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                    count++;
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            int32_t svcPickActor(const LumaMod* pMod, const float* pOrigin, const float* pDir, float maxDist, LumaInspectActor* pOut) {
                const char* const pWhere = "inspect.pick_actor";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                float origin[3];
                float dir[3];
                if (!pointIn(pMod, pOrigin, origin)) {
                    return badArgument(pMod, pWhere, "origin");
                }
                if (!pointIn(pMod, pDir, dir)) {
                    return badArgument(pMod, pWhere, "dir");
                }
                const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                if (!(length > 0.0f) || !std::isfinite(length)) {
                    return badArgument(pMod, pWhere, "dir");
                }
                if (!(maxDist > 0.0f) || !std::isfinite(maxDist)) {
                    return badArgument(pMod, pWhere, "max_dist");
                }
                u32 size = 0;
                if (luma_struct_size(sKernel, pMod, pOut, &size) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (size < sizeof(LumaInspectActor)) {
                    return badSize(pMod, pWhere, "LumaInspectActor", size, static_cast< u32 >(sizeof(LumaInspectActor)));
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                for (float& rPart : dir) {
                    rPart /= length;
                }
                const AllLiveActorGroup* const pGroup = MR::getAllLiveActorGroup();
                const s32 total = pGroup->getObjNum();
                const LiveActor* pBest = nullptr;
                float best = maxDist;
                for (s32 i = 0; i < total; i++) {
                    const LiveActor* const pActor = pGroup->getActor(i);
                    if (pActor == nullptr || MR::isDead(pActor)) {
                        continue;
                    }
                    const HitSensor* const pBody = bodySensor(pActor);
                    if (pBody == nullptr || !(pBody->mRadius > 0.0f)) {
                        continue;
                    }
                    const float toCenter[3] = {pBody->mPosition.x - origin[0], pBody->mPosition.y - origin[1],
                                               pBody->mPosition.z - origin[2]};
                    const float along = toCenter[0] * dir[0] + toCenter[1] * dir[1] + toCenter[2] * dir[2];
                    const float apart = toCenter[0] * toCenter[0] + toCenter[1] * toCenter[1] + toCenter[2] * toCenter[2] - along * along;
                    const float radius = pBody->mRadius;
                    if (apart > radius * radius) {
                        continue;
                    }
                    const float half = std::sqrt(radius * radius - (apart > 0.0f ? apart : 0.0f));
                    if (along + half < 0.0f) {
                        continue;  // behind the origin
                    }
                    const float at = along - half > 0.0f ? along - half : 0.0f;
                    if (at <= best) {
                        best = at;
                        pBest = pActor;
                    }
                }
                if (pBest == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                makeNames();
                if (luma_struct_out(sKernel, pMod, pOut, size, describe(pBest)) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            // ---- Collision ----

            // The triangles a call gathers in its sphere's box (each category's keeper's own list), their category,
            // and the ones that touch the sphere by distance. The most a call looks at is LUMA_INSPECT_TRIS_MOST.
            const u32 kTrisMost = LUMA_INSPECT_TRIS_MOST;
            alignas(Triangle) unsigned char sTriangleBytes[sizeof(Triangle) * kTrisMost];
            bool sTrianglesMade = false;
            u8 sCategory[kTrisMost];
            float sDistance[kTrisMost];
            u16 sOrder[kTrisMost];

            Triangle* triangles() {
                Triangle* const pTriangles = reinterpret_cast< Triangle* >(sTriangleBytes);
                if (!sTrianglesMade) {
                    for (u32 i = 0; i < kTrisMost; i++) {
                        new (&pTriangles[i]) Triangle();
                    }
                    sTrianglesMade = true;
                }
                return pTriangles;
            }

            // The square of the distance from p to the triangle abc (its nearest point: Ericson, Real-Time Collision
            // Detection 5.1.5).
            float distanceSquared(const float* p, const Vec3f& rA, const Vec3f& rB, const Vec3f& rC) {
                const float a[3] = {rA.x, rA.y, rA.z};
                const float b[3] = {rB.x, rB.y, rB.z};
                const float c[3] = {rC.x, rC.y, rC.z};
                float ab[3], ac[3], ap[3], bp[3], cp[3];
                for (int i = 0; i < 3; i++) {
                    ab[i] = b[i] - a[i];
                    ac[i] = c[i] - a[i];
                    ap[i] = p[i] - a[i];
                    bp[i] = p[i] - b[i];
                    cp[i] = p[i] - c[i];
                }
                const auto dot = [](const float* u, const float* v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
                float nearest[3];
                const float d1 = dot(ab, ap);
                const float d2 = dot(ac, ap);
                const float d3 = dot(ab, bp);
                const float d4 = dot(ac, bp);
                const float d5 = dot(ab, cp);
                const float d6 = dot(ac, cp);
                const float vc = d1 * d4 - d3 * d2;
                const float vb = d5 * d2 - d1 * d6;
                const float va = d3 * d6 - d5 * d4;
                if (d1 <= 0.0f && d2 <= 0.0f) {
                    for (int i = 0; i < 3; i++) nearest[i] = a[i];
                } else if (d3 >= 0.0f && d4 <= d3) {
                    for (int i = 0; i < 3; i++) nearest[i] = b[i];
                } else if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
                    const float v = d1 / (d1 - d3);
                    for (int i = 0; i < 3; i++) nearest[i] = a[i] + ab[i] * v;
                } else if (d6 >= 0.0f && d5 <= d6) {
                    for (int i = 0; i < 3; i++) nearest[i] = c[i];
                } else if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
                    const float w = d2 / (d2 - d6);
                    for (int i = 0; i < 3; i++) nearest[i] = a[i] + ac[i] * w;
                } else if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
                    const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
                    for (int i = 0; i < 3; i++) nearest[i] = b[i] + (c[i] - b[i]) * w;
                } else {
                    const float denom = va + vb + vc;
                    if (!(denom != 0.0f)) {
                        for (int i = 0; i < 3; i++) nearest[i] = a[i];
                    } else {
                        const float v = vb / denom;
                        const float w = vc / denom;
                        for (int i = 0; i < 3; i++) nearest[i] = a[i] + ab[i] * v + ac[i] * w;
                    }
                }
                const float d[3] = {p[0] - nearest[0], p[1] - nearest[1], p[2] - nearest[2]};
                return dot(d, d);
            }

            LumaInspectSurface surfaceOf(const Triangle& rTriangle, u8 category, const Vec3f& rGravity) {
                if (category == CollisionCategory_WaterSurface) {
                    return LUMA_INSPECT_WATER;
                }
                switch (rTriangle.getCodes().mFloor) {
                case CollisionFloorCode_Ice:
                case CollisionFloorCode_GlassIce:
                    return LUMA_INSPECT_ICE;
                case CollisionFloorCode_Sand:
                case CollisionFloorCode_NoStampSand:
                    return LUMA_INSPECT_SAND;
                case CollisionFloorCode_DamageFire:
                case CollisionFloorCode_FireDance:
                    return LUMA_INSPECT_LAVA;
                case CollisionFloorCode_Death:
                case CollisionFloorCode_DamageNormal:
                case CollisionFloorCode_DamageElectric:
                case CollisionFloorCode_Needle:
                case CollisionFloorCode_SinkDeath:
                case CollisionFloorCode_SinkDeathMud:
                case CollisionFloorCode_SinkPoison:
                    return LUMA_INSPECT_HAZARD;
                default:
                    break;
                }
                const Vec3f& rNormal = *rTriangle.getFaceNormal();
                if (MR::isFloorPolygon(rNormal, rGravity)) {
                    return LUMA_INSPECT_FLOOR;
                }
                if (MR::isWallPolygon(rNormal, rGravity)) {
                    return LUMA_INSPECT_WALL;
                }
                return LUMA_INSPECT_CEILING;
            }

            // Shell sort of sOrder[0, count) by sDistance (Ciura's gaps).
            void sortByDistance(u32 count) {
                static const u32 cGaps[] = {701u, 301u, 132u, 57u, 23u, 10u, 4u, 1u};
                for (u32 gap : cGaps) {
                    for (u32 i = gap; i < count; i++) {
                        const u16 index = sOrder[i];
                        u32 j = i;
                        while (j >= gap && sDistance[sOrder[j - gap]] > sDistance[index]) {
                            sOrder[j] = sOrder[j - gap];
                            j -= gap;
                        }
                        sOrder[j] = index;
                    }
                }
            }

            // The sphere's arguments, as collision_near and gravity_fields check them.
            s32 sphereIn(const LumaMod* pMod, const char* pWhere, const float* pCenter, float radius, float* pOut) {
                if (!pointIn(pMod, pCenter, pOut)) {
                    return badArgument(pMod, pWhere, "center");
                }
                if (!(radius > 0.0f) || !(radius <= 100000.0f)) {
                    return badArgument(pMod, pWhere, "radius");
                }
                return LUMA_OK;
            }

            // The pull's direction at a point (the scene's gravity, as an actor there would have it), down when none.
            Vec3f gravityAt(const Vec3f& rPoint) {
                Vec3f gravity(0.0f, -1.0f, 0.0f);
                if (MR::isExistSceneObj(SceneObj_PlanetGravityManager)) {
                    Vec3f pull(0.0f, 0.0f, 0.0f);
                    GravityInfo info;
                    const PlanetGravityManager* const pManager = MR::getSceneObj< PlanetGravityManager >(SceneObj_PlanetGravityManager);
                    if (pManager->calcTotalGravityVector(&pull, &info, rPoint, GravityType_Normal, nullptr)) {
                        const float length = std::sqrt(pull.x * pull.x + pull.y * pull.y + pull.z * pull.z);
                        if (length > 0.0f) {
                            gravity.set(pull.x / length, pull.y / length, pull.z / length);
                        }
                    }
                }
                return gravity;
            }

            int32_t svcCollisionNear(const LumaMod* pMod, const float* pCenter, float radius, LumaInspectTri* pOut, uint32_t capacity,
                                     uint32_t* pCount) {
                const char* const pWhere = "inspect.collision_near";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                float center[3];
                if (const s32 status = sphereIn(pMod, pWhere, pCenter, radius, center); status != LUMA_OK) {
                    return status;
                }
                if (capacity > LUMA_INSPECT_TRIS_MOST) {
                    return badArgument(pMod, pWhere, "capacity");
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                u32 size = 0;
                if (const s32 status = arraySize(pMod, pWhere, "LumaInspectTri", pOut, capacity, &size); status != LUMA_OK) {
                    return status;
                }
                if (!inStage() || !MR::isExistSceneObj(SceneObj_CollisionDirector)) {
                    return LUMA_E_STATE;
                }
                Triangle* const pTriangles = triangles();
                const Vec3f low(center[0] - radius, center[1] - radius, center[2] - radius);
                const Vec3f high(center[0] + radius, center[1] + radius, center[2] + radius);
                // The player's collision: the map's, the water's surfaces and the invisible walls (the sun shade's is
                // for shadows only).
                const s32 cCategories[] = {CollisionCategory_Map, CollisionCategory_WaterSurface, CollisionCategory_MoveLimit};
                CollisionDirector* const pDirector = MR::getCollisionDirector();
                u32 found = 0;
                for (s32 category : cCategories) {
                    CollisionCategorizedKeeper* const pKeeper = pDirector->getCategoryKeeper(category);
                    if (pKeeper == nullptr || found >= kTrisMost) {
                        continue;
                    }
                    const u32 added = pKeeper->createAreaPolygonList(pTriangles + found, kTrisMost - found, low, high);
                    for (u32 i = found; i < found + added && i < kTrisMost; i++) {
                        sCategory[i] = static_cast< u8 >(category);
                    }
                    found += added;
                }
                if (found > kTrisMost) {
                    found = kTrisMost;
                }
                const float radiusSquared = radius * radius;
                u32 touching = 0;
                for (u32 i = 0; i < found; i++) {
                    Triangle& rTriangle = pTriangles[i];
                    const Vec3f& rA = *rTriangle.calcAndGetPos(0);
                    const Vec3f& rB = *rTriangle.calcAndGetPos(1);
                    const Vec3f& rC = *rTriangle.calcAndGetPos(2);
                    const float distance = distanceSquared(center, rA, rB, rC);
                    if (distance <= radiusSquared) {
                        sDistance[i] = distance;
                        sOrder[touching++] = static_cast< u16 >(i);
                    }
                }
                sortByDistance(touching);
                const Vec3f gravity = capacity != 0 ? gravityAt(Vec3f(center[0], center[1], center[2])) : Vec3f(0.0f, -1.0f, 0.0f);
                for (u32 n = 0; n < touching && n < capacity; n++) {
                    const u32 i = sOrder[n];
                    const Triangle& rTriangle = pTriangles[i];
                    LumaInspectTri tri = {};
                    tri.surface = surfaceOf(rTriangle, sCategory[i], gravity);
                    for (int corner = 0; corner < 3; corner++) {
                        copy3(tri.v[corner], rTriangle.mPos[corner]);
                    }
                    copy3(tri.normal, *rTriangle.getFaceNormal());
                    const KC_PrismData* const pPrism = rTriangle.mParts->mServer->getPrismData(rTriangle.mIdx);
                    tri.attribute = pPrism != nullptr ? pPrism->mAttribute : 0u;
                    if (entryOut(pMod, pOut, size, n, tri) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(touching));
                return LUMA_OK;
            }

            // ---- Gravity ----

            enum Shape { Shape_Parallel, Shape_Point, Shape_Cube, Shape_Disk, Shape_Cone, Shape_Segment, Shape_Wire, Shape_DiskTorus, Shape_Other };

            Shape shapeOf(const char* pClass) {
                static const struct {
                    const char* name;
                    Shape shape;
                } cShapes[] = {
                    {"ParallelGravity", Shape_Parallel}, {"PointGravity", Shape_Point},     {"CubeGravity", Shape_Cube},
                    {"DiskGravity", Shape_Disk},         {"ConeGravity", Shape_Cone},       {"SegmentGravity", Shape_Segment},
                    {"WireGravity", Shape_Wire},         {"DiskTorusGravity", Shape_DiskTorus},
                };
                for (const auto& rRow : cShapes) {
                    if (sameText(rRow.name, pClass)) {
                        return rRow.shape;
                    }
                }
                return Shape_Other;
            }

            // luma_inspect.h's kind: 0 parallel, 1 sphere, 2 cube, 3 disk, 4 cone, 5 cylinder, 6 wire, 7 other.
            u32 kindOf(Shape shape) {
                switch (shape) {
                case Shape_Parallel:
                    return 0u;
                case Shape_Point:
                    return 1u;
                case Shape_Cube:
                    return 2u;
                case Shape_Disk:
                    return 3u;
                case Shape_Cone:
                    return 4u;
                case Shape_Segment:
                    return 5u;
                case Shape_Wire:
                    return 6u;
                default:
                    return 7u;
                }
            }

            // The room a field's range leaves past its shape (PlanetGravity::rangeRoom). False: no range, it pulls
            // everywhere.
            bool rangeRoom(const PlanetGravity& rGravity, float* pRoom) {
                if (rGravity.mRange < 0.0f) {
                    return false;
                }
                const float room = rGravity.mRange + rGravity.mDistant;
                *pRoom = room > 0.0f ? room : 0.0f;
                return true;
            }

            // A sphere holding where the field pulls, as each shape's calcBound makes it: its centre into *pCenter and
            // true with *pRadius, false when it reaches everywhere (*pCenter its shape's place still).
            bool reachOf(const PlanetGravity& rGravity, Shape shape, Vec3f* pCenter, float* pRadius) {
                pCenter->set(0.0f, 0.0f, 0.0f);
                float room = 0.0f;
                switch (shape) {
                case Shape_Parallel: {
                    const ParallelGravity& rField = static_cast< const ParallelGravity& >(rGravity);
                    *pCenter = rField.mWorldPlanePosition;
                    switch (rField.mRangeType) {
                    case ParallelGravity::RangeType_Sphere:
                        if (rField.mRange < 0.0f) {
                            return false;
                        }
                        *pRadius = rField.mRange;
                        return true;
                    case ParallelGravity::RangeType_Box:
                        rField.mWorldMtx.getTrans(*pCenter);
                        *pRadius = std::sqrt(rField.mExtentX + rField.mExtentY + rField.mExtentZ);
                        return true;
                    case ParallelGravity::RangeType_Cylinder: {
                        const float half = 0.5f * std::fabs(rField.mCylinderHeight);
                        pCenter->set(rField.mWorldPlanePosition.x + rField.mWorldPlaneUpVec.x * (0.5f * rField.mCylinderHeight),
                                     rField.mWorldPlanePosition.y + rField.mWorldPlaneUpVec.y * (0.5f * rField.mCylinderHeight),
                                     rField.mWorldPlanePosition.z + rField.mWorldPlaneUpVec.z * (0.5f * rField.mCylinderHeight));
                        *pRadius = std::sqrt(rField.mCylinderRadius * rField.mCylinderRadius + half * half);
                        return true;
                    }
                    }
                    return false;
                }
                case Shape_Point: {
                    const PointGravity& rField = static_cast< const PointGravity& >(rGravity);
                    *pCenter = rField.mTranslation;
                    if (!rangeRoom(rGravity, &room)) {
                        return false;
                    }
                    *pRadius = room;
                    return true;
                }
                case Shape_Cube: {
                    const CubeGravity& rField = static_cast< const CubeGravity& >(rGravity);
                    rField.mPosition.getTrans(*pCenter);
                    if (!rangeRoom(rGravity, &room)) {
                        return false;
                    }
                    *pRadius = std::sqrt(rField.lenX * rField.lenX + rField.lenY * rField.lenY + rField.lenZ * rField.lenZ) + room;
                    return true;
                }
                case Shape_Disk: {
                    const DiskGravity& rField = static_cast< const DiskGravity& >(rGravity);
                    *pCenter = rField.mWorldPosition;
                    if (!rangeRoom(rGravity, &room)) {
                        return false;
                    }
                    *pRadius = std::fabs(rField.mWorldRadius) + room;
                    return true;
                }
                case Shape_Cone: {
                    const ConeGravity& rField = static_cast< const ConeGravity& >(rGravity);
                    Vec3f base;
                    Vec3f axis;
                    rField.mWorldMtx.getTrans(base);
                    rField.mWorldMtx.getYDir(axis);
                    pCenter->set(base.x + axis.x * 0.5f, base.y + axis.y * 0.5f, base.z + axis.z * 0.5f);
                    if (!rangeRoom(rGravity, &room)) {
                        return false;
                    }
                    const float axisSquared = axis.x * axis.x + axis.y * axis.y + axis.z * axis.z;
                    *pRadius = std::sqrt(rField.mWorldRadius * rField.mWorldRadius + 0.25f * axisSquared) + room;
                    return true;
                }
                case Shape_Segment: {
                    const SegmentGravity& rField = static_cast< const SegmentGravity& >(rGravity);
                    const float lowAt = rField.mHemisphereExtension[0] < 0.0f ? rField.mHemisphereExtension[0] : 0.0f;
                    const float highAt = rField.mHemisphereExtension[1] < 0.0f ? rField.mAxisLength - rField.mHemisphereExtension[1]
                                                                               : rField.mAxisLength;
                    const float middle = 0.5f * (lowAt + highAt);
                    pCenter->set(rField.mWorldGravityPoints[0].x + rField.mAxis.x * middle,
                                 rField.mWorldGravityPoints[0].y + rField.mAxis.y * middle,
                                 rField.mWorldGravityPoints[0].z + rField.mAxis.z * middle);
                    if (!rangeRoom(rGravity, &room)) {
                        return false;
                    }
                    *pRadius = 0.5f * std::fabs(highAt - lowAt) + room;
                    return true;
                }
                case Shape_Wire: {
                    const WireGravity& rField = static_cast< const WireGravity& >(rGravity);
                    if (rField.mPoints.size() < 1) {
                        return false;
                    }
                    Vec3f low(rField.mPoints[0]);
                    Vec3f high(rField.mPoints[0]);
                    for (s32 i = 1; i < rField.mPoints.size(); i++) {
                        const Vec3f& rPoint = rField.mPoints[i];
                        low.set(rPoint.x < low.x ? rPoint.x : low.x, rPoint.y < low.y ? rPoint.y : low.y, rPoint.z < low.z ? rPoint.z : low.z);
                        high.set(rPoint.x > high.x ? rPoint.x : high.x, rPoint.y > high.y ? rPoint.y : high.y,
                                 rPoint.z > high.z ? rPoint.z : high.z);
                    }
                    pCenter->set((low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f, (low.z + high.z) * 0.5f);
                    if (rField.mRange < 0.0f || rField.mPoints.size() < 2) {
                        return false;
                    }
                    const float dx = high.x - low.x;
                    const float dy = high.y - low.y;
                    const float dz = high.z - low.z;
                    *pRadius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz) + std::fabs(rField.mRange + rField.mDistant);
                    return true;
                }
                case Shape_DiskTorus: {
                    const DiskTorusGravity& rField = static_cast< const DiskTorusGravity& >(rGravity);
                    *pCenter = rField.mTranslation;
                    if (!rangeRoom(rGravity, &room)) {
                        return false;
                    }
                    const float outer = std::fabs(rField.mWorldRadius);
                    const float inner = std::fabs(rField.mWorldRadius - rField.mDiskRadius);
                    *pRadius = (outer > inner ? outer : inner) + room;
                    return true;
                }
                default:
                    return false;
                }
            }

            int32_t svcGravityFields(const LumaMod* pMod, const float* pCenter, float radius, LumaInspectGravity* pOut, uint32_t capacity,
                                     uint32_t* pCount) {
                const char* const pWhere = "inspect.gravity_fields";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                float center[3];
                if (const s32 status = sphereIn(pMod, pWhere, pCenter, radius, center); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                u32 size = 0;
                if (const s32 status = arraySize(pMod, pWhere, "LumaInspectGravity", pOut, capacity, &size); status != LUMA_OK) {
                    return status;
                }
                if (!inStage() || !MR::isExistSceneObj(SceneObj_PlanetGravityManager)) {
                    return LUMA_E_STATE;
                }
                const PlanetGravityManager* const pManager = MR::getSceneObj< PlanetGravityManager >(SceneObj_PlanetGravityManager);
                const Vec3f point(center[0], center[1], center[2]);
                const s32 total = pManager->getGravityNum();
                u32 count = 0;
                // The manager keeps them highest priority first.
                for (s32 i = 0; i < total; i++) {
                    const PlanetGravity* const pGravity = pManager->getGravity(i);
                    if (pGravity == nullptr) {
                        continue;
                    }
                    LumaInspectGravity field = {};
                    className(pGravity, field.klass, sizeof(field.klass));
                    const Shape shape = shapeOf(field.klass);
                    Vec3f place;
                    float reach = 0.0f;
                    if (reachOf(*pGravity, shape, &place, &reach)) {
                        const float dx = place.x - center[0];
                        const float dy = place.y - center[1];
                        const float dz = place.z - center[2];
                        if (std::sqrt(dx * dx + dy * dy + dz * dz) > reach + radius) {
                            continue;
                        }
                        field.range = reach;
                    }
                    if (count < capacity) {
                        field.kind = kindOf(shape);
                        copy3(field.pos, place);
                        field.priority = pGravity->mPriority;
                        Vec3f pull(0.0f, 0.0f, 0.0f);
                        if (pGravity->mActivated && pGravity->mValidFollower && pGravity->mAppeared && pGravity->calcGravity(&pull, point)) {
                            const float length = std::sqrt(pull.x * pull.x + pull.y * pull.y + pull.z * pull.z);
                            if (length > 0.0f) {
                                field.sample[0] = pull.x / length;
                                field.sample[1] = pull.y / length;
                                field.sample[2] = pull.z / length;
                            }
                        }
                        if (entryOut(pMod, pOut, size, count, field) != LUMA_OK) {
                            return badArgument(pMod, pWhere, "out");
                        }
                    }
                    count++;
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            // ---- 1.1 ----

            // The scene's actor with this handle, or null: a handle is only ever compared, never followed.
            const LiveActor* actorOf(u64 handle) {
                const AllLiveActorGroup* const pGroup = MR::getAllLiveActorGroup();
                const s32 total = pGroup->getObjNum();
                for (s32 i = 0; i < total; i++) {
                    const LiveActor* const pActor = pGroup->getActor(i);
                    if (pActor != nullptr && static_cast< u64 >(reinterpret_cast< uintptr_t >(pActor)) == handle) {
                        return pActor;
                    }
                }
                return nullptr;
            }

            template < typename T >
            s32 structSize(const LumaMod* pMod, const char* pWhere, const char* pStruct, T* pOut, u32* pSize) {
                if (pOut == nullptr) {
                    return badArgument(pMod, pWhere, "out");
                }
                return arraySize(pMod, pWhere, pStruct, pOut, 1u, pSize);
            }

            // The entry checks, the count and the array's stride every list of 1.1 starts with.
            template < typename T >
            s32 listStart(const LumaMod* pMod, const char* pWhere, const char* pStruct, T* pOut, u32 capacity, u32* pCount, u32* pSize) {
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                if (const s32 status = arraySize(pMod, pWhere, pStruct, pOut, capacity, pSize); status != LUMA_OK) {
                    return status;
                }
                return inStage() ? LUMA_OK : LUMA_E_STATE;
            }

            void describeArea(const AreaObj* pArea, LumaInspectArea& rOut) {
                rOut.shape = LUMA_INSPECT_AREA_OTHER;
                rOut.valid = pArea->isValid() ? 1u : 0u;
                rOut.switches = (pArea->isValidSwitchA() && pArea->isOnSwitchA() ? LUMA_INSPECT_AREA_SWITCH_A : 0u) |
                                (pArea->isValidSwitchB() && pArea->isOnSwitchB() ? LUMA_INSPECT_AREA_SWITCH_B : 0u);
                copyText(rOut.name, sizeof(rOut.name), pArea->getManagerName());
                const s32 args[8] = {pArea->mObjArg0, pArea->mObjArg1, pArea->mObjArg2, pArea->mObjArg3,
                                     pArea->mObjArg4, pArea->mObjArg5, pArea->mObjArg6, pArea->mObjArg7};
                int32_t* const pOut[8] = {&rOut.arg0, &rOut.arg1, &rOut.arg2, &rOut.arg3, &rOut.arg4, &rOut.arg5, &rOut.arg6, &rOut.arg7};
                for (u32 i = 0; i < 8; i++) {
                    *pOut[i] = args[i];
                }
                Vec3f pos(0.0f, 0.0f, 0.0f);
                Vec3f up(0.0f, 0.0f, 0.0f);
                switch (pArea->mFormType) {
                case AreaForm::Type_Cube1:
                case AreaForm::Type_Cube2: {
                    const AreaFormCube* const pForm = pArea->getForm< AreaFormCube >();
                    rOut.shape = LUMA_INSPECT_AREA_BOX;
                    pForm->calcWorldPos(&pos);
                    Vec3f rotation(0.0f, 0.0f, 0.0f);
                    pForm->calcWorldRotate(&rotation);
                    copy3(rOut.rot, rotation);
                    copy3(rOut.box_min, pForm->mBounding.i);
                    copy3(rOut.box_max, pForm->mBounding.f);
                    break;
                }
                case AreaForm::Type_Sphere: {
                    const AreaFormSphere* const pForm = pArea->getForm< AreaFormSphere >();
                    rOut.shape = LUMA_INSPECT_AREA_SPHERE;
                    pForm->calcPos(&pos);
                    pForm->calcUpVec(&up);
                    rOut.radius = pForm->mRadius;
                    break;
                }
                case AreaForm::Type_Cylinder: {
                    const AreaFormCylinder* const pForm = pArea->getForm< AreaFormCylinder >();
                    rOut.shape = LUMA_INSPECT_AREA_CYLINDER;
                    pForm->calcPos(&pos);
                    pForm->calcUpVec(&up);
                    rOut.radius = pForm->mRadius;
                    rOut.height = pForm->mHeight;
                    break;
                }
                case AreaForm::Type_Bowl: {
                    const AreaFormBowl* const pForm = pArea->getForm< AreaFormBowl >();
                    rOut.shape = LUMA_INSPECT_AREA_BOWL;
                    pos = pForm->mTranslation;
                    up = pForm->mUp;
                    rOut.radius = pForm->mRadius;
                    break;
                }
                }
                copy3(rOut.pos, pos);
                copy3(rOut.up, up);
            }

            int32_t svcAreas(const LumaMod* pMod, LumaInspectArea* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "inspect.areas";
                u32 size = 0;
                if (const s32 status = listStart(pMod, pWhere, "LumaInspectArea", pOut, capacity, pCount, &size); status != LUMA_OK) {
                    return status;
                }
                u32 count = 0;
                if (MR::isExistSceneObj(SceneObj_AreaObjContainer)) {
                    const AreaObjContainer* const pContainer = MR::getAreaObjContainer();
                    for (u32 kind = 0; kind < AreaObjContainer::getKindNum(); kind++) {
                        AreaObjMgr* const pManager = pContainer->getManager(AreaObjContainer::getKindName(kind));
                        // Two kinds of one name share a manager: its areas are given once.
                        bool seen = false;
                        for (u32 before = 0; before < kind && !seen; before++) {
                            seen = pContainer->getManager(AreaObjContainer::getKindName(before)) == pManager;
                        }
                        if (pManager == nullptr || seen) {
                            continue;
                        }
                        for (s32 i = 0; i < pManager->getNumAreaObj(); i++) {
                            const AreaObj* const pArea = pManager->getAreaObj(i);
                            if (pArea == nullptr || pArea->mForm == nullptr) {
                                continue;
                            }
                            if (count < capacity) {
                                LumaInspectArea area = {};
                                describeArea(pArea, area);
                                if (entryOut(pMod, pOut, size, count, area) != LUMA_OK) {
                                    return badArgument(pMod, pWhere, "out");
                                }
                            }
                            count++;
                        }
                    }
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            int32_t svcHitSensors(const LumaMod* pMod, uint64_t handle, LumaInspectSensor* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "inspect.hit_sensors";
                u32 size = 0;
                if (const s32 status = listStart(pMod, pWhere, "LumaInspectSensor", pOut, capacity, pCount, &size); status != LUMA_OK) {
                    return status;
                }
                const LiveActor* const pActor = actorOf(handle);
                if (pActor == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                u32 count = 0;
                const HitSensorKeeper* const pKeeper = pActor->mSensorKeeper;
                for (s32 i = 0; pKeeper != nullptr && i < pKeeper->mSensorInfosSize; i++) {
                    const HitSensorInfo* const pInfo = pKeeper->getNthSensorInfo(i);
                    if (pInfo == nullptr || pInfo->mSensor == nullptr) {
                        continue;
                    }
                    if (count < capacity) {
                        const HitSensor* const pSensor = pInfo->mSensor;
                        LumaInspectSensor sensor = {};
                        sensor.type = pSensor->mType;
                        sensor.valid = pSensor->isValid() ? 1u : 0u;
                        sensor.radius = pSensor->getRadius();
                        copy3(sensor.pos, pSensor->getPosition());
                        copyText(sensor.name, sizeof(sensor.name), pInfo->mName);
                        if (entryOut(pMod, pOut, size, count, sensor) != LUMA_OK) {
                            return badArgument(pMod, pWhere, "out");
                        }
                    }
                    count++;
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            const RailRider* riderOf(u64 handle) {
                const LiveActor* const pActor = actorOf(handle);
                return pActor != nullptr ? pActor->mRailRider : nullptr;
            }

            int32_t svcRail(const LumaMod* pMod, uint64_t handle, LumaInspectRail* pOut) {
                const char* const pWhere = "inspect.rail";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (const s32 status = structSize(pMod, pWhere, "LumaInspectRail", pOut, &size); status != LUMA_OK) {
                    return status;
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                const RailRider* const pRider = riderOf(handle);
                if (pRider == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                LumaInspectRail rail = {};
                rail.points = static_cast< u32 >(pRider->getPointNum());
                rail.loop = pRider->isLoop() ? 1u : 0u;
                rail.length = pRider->getTotalLength();
                rail.coord = pRider->mCoord;
                rail.speed = pRider->mSpeed;
                return luma_struct_out(sKernel, pMod, pOut, size, rail) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t svcRailPoints(const LumaMod* pMod, uint64_t handle, LumaInspectPoint* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "inspect.rail_points";
                u32 size = 0;
                if (const s32 status = listStart(pMod, pWhere, "LumaInspectPoint", pOut, capacity, pCount, &size); status != LUMA_OK) {
                    return status;
                }
                const RailRider* const pRider = riderOf(handle);
                if (pRider == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                const u32 count = static_cast< u32 >(pRider->getPointNum());
                for (u32 i = 0; i < count && i < capacity; i++) {
                    Vec3f at;
                    pRider->copyPointPos(&at, static_cast< s32 >(i));
                    LumaInspectPoint point = {};
                    copy3(point.pos, at);
                    if (entryOut(pMod, pOut, size, i, point) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            int32_t svcRailPosition(const LumaMod* pMod, uint64_t handle, float coord, LumaInspectPoint* pOut) {
                const char* const pWhere = "inspect.rail_position";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (const s32 status = structSize(pMod, pWhere, "LumaInspectPoint", pOut, &size); status != LUMA_OK) {
                    return status;
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                const RailRider* const pRider = riderOf(handle);
                if (pRider == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                if (!(coord >= 0.0f && coord <= pRider->getTotalLength())) {
                    return badArgument(pMod, pWhere, "coord");
                }
                Vec3f at;
                pRider->calcPosAtCoord(&at, coord);
                LumaInspectPoint point = {};
                copy3(point.pos, at);
                return luma_struct_out(sKernel, pMod, pOut, size, point) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t svcSwitchOn(const LumaMod* pMod, int32_t zone, uint32_t number, uint32_t* pOn) {
                const char* const pWhere = "inspect.switch_on";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOn) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "on");
                }
                if (zone < -1) {
                    return badArgument(pMod, pWhere, "zone");
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                uint32_t on = 0;
                if (MR::isExistSceneObj(SceneObj_StageSwitchContainer) && number < (1u << 20)) {
                    const StageSwitchContainer* const pContainer = MR::getSceneObj< StageSwitchContainer >(SceneObj_StageSwitchContainer);
                    const ZoneSwitch* const pSwitches = pContainer->findZone(zone);
                    on = pSwitches != nullptr && pSwitches->get(static_cast< int >(number)) ? 1u : 0u;
                }
                return luma_value_out(sKernel, pMod, pOn, on) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "on");
            }

            int32_t svcSwitches(const LumaMod* pMod, LumaInspectSwitch* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "inspect.switches";
                u32 size = 0;
                if (const s32 status = listStart(pMod, pWhere, "LumaInspectSwitch", pOut, capacity, pCount, &size); status != LUMA_OK) {
                    return status;
                }
                u32 count = 0;
                if (MR::isExistSceneObj(SceneObj_StageSwitchContainer)) {
                    const StageSwitchContainer* const pContainer = MR::getSceneObj< StageSwitchContainer >(SceneObj_StageSwitchContainer);
                    for (s32 i = -1; i < pContainer->getZoneNum(); i++) {
                        const s32 zone = i < 0 ? -1 : pContainer->getZoneId(i);
                        const ZoneSwitch* const pSwitches = pContainer->findZone(zone);
                        for (s32 n = pSwitches != nullptr ? pSwitches->next(0) : -1; n >= 0; n = pSwitches->next(n + 1)) {
                            if (count < capacity) {
                                LumaInspectSwitch entry = {};
                                entry.zone = zone;
                                entry.number = static_cast< u32 >(n);
                                if (entryOut(pMod, pOut, size, count, entry) != LUMA_OK) {
                                    return badArgument(pMod, pWhere, "out");
                                }
                            }
                            count++;
                        }
                    }
                }
                (void)luma_value_out(sKernel, pMod, pCount, static_cast< uint32_t >(count));
                return LUMA_OK;
            }

            int32_t svcActorFromHandle(const LumaMod* pMod, uint64_t handle, LumaActor* pOut) {
                const char* const pWhere = "inspect.actor_from_handle";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                const LiveActor* const pActor = actorOf(handle);
                if (pActor == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                const LumaActor actor = static_cast< LumaActor >(const_cast< LiveActor* >(pActor));
                return luma_value_out(sKernel, pMod, pOut, actor) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t svcActor(const LumaMod* pMod, uint64_t handle, LumaInspectActor* pOut) {
                const char* const pWhere = "inspect.actor";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (const s32 status = structSize(pMod, pWhere, "LumaInspectActor", pOut, &size); status != LUMA_OK) {
                    return status;
                }
                if (!inStage()) {
                    return LUMA_E_STATE;
                }
                const LiveActor* const pActor = actorOf(handle);
                if (pActor == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                makeNames();
                return luma_struct_out(sKernel, pMod, pOut, size, describe(pActor)) == LUMA_OK ? LUMA_OK
                                                                                             : badArgument(pMod, pWhere, "out");
            }

            const LumaInspectService cTable = {
                {sizeof(LumaInspectService), LUMA_INSPECT_MAJOR, LUMA_INSPECT_MINOR},
                svcStageList,
                svcStageCurrent,
                svcStageReload,
                svcGrandStars,
                svcSetGrandStars,
                svcSceneActors,
                svcPickActor,
                svcCollisionNear,
                svcGravityFields,
                svcAreas,
                svcHitSensors,
                svcRail,
                svcRailPoints,
                svcRailPosition,
                svcSwitchOn,
                svcSwitches,
                svcActorFromHandle,
                svcActor,
            };

            const LumaServiceRow cRows[] = {
                {kProgressDenied, "Inspect.ProgressDenied", {"where", nullptr, nullptr, nullptr}},
            };

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_INSPECT_NAME,
                &cTable.base,
                nullptr,
                cRows,
                static_cast< uint32_t >(sizeof(cRows) / sizeof(cRows[0])),
                nullptr,
                nullptr,
                nullptr,
                nullptr,
                registered,
            };
        }  // namespace

        const LumaServiceProvider* provider() { return &cProvider; }
    }
}
