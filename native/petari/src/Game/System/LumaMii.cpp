#include <stdlib.h>
#include "Game/System/LumaMii.hpp"

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/MirrorCamera.hpp"
#include "Game/Mii/Mii.hpp"
#include "Game/Mii/MiiHead.hpp"
#include "Game/NPC/NebulaMiiIcons.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaSave.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/Util/LightUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include <ModelFileNumbers.h>
#include <luma.h>
#include <luma_mii.h>
#include <luma_modlog.h>
#include <luma_services.h>
#include <nebula_math.h>
#include <nebula_module.h>
#include <cmath>
#include <cstring>

// A head is the game's Mii head (Mii::Head) with no actor of its own: built in the arena of the actor it is on, drawn
// where the game draws its own Mii heads and in their light, placed from the actor's joint each draw. Its faces past the
// one built are textures made when first shown and kept (LUMA_MII_FACES_A_HEAD), so a change shows in the same frame.

namespace luma {
    namespace mii {
        namespace {
            const u32 kMostHeads = 128;  // across mods
            const u32 kFaceUnits = 256;  // a face's layout, as the game's own heads

            // A face made: `key` its parts packed (faceKey), `used` the step it was last shown.
            struct Face {
                u64 key;
                GameTexture* texture;
                u32 used;
            };

            struct Entry {
                LumaHandle handle;  // 0: a free slot
                const LumaMod* mod;
                LiveActor* host;
                char joint[64];  // "": the actor's base
                char id[17];
                Mtx upright;  // the joint's turn in the model's rest pose, undone: a place is given as the model stands at rest
                LumaPlace place;
                f32 scale;
                u32 expression;
                ::Mii::FaceChange change;
                ::Mii::Head* head;
                ::Mii::Character mii;  // as it was last built
                u32 generation;        // the library's when it was
                Face faces[LUMA_MII_FACES_A_HEAD];
                u64 ownKey;  // the parts of the face the head was built with
                u32 blinkIn;
                u32 blinkLeft;
                u32 slot;  // MotionSignal
                u32 epoch;
                bool shown;
                bool blinks;
                bool waiting;  // to be built at the next draw
                ::Mii::PartLook looks[::Mii::Head::PartCount];
                f32 opacity = 1.0f;
            };

            struct Watch {
                const LumaMod* mod;  // null: a free slot
                LumaEventFn fn;
                void* user;
                LumaEventNode node;
                bool queued;
            };

            const LumaServiceKernel* sKernel = nullptr;
            Entry sHeads[kMostHeads];
            u32 sSlots[kMostHeads];  // each slot's MotionSignal number, given once
            u32 sHigh = 0;
            u32 sLive = 0;
            LumaHandle sNextHandle = 0;
            Watch sWatches[64];
            u32 sWatching = 0;
            u32 sGeneration = 0;
            u32 sStep = 0;
            u32 sSeed = 0x4D696921u;
            // Faces a head let go, freed at the next step as draw.texture_free frees a mod's textures. The list grows with
            // what is let go, so none is ever left behind.
            GameTexture** sDropped = nullptr;
            u32 sDroppedRoom = 0;
            u32 sDroppedCount = 0;
            // For the run log, while facts are on: the heads' arena, and what it held the first time no head was left. A
            // later time's `grown` above nothing says that heads leave memory behind.
            NebulaArena* sArena = nullptr;
            u64 sFirstIdle = 0;
            u32 sIdles = 0;
            bool sIdleDue = false;
            u32 sFacesBefore = 0;  // face pictures alive before the scene's first head
            bool sInView = false;  // the faded heads go into a mod's view, under its own camera

            // ---- Calls ----

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0 = nullptr, const char* pArg1 = nullptr,
                        const char* pArg2 = nullptr) {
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
                    report(pMod, pWhere, 100u);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            s32 bad(const LumaMod* pMod, const char* pWhere, const char* pWhat) {
                report(pMod, pWhere, 101u, pWhat);
                return LUMA_E_ARGUMENT;
            }

            // A struct the mod gave or takes, its size at least `least`: false after the report.
            bool sized(const LumaMod* pMod, const char* pWhere, const void* p, u32 least, const char* pName, const char* pType) {
                uint32_t size = 0;
                if (p == nullptr || luma_struct_size(sKernel, pMod, p, &size) != LUMA_OK) {
                    report(pMod, pWhere, 101u, pName);
                    return false;
                }
                if (size < least) {
                    char found[16];
                    char expected[16];
                    nebula_snprintf(found, sizeof(found), "%u", size);
                    nebula_snprintf(expected, sizeof(expected), "%u", least);
                    report(pMod, pWhere, 103u, pType, found, expected);
                    return false;
                }
                return true;
            }

            void fact(const char* pKind, LumaHandle handle, const char* pJson) {
                char key[48];
                nebula_snprintf(key, sizeof(key), "mii.%s.%llu", pKind, static_cast< unsigned long long >(handle));
                luma::modlog::fact(key, pJson);
            }

            // ---- The library ----

            // The library's Miis the game takes, in its order: the one at `index`.
            bool miiAt(u32 index, ::Mii::Character* pOut) {
                const u32 count = ::Mii::libraryCount();
                for (u32 i = 0; i < count; i++) {
                    if (::Mii::character(::Mii::Ref{::Mii::SourceLibrary, i}, pOut) && index-- == 0) {
                        return true;
                    }
                }
                return false;
            }

            u32 miiCount() {
                const u32 count = ::Mii::libraryCount();
                ::Mii::Character mii;
                u32 n = 0;
                for (u32 i = 0; i < count; i++) {
                    n += ::Mii::character(::Mii::Ref{::Mii::SourceLibrary, i}, &mii) ? 1u : 0u;
                }
                return n;
            }

            bool miiOf(const char* pId, ::Mii::Character* pOut) {
                u32 place = 0;
                return NebulaMiiIcons::place(pId, &place) && ::Mii::character(::Mii::Ref{::Mii::SourceLibrary, place}, pOut);
            }

            // An ID as the service writes it: 16 lower-case hex digits, with no terminator.
            void writeId(const ::Mii::Id& rId, char* pOut) {
                for (u32 i = 0; i < 16; i++) {
                    pOut[i] = "0123456789abcdef"[(rId.data[i / 2] >> (i % 2 == 0 ? 4 : 0)) & 15];
                }
            }

            void describe(const ::Mii::Character& rMii, LumaMiiInfo* pOut) {
                NebulaMiiIcons::Entry entry = {};
                writeId(::Mii::idOf(rMii), pOut->id);
                ::Mii::copyName(rMii, entry.name);
                luma::modlog::toUtf8(pOut->name, sizeof(pOut->name), entry.name);
                pOut->is_female = rMii.sex != 0;
                const NebulaColor8 colour = ::Mii::favoriteColor(rMii.favorite_color);
                pOut->favorite_color_rgba = (u32(colour.r) << 24) | (u32(colour.g) << 16) | (u32(colour.b) << 8) | 255u;
                nebula_snprintf(pOut->favorite_color_hex, sizeof(pOut->favorite_color_hex), "#%02X%02X%02X", colour.r, colour.g, colour.b);
                pOut->height = NebulaMiiIcons::bodyShare(rMii.height);
                pOut->build = NebulaMiiIcons::bodyShare(rMii.build);
            }

            // The mod's out record: its size checked, then filled past it. LUMA_OK or the status after the report.
            s32 give(const LumaMod* pMod, const char* pWhere, const ::Mii::Character& rMii, LumaMiiInfo* pOut) {
                LumaMiiInfo info = {};
                describe(rMii, &info);
                if (sKernel->copy_out(pMod, &pOut->id, &info.id, sizeof(info) - sizeof(info.size)) != LUMA_OK) {
                    return bad(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            // ---- Faces ----

            u64 faceKey(const ::Mii::Character& rMii) {
                const u8 parts[7] = {rMii.eye_type, rMii.eye_rotate, rMii.eyebrow_type, rMii.eyebrow_rotate,
                                     rMii.eyebrow_y, rMii.mouth_type, rMii.mouth_scale};
                u64 key = 1;
                for (const u8 part : parts) {
                    key = (key << 8) | part;
                }
                return key;
            }

            bool eyesShut(u32 expression) {
                return expression == ::Mii::ExpressionBlink || expression == ::Mii::FaceSleep;
            }

            // The Mii as the head shows it now: its expression, the mod's parts, the blink over both.
            ::Mii::Character shownFace(const Entry& rEntry, bool blinking) {
                ::Mii::Character face = ::Mii::faceOf(rEntry.mii, rEntry.expression, rEntry.change);
                if (blinking && !eyesShut(rEntry.expression)) {
                    ::Mii::FaceChange shut;
                    shut.eyeType = 26;
                    face = ::Mii::faceOf(face, ::Mii::ExpressionNormal, shut);
                }
                return face;
            }

            u32 sDevice = 0;  // the graphics device the pictures are on (NEBULA_OPTION_DEVICES_REMADE)

            void dropPicture(GameTexture* pTexture) {
                if (pTexture == nullptr) {
                    return;
                }
                if (sDroppedCount == sDroppedRoom) {
                    const u32 room = sDroppedRoom == 0 ? 64 : sDroppedRoom * 2;
                    GameTexture** const pMore = static_cast< GameTexture** >(::realloc(sDropped, room * sizeof(GameTexture*)));
                    if (pMore == nullptr) {
                        // No memory for the list: freed now. The renderer holds its own picture until the lists are walked.
                        ::Mii::freeFaceTexture(pTexture);
                        return;
                    }
                    sDropped = pMore;
                    sDroppedRoom = room;
                }
                sDropped[sDroppedCount++] = pTexture;
            }

            void freeDropped() {
                for (u32 i = 0; i < sDroppedCount; i++) {
                    ::Mii::freeFaceTexture(sDropped[i]);
                }
                sDroppedCount = 0;
            }

            // The texture of the face `rFace`, made when the head has not kept it (draw time: a target pass); the face
            // used longest ago goes for it.
            GameTexture* textureOfFace(Entry& rEntry, const ::Mii::Character& rFace) {
                const u64 key = faceKey(rFace);
                Face* pOldest = &rEntry.faces[0];
                for (Face& rKept : rEntry.faces) {
                    if (rKept.texture != nullptr && rKept.key == key) {
                        rKept.used = sStep;
                        return rKept.texture;
                    }
                    if (rKept.texture == nullptr) {
                        pOldest = &rKept;
                    } else if (pOldest->texture != nullptr && rKept.used < pOldest->used) {
                        pOldest = &rKept;
                    }
                }
                const NebulaArena::CurrentScope scope(NebulaArena::findFromRoot(rEntry.host));
                GameTexture* const pTexture =
                    ::Mii::makeFaceTexture(rFace, ::Mii::ExpressionNormal, kFaceUnits, NebulaMiiIcons::parts());
                if (pTexture == nullptr) {
                    return nullptr;
                }
                dropPicture(pOldest->texture);
                *pOldest = Face{key, pTexture, sStep};
                return pTexture;
            }

            // The head's parts and first faces (draw time).
            void build(Entry& rEntry) {
                rEntry.waiting = false;
                const ::Mii::Parts* const pParts = NebulaMiiIcons::parts();
                if (pParts == nullptr) {
                    return;
                }
                const NebulaArena::CurrentScope scope(NebulaArena::findFromRoot(rEntry.host));
                if (rEntry.head == nullptr) {
                    rEntry.head = new ::Mii::Head();
                    rEntry.head->placeInWorld();
                }
                for (Face& rFace : rEntry.faces) {
                    dropPicture(rFace.texture);
                    rFace = Face{};
                }
                rEntry.head->setFaceTexture(nullptr);
                rEntry.head->build(rEntry.mii, ::Mii::expressionBit(::Mii::ExpressionNormal), kFaceUnits, pParts);
                rEntry.ownKey = faceKey(rEntry.mii);
                // The blink of the face it starts with, so the first one does not wait to be made.
                if (rEntry.blinks) {
                    (void)textureOfFace(rEntry, shownFace(rEntry, true));
                }
            }

            // ---- Heads ----

            Entry* headOf(const LumaMod* pMod, const char* pWhere, LumaHandle handle) {
                for (u32 i = 0; handle != 0 && i < sHigh; i++) {
                    if (sHeads[i].handle == handle && sHeads[i].mod == pMod) {
                        return &sHeads[i];
                    }
                }
                report(pMod, pWhere, 102u);
                return nullptr;
            }

            // `alive`: the head's arena stays, so what it holds is freed; at a scene's end it goes with the arena.
            void end(Entry& rEntry, const char* pWhy, bool alive) {
                if (luma::modlog::facts()) {
                    char json[48];
                    nebula_snprintf(json, sizeof(json), "{\"why\":\"%s\"}", pWhy);
                    fact("end", rEntry.handle, json);
                    if (alive) {
                        sArena = NebulaArena::findFromRoot(rEntry.host);
                        sIdleDue = true;
                    }
                }
                if (alive) {
                    for (Face& rFace : rEntry.faces) {
                        dropPicture(rFace.texture);
                    }
                    delete rEntry.head;
                }
                rEntry = Entry();
                sLive--;
                while (sHigh > 0 && sHeads[sHigh - 1].handle == 0) {
                    sHigh--;
                }
            }

            bool placeIn(const LumaMod* pMod, const char* pWhere, const LumaPlace* pGiven, LumaPlace* pOut) {
                if (!sized(pMod, pWhere, pGiven, static_cast< u32 >(sizeof(LumaPlace)), "place", "LumaPlace")) {
                    return false;
                }
                if (luma_struct_in(sKernel, pMod, pGiven, sizeof(LumaPlace), pOut) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "place");
                    return false;
                }
                for (u32 i = 0; i < 3; i++) {
                    if (!std::isfinite(pOut->offset[i]) || !std::isfinite(pOut->turn[i])) {
                        report(pMod, pWhere, 101u, "place");
                        return false;
                    }
                }
                return true;
            }

            // ---- The service ----

            // The turn that takes `joint` of the actor's model from its rest pose back to the model's own axes (+Y up,
            // +Z the way it faces). "" (the base): none.
            void restTurnUndone(const LiveActor* pHost, const char* pJoint, Mtx out) {
                Mtx rest = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}};
                if (pJoint[0] != 0) {
                    const ModelData* const pData = MR::getModelData(pHost);
                    for (u32 j = static_cast< u32 >(pData->findJoint(pJoint)); j < pData->getJointCount(); j = pData->getJointParent(j)) {
                        Mtx local;
                        Skeleton::translateRotateMtx(pData->getJointAt(j)->getTransformInfo(), local);
                        NebulaMtxConcat(local, rest, rest);
                    }
                }
                // A turn's inverse is its transpose.
                for (u32 r = 0; r < 3; r++) {
                    for (u32 c = 0; c < 3; c++) {
                        out[r][c] = rest[c][r];
                    }
                    out[r][3] = 0.0f;
                }
            }

            int32_t svcCount(const LumaMod* pMod, uint32_t* pOut) {
                const char* const pWhere = "mii.count";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                return luma_value_out(sKernel, pMod, pOut, miiCount()) == LUMA_OK ? LUMA_OK : bad(pMod, pWhere, "out");
            }

            int32_t svcAt(const LumaMod* pMod, uint32_t index, LumaMiiInfo* pOut) {
                const char* const pWhere = "mii.at";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!sized(pMod, pWhere, pOut, static_cast< u32 >(sizeof(LumaMiiInfo)), "out", "LumaMiiInfo")) {
                    return LUMA_E_ARGUMENT;
                }
                ::Mii::Character mii;
                if (!miiAt(index, &mii)) {
                    return LUMA_E_NOT_FOUND;
                }
                return give(pMod, pWhere, mii, pOut);
            }

            int32_t svcFind(const LumaMod* pMod, const char* pIdGiven, LumaMiiInfo* pOut) {
                const char* const pWhere = "mii.find";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char id[64];
                if (pIdGiven == nullptr || luma_text_in(sKernel, pMod, pIdGiven, id) == LUMA_E_ARGUMENT) {
                    return bad(pMod, pWhere, "id");
                }
                if (!sized(pMod, pWhere, pOut, static_cast< u32 >(sizeof(LumaMiiInfo)), "out", "LumaMiiInfo")) {
                    return LUMA_E_ARGUMENT;
                }
                ::Mii::Character mii;
                if (!miiOf(id, &mii)) {
                    return LUMA_E_NOT_FOUND;
                }
                return give(pMod, pWhere, mii, pOut);
            }

            // A record the mod gave, as the game takes it: LUMA_OK and *pOut, or the status (reported where it is the mod's
            // mistake; bytes that are no Mii are not: they may come from the network).
            s32 recordOf(const LumaMod* pMod, const char* pWhere, const void* pData, u32 size, ::Mii::Character* pOut) {
                uint8_t record[LUMA_MII_RECORD_BYTES];
                if (pData == nullptr || size != LUMA_MII_RECORD_BYTES ||
                    sKernel->copy_in(pMod, record, pData, sizeof(record)) != LUMA_OK) {
                    return bad(pMod, pWhere, "data");
                }
                const NebulaHostServices* const pServices = nebula_host();
                if (pServices->mii_decode == nullptr) {
                    return LUMA_E_ABSENT;
                }
                *pOut = ::Mii::Character{};
                pServices->mii_decode(pServices->user, record, pOut);
                return ::Mii::isValid(*pOut) ? LUMA_OK : LUMA_E_FORMAT;
            }

            // A head of the Mii `pMiiGiven`, or (null) of the library's `pId`: the rest of attach_head and attach_head_bytes.
            s32 attach(const LumaMod* pMod, const char* pWhere, LumaActor actor, const char* pId, const ::Mii::Character* pMiiGiven,
                       const char* pJointGiven, const LumaPlace* pPlaceGiven, LumaMiiHead* pOut) {
                char joint[64];
                if (pJointGiven == nullptr || luma_text_in(sKernel, pMod, pJointGiven, joint) != LUMA_OK) {
                    return bad(pMod, pWhere, "joint");
                }
                LumaPlace place = {};
                if (pPlaceGiven != nullptr && !placeIn(pMod, pWhere, pPlaceGiven, &place)) {
                    return LUMA_E_ARGUMENT;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return bad(pMod, pWhere, "out");
                }
                LiveActor* const pHost = lumacore::liveActorOf(actor);
                if (pHost == nullptr || !lumacore::isA(lumacore::classOf(pHost), lumacore::kClassId< LiveActor >) || MR::isDead(pHost)) {
                    return bad(pMod, pWhere, "actor");
                }
                if (joint[0] != 0 && pHost->mModelManager == nullptr) {
                    return bad(pMod, pWhere, "actor");
                }
                ::Mii::Character mii;
                if (pMiiGiven != nullptr) {
                    mii = *pMiiGiven;
                }
                if ((pMiiGiven == nullptr && !miiOf(pId, &mii)) || (joint[0] != 0 && MR::getModelData(pHost)->findJoint(joint) < 0)) {
                    return LUMA_E_NOT_FOUND;
                }
                u32 open = 0;
                u32 slot = kMostHeads;
                for (u32 i = 0; i < kMostHeads; i++) {
                    if (sHeads[i].handle == 0) {
                        slot = slot == kMostHeads ? i : slot;
                    } else if (sHeads[i].mod == pMod) {
                        open++;
                    }
                }
                if (open >= LUMA_MII_HEADS_MOST || slot == kMostHeads) {
                    char most[16];
                    nebula_snprintf(most, sizeof(most), "%u", LUMA_MII_HEADS_MOST);
                    report(pMod, pWhere, 104u, most);
                    return LUMA_E_LIMIT;
                }
                if (sSlots[slot] == 0) {
                    sSlots[slot] = Frame::newSlot();
                }
                Entry& rEntry = sHeads[slot];
                rEntry = Entry();
                rEntry.handle = ++sNextHandle;
                rEntry.mod = pMod;
                rEntry.host = pHost;
                memcpy(rEntry.joint, joint, sizeof(rEntry.joint));
                restTurnUndone(pHost, joint, rEntry.upright);
                nebula_snprintf(rEntry.id, sizeof(rEntry.id), "%s", pId);  // "": a record's head, which the library never changes
                rEntry.place = place;
                rEntry.scale = 1.0f;
                rEntry.mii = mii;
                rEntry.generation = ::Mii::generation();
                rEntry.blinkIn = 90;
                rEntry.slot = sSlots[slot];
                rEntry.epoch = static_cast< u32 >(rEntry.handle);
                rEntry.shown = true;
                rEntry.blinks = true;
                rEntry.waiting = true;
                if (slot >= sHigh) {
                    sHigh = slot + 1;
                }
                if (sLive++ == 0 && sIdles == 0) {
                    sFacesBefore = ::Mii::faceTexturesAlive();
                }
                if (luma::modlog::facts()) {
                    char name[96];
                    luma::modlog::jsonString(name, sizeof(name), joint);
                    char json[200];
                    nebula_snprintf(json, sizeof(json), "{\"id\":\"%.16s\",\"joint\":%s}", rEntry.id, name);
                    fact("attach", rEntry.handle, json);
                }
                (void)luma_value_out(sKernel, pMod, pOut, rEntry.handle);
                return LUMA_OK;
            }

            int32_t svcAttachHead(const LumaMod* pMod, LumaActor actor, const char* pIdGiven, const char* pJointGiven,
                                  const LumaPlace* pPlaceGiven, LumaMiiHead* pOut) {
                const char* const pWhere = "mii.attach_head";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char id[64];
                if (pIdGiven == nullptr || luma_text_in(sKernel, pMod, pIdGiven, id) == LUMA_E_ARGUMENT) {
                    return bad(pMod, pWhere, "id");
                }
                return attach(pMod, pWhere, actor, id, nullptr, pJointGiven, pPlaceGiven, pOut);
            }

            int32_t svcAttachHeadBytes(const LumaMod* pMod, LumaActor actor, const void* pData, uint32_t size,
                                       const char* pJointGiven, const LumaPlace* pPlaceGiven, LumaMiiHead* pOut) {
                const char* const pWhere = "mii.attach_head_bytes";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                ::Mii::Character mii;
                if (const s32 status = recordOf(pMod, pWhere, pData, size, &mii); status != LUMA_OK) {
                    return status;
                }
                return attach(pMod, pWhere, actor, "", &mii, pJointGiven, pPlaceGiven, pOut);
            }

            int32_t svcExportBytes(const LumaMod* pMod, const char* pIdGiven, const void** ppData, uint64_t* pBytes) {
                const char* const pWhere = "mii.export_bytes";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char id[64];
                if (pIdGiven == nullptr || luma_text_in(sKernel, pMod, pIdGiven, id) == LUMA_E_ARGUMENT) {
                    return bad(pMod, pWhere, "id");
                }
                if (luma_out_ready(sKernel, pMod, ppData) != LUMA_OK) {
                    return bad(pMod, pWhere, "data");
                }
                if (luma_out_ready(sKernel, pMod, pBytes) != LUMA_OK) {
                    return bad(pMod, pWhere, "bytes");
                }
                ::Mii::Character mii;
                if (!miiOf(id, &mii)) {
                    return LUMA_E_NOT_FOUND;
                }
                const NebulaHostServices* const pServices = nebula_host();
                if (pServices->mii_encode == nullptr) {
                    return LUMA_E_ABSENT;
                }
                static uint8_t sRecord[LUMA_MII_RECORD_BYTES];  // the game thread's, until the next export
                pServices->mii_encode(pServices->user, &mii, sRecord);
                (void)luma_value_out(sKernel, pMod, ppData, static_cast< const void* >(sRecord));
                (void)luma_value_out(sKernel, pMod, pBytes, static_cast< uint64_t >(sizeof(sRecord)));
                return LUMA_OK;
            }

            int32_t svcIconBytes(const LumaMod* pMod, const void* pData, uint32_t size, LumaMiiExpression expression,
                                 LumaDrawTexture* pOut) {
                const char* const pWhere = "mii.icon_bytes";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 face = 0;
                memcpy(&face, &expression, sizeof(face));
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return bad(pMod, pWhere, "out");
                }
                if (face >= ::Mii::FaceCount) {
                    return bad(pMod, pWhere, "expr");
                }
                ::Mii::Character mii;
                if (const s32 status = recordOf(pMod, pWhere, pData, size, &mii); status != LUMA_OK) {
                    return status;
                }
                bool full = false;
                const GameTexture* const pPicture = NebulaMiiIcons::findOwned(mii, face, pMod, LUMA_MII_BYTE_ICONS_MOST, &full);
                if (pPicture == nullptr) {
                    return full ? LUMA_E_LIMIT : LUMA_E_NOT_FOUND;
                }
                LumaHandle handle = 0;
                const s32 status = luma::draw::borrowTexture(pMod, pWhere, pPicture, NebulaMiiIcons::cSide * 2,
                                                             NebulaMiiIcons::cSide * 2, &handle);
                if (status == LUMA_OK) {
                    (void)luma_value_out(sKernel, pMod, pOut, static_cast< LumaDrawTexture >(handle));
                }
                return status;
            }

            int32_t svcSetExpression(const LumaMod* pMod, LumaMiiHead head, LumaMiiExpression expression) {
                const char* const pWhere = "mii.set_expression";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 value = 0;
                memcpy(&value, &expression, sizeof(value));
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                if (value >= ::Mii::FaceCount) {
                    return bad(pMod, pWhere, "expr");
                }
                pEntry->expression = value;
                if (luma::modlog::facts()) {
                    char json[48];
                    nebula_snprintf(json, sizeof(json), "{\"expression\":%u}", value);
                    fact("expression", head, json);
                }
                return LUMA_OK;
            }

            int32_t svcSetFaceOverride(const LumaMod* pMod, LumaMiiHead head, const LumaMiiFaceOverride* pGiven) {
                const char* const pWhere = "mii.set_face_override";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                ::Mii::FaceChange change;
                if (pGiven != nullptr) {
                    if (!sized(pMod, pWhere, pGiven, static_cast< u32 >(sizeof(LumaMiiFaceOverride)), "face", "LumaMiiFaceOverride")) {
                        return LUMA_E_ARGUMENT;
                    }
                    LumaMiiFaceOverride face = {};
                    if (luma_struct_in(sKernel, pMod, pGiven, sizeof(face), &face) != LUMA_OK) {
                        return bad(pMod, pWhere, "face");
                    }
                    struct Range {
                        int32_t value, least, most;
                        const char* name;
                    };
                    const Range ranges[] = {
                        {face.eye_type, -1, 49, "eye_type"},
                        {face.eye_rotate_delta, -7, 7, "eye_rotate_delta"},
                        {face.eyebrow_type, -1, 23, "eyebrow_type"},
                        {face.eyebrow_y_delta, -15, 15, "eyebrow_y_delta"},
                        {face.eyebrow_rotate_delta, -11, 11, "eyebrow_rotate_delta"},
                        {face.mouth_type, -1, 24, "mouth_type"},
                        {face.mouth_scale_delta, -8, 8, "mouth_scale_delta"},
                    };
                    for (const Range& rRange : ranges) {
                        if (rRange.value < rRange.least || rRange.value > rRange.most) {
                            return bad(pMod, pWhere, rRange.name);
                        }
                    }
                    change.eyeType = static_cast< s8 >(face.eye_type);
                    change.eyeRotate = static_cast< s8 >(face.eye_rotate_delta);
                    change.eyebrowType = static_cast< s8 >(face.eyebrow_type);
                    change.eyebrowY = static_cast< s8 >(face.eyebrow_y_delta);
                    change.eyebrowRotate = static_cast< s8 >(face.eyebrow_rotate_delta);
                    change.mouthType = static_cast< s8 >(face.mouth_type);
                    change.mouthScale = static_cast< s8 >(face.mouth_scale_delta);
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                pEntry->change = change;
                if (luma::modlog::facts()) {
                    char json[160];
                    nebula_snprintf(json, sizeof(json), "{\"eye\":%d,\"eyebrow\":%d,\"mouth\":%d}", change.eyeType, change.eyebrowType,
                                    change.mouthType);
                    fact("override", head, json);
                }
                return LUMA_OK;
            }

            int32_t svcSetAutoBlink(const LumaMod* pMod, LumaMiiHead head, bool on) {
                const char* const pWhere = "mii.set_auto_blink";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                pEntry->blinks = on;
                pEntry->blinkLeft = 0;
                return LUMA_OK;
            }

            int32_t svcShow(const LumaMod* pMod, LumaMiiHead head, bool on) {
                const char* const pWhere = "mii.show";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                if (on && !pEntry->shown) {
                    pEntry->epoch += kMostHeads * 1024u;  // a new life: not blended from where it was hidden
                }
                pEntry->shown = on;
                return LUMA_OK;
            }

            int32_t svcSetPlace(const LumaMod* pMod, LumaMiiHead head, const LumaPlace* pGiven) {
                const char* const pWhere = "mii.set_place";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                LumaPlace place = {};
                if (!placeIn(pMod, pWhere, pGiven, &place)) {
                    return LUMA_E_ARGUMENT;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                pEntry->place = place;
                return LUMA_OK;
            }

            int32_t svcSetScale(const LumaMod* pMod, LumaMiiHead head, float scale) {
                const char* const pWhere = "mii.set_scale";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                if (!(scale > 0.0f && scale <= 100.0f)) {
                    return bad(pMod, pWhere, "scale");
                }
                pEntry->scale = scale;
                return LUMA_OK;
            }

            int32_t svcDetachHead(const LumaMod* pMod, LumaMiiHead head) {
                const char* const pWhere = "mii.detach_head";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                end(*pEntry, "detach", true);
                return LUMA_OK;
            }

            static_assert(static_cast< int >(LUMA_MII_PART_BEARD) == static_cast< int >(::Mii::Head::PartBeard) && static_cast< int >(LUMA_MII_PART_FACE) == static_cast< int >(::Mii::Head::PartFace) &&
                          static_cast< int >(LUMA_MII_PART_MASK) == static_cast< int >(::Mii::Head::PartMask) && static_cast< int >(LUMA_MII_PART_GLASSES) == static_cast< int >(::Mii::Head::PartGlasses) &&
                          static_cast< int >(LUMA_MII_PART_COUNT) == static_cast< int >(::Mii::Head::PartCount));

            // `part` of set_part_visible and set_part_look: from *pFrom up to *pTo, or false.
            bool partsOf(int32_t part, u32* pFrom, u32* pTo) {
                if (part < LUMA_MII_PART_ALL || part >= LUMA_MII_PART_COUNT) {
                    return false;
                }
                *pFrom = part == LUMA_MII_PART_ALL ? 0u : static_cast< u32 >(part);
                *pTo = part == LUMA_MII_PART_ALL ? static_cast< u32 >(LUMA_MII_PART_COUNT) : *pFrom + 1u;
                return true;
            }

            int32_t svcSetPartVisible(const LumaMod* pMod, LumaMiiHead head, int32_t part, bool visible) {
                const char* const pWhere = "mii.set_part_visible";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                u32 from = 0, to = 0;
                if (!partsOf(part, &from, &to)) {
                    return bad(pMod, pWhere, "part");
                }
                for (u32 i = from; i < to; i++) {
                    pEntry->looks[i].visible = visible;
                }
                return LUMA_OK;
            }

            int32_t svcSetPartLook(const LumaMod* pMod, LumaMiiHead head, int32_t part, const LumaMiiPartLook* pGiven) {
                const char* const pWhere = "mii.set_part_look";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                ::Mii::PartLook look;
                if (pGiven != nullptr) {
                    if (!sized(pMod, pWhere, pGiven, static_cast< u32 >(sizeof(LumaMiiPartLook)), "look", "LumaMiiPartLook")) {
                        return LUMA_E_ARGUMENT;
                    }
                    LumaMiiPartLook given = {};
                    if (luma_struct_in(sKernel, pMod, pGiven, sizeof(given), &given) != LUMA_OK) {
                        return bad(pMod, pWhere, "look");
                    }
                    u8 visible = 0;
                    memcpy(&visible, &given.visible, sizeof(visible));
                    look.visible = visible != 0;
                    memcpy(look.tint, given.tint, sizeof(look.tint));
                    look.tintMix = given.tint_mix;
                    memcpy(look.emissive, given.emissive, sizeof(look.emissive));
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                u32 from = 0, to = 0;
                if (!partsOf(part, &from, &to)) {
                    return bad(pMod, pWhere, "part");
                }
                if (!::Mii::lookValid(look)) {
                    return bad(pMod, pWhere, "look");
                }
                for (u32 i = from; i < to; i++) {
                    pEntry->looks[i] = look;
                }
                return LUMA_OK;
            }

            int32_t svcSetOpacity(const LumaMod* pMod, LumaMiiHead head, float opacity) {
                const char* const pWhere = "mii.set_opacity";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Entry* const pEntry = headOf(pMod, pWhere, head);
                if (pEntry == nullptr) {
                    return LUMA_E_HANDLE;
                }
                if (!::Mii::inUnit(opacity)) {
                    return bad(pMod, pWhere, "opacity");
                }
                pEntry->opacity = opacity;
                return LUMA_OK;
            }

            int64_t svcActiveSaveMii(const LumaMod* pMod, char* pBuf, uint64_t size) {
                const char* const pWhere = "mii.active_save_mii";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (pBuf == nullptr && size != 0) {
                    return bad(pMod, pWhere, "buf");
                }
                const UserFile* const pFile = luma::save::loadedFile();
                ::Mii::Id id = {};
                if (pFile == nullptr || !pFile->getMiiId(&id)) {
                    return LUMA_E_NOT_FOUND;
                }
                char text[17] = {};
                writeId(id, text);
                if (pBuf != nullptr) {
                    if (size < sizeof(text)) {
                        return LUMA_E_TOO_LARGE;
                    }
                    if (sKernel->copy_out(pMod, pBuf, text, sizeof(text)) != LUMA_OK) {
                        return bad(pMod, pWhere, "buf");
                    }
                }
                return sizeof(text) - 1;
            }

            s32 iconOf(const LumaMod* pMod, const char* pWhere, const char* pIdGiven, u32 face, LumaDrawTexture* pOut) {
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char id[64];
                if (pIdGiven == nullptr || luma_text_in(sKernel, pMod, pIdGiven, id) == LUMA_E_ARGUMENT) {
                    return bad(pMod, pWhere, "id");
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return bad(pMod, pWhere, "out");
                }
                if (face >= ::Mii::FaceCount) {
                    return bad(pMod, pWhere, "expr");
                }
                const GameTexture* const pPicture = NebulaMiiIcons::find(id, true, face);
                if (pPicture == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                LumaHandle handle = 0;
                const s32 status = luma::draw::borrowTexture(pMod, pWhere, pPicture, NebulaMiiIcons::cSide * 2,
                                                             NebulaMiiIcons::cSide * 2, &handle);
                if (status == LUMA_OK) {
                    (void)luma_value_out(sKernel, pMod, pOut, static_cast< LumaDrawTexture >(handle));
                }
                return status;
            }

            int32_t svcIcon(const LumaMod* pMod, const char* pId, LumaDrawTexture* pOut) {
                return iconOf(pMod, "mii.icon", pId, ::Mii::ExpressionNormal, pOut);
            }

            int32_t svcIconOf(const LumaMod* pMod, const char* pId, LumaMiiExpression expression, LumaDrawTexture* pOut) {
                u32 value = 0;
                memcpy(&value, &expression, sizeof(value));
                return iconOf(pMod, "mii.icon_of", pId, value, pOut);
            }

            // ---- The watch ----

            void deliverWatch(LumaEventNode* pNode) {
                for (Watch& rWatch : sWatches) {
                    if (&rWatch.node != pNode) {
                        continue;
                    }
                    rWatch.queued = false;
                    if (rWatch.fn == nullptr) {
                        return;
                    }
                    LumaEvent event = {};
                    event.size = sizeof(event);
                    event.kind = LUMA_MII_EVENT_CHANGED;
                    event.status = LUMA_OK;
                    event.value = miiCount();
                    (void)sKernel->call(rWatch.mod, LUMA_MII_NAME, rWatch.fn, rWatch.user, &event);
                    return;
                }
            }

            void dropWatch(LumaEventNode* pNode) {
                for (Watch& rWatch : sWatches) {
                    if (&rWatch.node == pNode) {
                        rWatch.queued = false;
                    }
                }
            }

            int32_t svcWatch(const LumaMod* pMod, LumaEventFn fn, void* pUser) {
                const char* const pWhere = "mii.watch";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast< const void* >(fn)) != 1) {
                    return bad(pMod, pWhere, "fn");
                }
                Watch* pWatch = nullptr;
                for (Watch& rWatch : sWatches) {
                    if (rWatch.mod == pMod) {
                        pWatch = &rWatch;
                        break;
                    }
                    if (pWatch == nullptr && rWatch.mod == nullptr && !rWatch.queued) {
                        pWatch = &rWatch;
                    }
                }
                if (pWatch == nullptr) {
                    report(pMod, pWhere, 104u, "64");
                    return LUMA_E_LIMIT;
                }
                if (pWatch->mod == nullptr && fn != nullptr) {
                    if (sWatching++ == 0 && sLive == 0) {
                        sGeneration = ::Mii::generation();
                    }
                    pWatch->mod = pMod;
                } else if (pWatch->mod != nullptr && fn == nullptr) {
                    pWatch->mod = nullptr;
                    sWatching--;
                }
                pWatch->fn = fn;
                pWatch->user = pUser;
                return LUMA_OK;
            }

            const LumaMiiService cTable = {
                {sizeof(LumaMiiService), LUMA_MII_MAJOR, LUMA_MII_MINOR},
                svcCount,
                svcAt,
                svcFind,
                svcAttachHead,
                svcSetExpression,
                svcSetFaceOverride,
                svcSetAutoBlink,
                svcShow,
                svcSetPlace,
                svcSetScale,
                svcDetachHead,
                svcIcon,
                svcIconOf,
                svcWatch,
                svcExportBytes,
                svcAttachHeadBytes,
                svcIconBytes,
                svcSetPartVisible,
                svcSetPartLook,
                svcSetOpacity,
                svcActiveSaveMii,
            };

            // ---- The provider ----

            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                NebulaMiiIcons::release(pMod);
                for (u32 i = 0; i < sHigh; i++) {
                    if (sHeads[i].handle != 0 && sHeads[i].mod == pMod) {
                        end(sHeads[i], "mod", true);
                    }
                }
                for (Watch& rWatch : sWatches) {
                    if (rWatch.mod == pMod) {
                        rWatch.mod = nullptr;
                        rWatch.fn = nullptr;
                        sWatching--;
                    }
                }
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_MII_NAME,
                &cTable.base,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                modGone,
                nullptr,
                registered,
            };

            // ---- The draw ----

            // The head's matrix in the world: the actor's joint (its turn and place; its size left out), the mod's place
            // in that space, then the mod's scale.
            void headMatrix(const Entry& rEntry, Mtx out) {
                const LiveActor* const pHost = rEntry.host;
                Mtx at;
                const MtxPtr pFrom = rEntry.joint[0] != 0 ? MR::getJointMtx(pHost, rEntry.joint) : pHost->getBaseMtx();
                if (pFrom != nullptr) {
                    NebulaMtxCopy(pFrom, at);
                    for (u32 c = 0; c < 3; c++) {
                        const f32 length = sqrtf(at[0][c] * at[0][c] + at[1][c] * at[1][c] + at[2][c] * at[2][c]);
                        for (u32 r = 0; length > 0.0f && r < 3; r++) {
                            at[r][c] /= length;
                        }
                    }
                } else {
                    MR::makeMtxTR(at, pHost->mPosition, pHost->mRotation);
                }
                if (rEntry.joint[0] != 0 && pFrom != nullptr) {
                    // The joint's movement from its rest pose, at the joint's place.
                    const f32 at0 = at[0][3], at1 = at[1][3], at2 = at[2][3];
                    NebulaMtxConcat(at, rEntry.upright, at);
                    at[0][3] = at0;
                    at[1][3] = at1;
                    at[2][3] = at2;
                }
                Mtx local;
                MR::makeMtxTR(local, Vec3f(rEntry.place.offset[0], rEntry.place.offset[1], rEntry.place.offset[2]),
                              Vec3f(rEntry.place.turn[0], rEntry.place.turn[1], rEntry.place.turn[2]));
                NebulaMtxConcat(at, local, out);
                for (u32 r = 0; r < 3; r++) {
                    for (u32 c = 0; c < 3; c++) {
                        out[r][c] *= rEntry.scale;
                    }
                }
            }

            bool drawable(const Entry& rEntry) {
                const LiveActor* const pHost = rEntry.host;
                return rEntry.shown && rEntry.head != nullptr && rEntry.head->isBuilt() && !MR::isDead(pHost) &&
                       !(MR::isClipped(pHost) && !pHost->mFlag.mIsDrawnClipped) && !MR::isHiddenModel(pHost);
            }

            // A head wholly behind the mirror is left out of its picture; the mirror's own near plane cuts the rest.
            const f32 cBehindMirror = -150.0f;

            // The head's place this frame, or false when it is not in this picture.
            bool place(const Entry& rEntry, bool mirror) {
                if (rEntry.handle == 0 || !drawable(rEntry)) {
                    return false;
                }
                Mtx world;
                headMatrix(rEntry, world);
                if (mirror && MR::getDistanceToMirror(Vec3f(world[0][3], world[1][3], world[2][3])) < cBehindMirror) {
                    return false;
                }
                rEntry.head->setMatrix(world);
                rEntry.head->setLooks(rEntry.looks, rEntry.opacity);
                return true;
            }

            void drawPass(const ::Mii::Style& rStyle, bool opaque, bool mirror, const bool* pPlaced) {
                for (u32 i = 0; i < sHigh; i++) {
                    if (!pPlaced[i]) {
                        continue;
                    }
                    const Entry& rEntry = sHeads[i];
                    MotionSignal::drawObject(rEntry.slot, rEntry.epoch);
                    // The mirror's numbers are its own, so a picture between two steps never pairs them with the scene's.
                    Frame::setPart(NEBULA_PART_MOD_MII + (opaque ? 0u : 16u) + (mirror ? 32u : 0u));
                    if (opaque) {
                        rEntry.head->drawOpa(rStyle);
                    } else {
                        rEntry.head->drawXlu(rStyle);
                    }
                }
            }

            // As MiiFacePartsHolder::draw lights the game's own.
            ::Mii::Style lit() {
                MR::loadLight(1);
                ::Mii::Style style = {};
                style.lightMask = MODEL_FILE_LIGHT0 | MODEL_FILE_LIGHT1;
                style.diffuse = MODEL_FILE_DIFFUSE_CLAMP;
                style.atten = MODEL_FILE_ATTEN_NONE;
                style.ambient = NebulaColor8{128, 128, 128, 128};
                style.material = NebulaColor8{165, 165, 165, 255};
                return style;
            }

            // The heads with a faded part, farthest first, each whole before the next.
            void drawFadedHeads(bool mirror) {
                u32 order[kMostHeads];
                f32 depth[kMostHeads];
                u32 count = 0;
                for (u32 i = 0; i < sHigh; i++) {
                    if (!place(sHeads[i], mirror) || !sHeads[i].head->isFaded()) {
                        continue;
                    }
                    Mtx world;
                    headMatrix(sHeads[i], world);
                    if (count == 0 && !mirror && !sInView) {
                        MR::loadViewMtx();
                        MR::loadProjectionMtx();
                    }
                    const f32(*view)[4] = ModelSys::mViewMtx;
                    const f32 at = view[2][0] * world[0][3] + view[2][1] * world[1][3] + view[2][2] * world[2][3] + view[2][3];
                    u32 j = count++;
                    for (; j > 0 && depth[j - 1] > at; j--) {
                        order[j] = order[j - 1];
                        depth[j] = depth[j - 1];
                    }
                    order[j] = i;
                    depth[j] = at;
                }
                if (count == 0) {
                    return;
                }
                ::Mii::Style solid = lit();
                solid.chain = ::Mii::ChainNpcOpa;
                solid.alphaTest = 0;
                ::Mii::Style drawn = solid;
                drawn.chain = ::Mii::ChainNpcXlu;
                for (u32 k = 0; k < count; k++) {
                    const Entry& rEntry = sHeads[order[k]];
                    MotionSignal::drawObject(rEntry.slot, rEntry.epoch);
                    Frame::setPart(NEBULA_PART_MOD_MII + 64u + (mirror ? 32u : 0u));
                    rEntry.head->drawFaded(solid, drawn);
                }
            }

            // Both passes under the camera of ModelSys::mViewMtx.
            void drawHeads(bool mirror) {
                bool placed[kMostHeads];
                bool any = false;
                for (u32 i = 0; i < sHigh; i++) {
                    placed[i] = place(sHeads[i], mirror);
                    any = any || placed[i];
                }
                if (mirror && !any) {
                    return;
                }
                ::Mii::Style style = lit();
                style.chain = ::Mii::ChainNpcOpa;
                style.alphaTest = 1;
                style.pass = PassStates::use(NEBULA_FACTOR_ONE, NEBULA_FACTOR_ZERO, 1, NEBULA_COMPARE_LEQUAL, 1, NEBULA_CULL_NONE, 1, 2);
                drawPass(style, true, mirror, placed);
                style.chain = ::Mii::ChainNpcXlu;
                style.alphaTest = 0;
                style.pass = PassStates::use(NEBULA_FACTOR_SRC_ALPHA, NEBULA_FACTOR_INV_SRC_ALPHA, 1, NEBULA_COMPARE_LEQUAL, 1, NEBULA_CULL_NONE, 1, 2);
                drawPass(style, false, mirror, placed);
            }
        }  // namespace

        void frame() {
            if (sDroppedCount != 0) {
                freeDropped();
            }
            if (sIdleDue && sLive == 0) {
                sIdleDue = false;
                const u64 used = sArena != nullptr ? sArena->bytesInUse() : 0;
                if (sIdles++ == 0) {
                    sFirstIdle = used;
                }
                char json[128];
                nebula_snprintf(json, sizeof(json), "{\"time\":%u,\"faces\":%u,\"left\":%d,\"in_use\":%llu,\"grown\":%lld}", sIdles, ::Mii::faceTexturesAlive(), static_cast< int >(::Mii::faceTexturesAlive()) - static_cast< int >(sFacesBefore), static_cast< unsigned long long >(used),
                                static_cast< long long >(used) - static_cast< long long >(sFirstIdle));
                luma::modlog::fact("mii.idle", json);
            }
            if (sLive == 0 && sWatching == 0) {
                return;
            }
            sStep++;
            const u32 generation = ::Mii::generation();
            const bool changed = generation != sGeneration;
            sGeneration = generation;
            for (u32 i = 0; i < sHigh; i++) {
                Entry& rEntry = sHeads[i];
                if (rEntry.handle == 0) {
                    continue;
                }
                if (MR::isDead(rEntry.host)) {
                    end(rEntry, "actor", true);
                    continue;
                }
                if (rEntry.generation != generation) {
                    rEntry.generation = generation;
                    ::Mii::Character mii;
                    // A head whose Mii is removed keeps its face.
                    if (miiOf(rEntry.id, &mii) && memcmp(&mii, &rEntry.mii, sizeof(mii)) != 0) {
                        rEntry.mii = mii;
                        rEntry.waiting = true;
                    }
                }
                if (rEntry.blinkLeft != 0) {
                    rEntry.blinkLeft--;
                } else if (rEntry.blinks && rEntry.blinkIn-- == 0) {
                    // Every one and a half to five seconds, shut for a tenth of one.
                    sSeed = sSeed * 1664525u + 1013904223u;
                    rEntry.blinkIn = 90u + (sSeed >> 16) % 210u;
                    rEntry.blinkLeft = 6;
                }
            }
            if (changed) {
                for (Watch& rWatch : sWatches) {
                    if (rWatch.mod != nullptr && !rWatch.queued) {
                        rWatch.node.mod = rWatch.mod;
                        rWatch.node.deliver = deliverWatch;
                        rWatch.node.drop = dropWatch;
                        rWatch.queued = sKernel->post(&rWatch.node) == LUMA_OK;
                    }
                }
            }
        }

        void prepare() {
            const u32 device = NebulaHost::option(NEBULA_OPTION_DEVICES_REMADE);
            const bool gone = device != sDevice;
            sDevice = device;
            if (sLive == 0) {
                return;
            }
            for (u32 i = 0; i < sHigh; i++) {
                Entry& rEntry = sHeads[i];
                if (rEntry.handle == 0 || MR::isDead(rEntry.host)) {
                    continue;
                }
                if (rEntry.waiting) {
                    build(rEntry);
                }
                if (rEntry.head == nullptr || !rEntry.head->isBuilt()) {
                    continue;
                }
                // The pictures went with the graphics device: the head's own are drawn again, the kept faces made again.
                if (gone) {
                    const NebulaArena::CurrentScope scope(NebulaArena::findFromRoot(rEntry.host));
                    rEntry.head->refreshPictures();
                    for (Face& rFace : rEntry.faces) {
                        dropPicture(rFace.texture);
                        rFace = Face{};
                    }
                }
                const ::Mii::Character face = shownFace(rEntry, rEntry.blinkLeft != 0);
                rEntry.head->setFaceTexture(faceKey(face) == rEntry.ownKey ? nullptr : textureOfFace(rEntry, face));
            }
        }

        void draw() {
            if (sLive == 0) {
                return;
            }
            drawHeads(false);
        }

        void drawMirror() {
            if (sLive == 0) {
                return;
            }
            drawHeads(true);
        }

        void drawFaded(bool view) {
            if (sLive == 0) {
                return;
            }
            sInView = view;
            drawFadedHeads(false);
        }

        void drawMirrorFaded() {
            if (sLive == 0) {
                return;
            }
            drawFadedHeads(true);
        }

        // ---- svc.state (LumaState.cpp) ----

        u64 stateMark() {
            return sNextHandle;
        }

        // Before the game's memory is put back: heads put on since `mark` come off.
        void stateRewinding(u64 mark) {
            for (u32 i = 0; i < sHigh; i++) {
                if (sHeads[i].handle > mark) {
                    end(sHeads[i], "restore", true);
                }
            }
        }

        void released(const void* pStart, const void* pEnd) {
            ::Mii::faceTexturesReleased(pStart, pEnd);
            // A new scene's arena holds other things: the first idle time is counted anew.
            if (sArena != nullptr && sArena->getStartAddr() >= pStart && sArena->getStartAddr() < pEnd) {
                sArena = nullptr;
                sIdleDue = false;
                sIdles = 0;
            }
            if (sLive == 0 && sDroppedCount == 0) {
                return;
            }
            const uintptr_t start = reinterpret_cast< uintptr_t >(pStart);
            const uintptr_t stop = reinterpret_cast< uintptr_t >(pEnd);
            u32 kept = 0;
            for (u32 i = 0; i < sDroppedCount; i++) {
                const uintptr_t at = reinterpret_cast< uintptr_t >(sDropped[i]);
                if (at < start || at >= stop) {
                    sDropped[kept++] = sDropped[i];
                }
            }
            sDroppedCount = kept;
            for (u32 i = 0; i < sHigh; i++) {
                Entry& rEntry = sHeads[i];
                const uintptr_t host = reinterpret_cast< uintptr_t >(rEntry.host);
                if (rEntry.handle != 0 && host >= start && host < stop) {
                    end(rEntry, "scene", false);
                }
            }
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }
    }  // namespace mii
}  // namespace luma
