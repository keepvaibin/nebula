#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/Screen/CounterLayoutController.hpp"
#include "Game/Screen/GameSceneLayoutHolder.hpp"
#include "Game/Screen/MarioMeter.hpp"
#include "Game/Screen/MarioSubMeter.hpp"
#include "Game/Screen/CoinCounter.hpp"
#include "Game/Screen/StarCounter.hpp"
#include "Game/Screen/StarPieceCounter.hpp"
#include "Game/Screen/PlayerLeft.hpp"
#include "Game/Screen/PurpleCoinCounter.hpp"
#include "Game/Screen/NoteCounter.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Ui/Picture.hpp"
#include "Game/Ui/TexMap.hpp"
#include "Game/Ui/Material.hpp"
#include "Game/System/LumaModEnum.hpp"
#include "Game/System/LumaTextPoints.hpp"
#include "Game/System/LumaGrowTable.hpp"

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Render/Clip.hpp"
#include "Game/Screen/NebulaMenuFocus.hpp"
#include "Game/Screen/NebulaPanelKeys.hpp"
#include "Game/Screen/NebulaSettingsMenu.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemFontHolder.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/InputButtons.hpp"
#include "Game/System/PlayerInput.hpp"
#include "Game/System/PlayerInputs.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaClock.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "Game/System/LumaDisplay.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/Ui/TextBox.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/NameObj/NameObjExecuteHolder.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <luma_modlog.h>
#include <luma_service_provider.h>
#include <luma_services.h>
#include <luma_ui.h>
#include <nebula_format.h>
#include <nebula_module.h>
#include <cstring>

// The ui service (docs/modding/reference/services/ui.md). Game thread throughout: the service's calls, the frame,
// the provider; NebulaArena::destroy is the scene end's, on the game thread as well.
//
// A screen is the game's own LayoutActor: made in the scene's arena (so it goes with the scene), connected as the game
// connects its HUD (or its pause menu's layouts), drawn by the game's layout drawer with the game's fonts and its 16:9
// widening. The scene's lists keep every actor they were given, so a closed screen's actor is dead and is used again
// for the same mod, layout and layer; the panes it found get back the visibility the layout gave them.
//
// No cost with no mod: frame() and released() are one load each while no screen was made.

namespace luma {
    namespace ui {
        namespace {
            const u32 cMissingLayoutCode = 570;
            const u32 cMissingPaneCode = 571;
            const u32 cTextCutCode = 572;
            const u32 cNotTextCode = 573;
            const u32 cNoSceneCode = 574;
            const u32 cNotUtf8Code = 575;
            const u32 cMissingAnimationCode = 576;
            const u32 cNoGlyphCode = 577;
            const u32 kMostBoxes = 32;              // text boxes one set_text reaches

            // A layout actor the service made: the game's LayoutActor, connected to the layer it was made for.
            class ScreenActor : public LayoutActor {
            public:
                // `starSelect`: connected to no scene list. The lists are the stage's, which does not run behind Star
                // Select, so Star Select moves and draws the screen itself (starSelectMovement and the two beside it).
                ScreenActor(const char* pLayout, u32 layer, bool modLayout, bool starSelect) : LayoutActor("LumaCore screen", true) {
                    if (!starSelect) {
                        if (layer == LUMA_UI_PAUSE) {
                            MR::connectToSceneLayoutOnPause(this);
                        } else {
                            MR::connectToSceneLayout(this);
                        }
                    }
                    // One animation layer on the root (ui.play). A mod's own layout keeps its text boxes as its cook made
                    // them (screens.md: `text`, and `length` where set_text cuts); the game's are set up as the game
                    // sets them (its code sets every box).
                    if (modLayout) {
                        initLayoutManagerKeepText(pLayout, 1);
                    } else {
                        initLayoutManager(pLayout, 1);
                    }
                }
            };

            struct Made {
                Made* next;           // every made screen, for reuse and release
                const LumaMod* mod;   // the mod it was made for (reused only for it)
                ScreenActor* actor;
                char* layout;         // the arena's copy
                u32 layer;
                bool busy;            // an open handle uses it
                bool own;             // the mod's own layout (its text boxes keep the length its cook gave)
                bool starSelect;      // made for Star Select, which moves and draws it: gone when that screen ends
            };

            // A screen's menu (ui 1.2): its rows' panes, which are on, the look each had, the focus, the row taken at the
            // last reading (-1 none).
            struct Menu {
                u32 count;
                Ui::Pane* panes[LUMA_UI_MENU_ROWS_MOST];
                bool on[LUMA_UI_MENU_ROWS_MOST];
                Vec2f scale[LUMA_UI_MENU_ROWS_MOST];
                u8 alpha[LUMA_UI_MENU_ROWS_MOST];
                s32 focus;
                s32 chosen;
            };

            struct Screen {
                LumaHandle handle;  // 0: a free slot
                const LumaMod* mod;
                Made* made;
                u32 frame;          // frames the frame has seen it
                bool reused;
                // The animation play started, until its end is given: who hears it, and whether it loops (no end).
                bool playing;
                bool loop;
                LumaEventFn fn;
                void* user;
                Menu menu;
                // For a save state put back (stateRewound): show's last ask (0 none, 1 shown, 2 hidden) and the
                // animation play loops.
                u8 shown;
                char loopName[64];
                u32 display;  // svc.display attach_ui: 1 + the output it shows on alone; 0: the main screen
            };

            // A LUMA_UI_EVENT_ANIMATION_END on its way: its own copy of what it says (its screen may end or be used
            // again meanwhile). Busy from its post to the start of its deliver, or its drop.
            struct End {
                LumaEventNode node;
                bool busy;
                LumaHandle screen;
                s32 status;
                LumaEventFn fn;
                void* user;
            };

            struct Pane {
                LumaHandle handle;  // 0: a free slot
                LumaHandle screen;
                const LumaMod* mod;
                Ui::Pane* pane;
                bool visible;       // as the layout gave it, given back when the screen closes
                // A row the mod shares with the game's menu focus (share_rows), whether it can be taken, and at the last
                // reading whether it had the highlight and was taken.
                bool shared;
                bool sharedOn;
                bool focused;
                bool chosen;
                // The animation play_pane started on this pane, until its end is given: who hears it, and whether it
                // loops (no end).
                bool playing;
                bool loop;
                LumaEventFn fn;
                void* user;
                // For a save state put back (stateLay, stateRewound): what set_visible, set_scale, set_position and
                // set_text asked last, and the animation play_pane loops.
                u8 asked;       // cAsked bits
                bool on;
                float scale[2];
                float at[2];
                char16_t* text;  // set_text's (malloc), or null
                char loopName[64];
                // set_pane_texture: the layout's picture and the mod's (the scene's arena), and the texture held.
                Ui::TexMap* own;
                Ui::TexMap* mine;
                const GameTexture* held;
            };
            enum : u8 { cAskedVisible = 1, cAskedScale = 2, cAskedPlace = 4 };

            const LumaServiceKernel* sKernel = nullptr;
            // Screens open, panes found and animation ends being given, across mods: as many as memory holds (N-3008);
            // game thread. Entries never move (the kernel holds the ends' nodes).
            luma::GrowTable<Screen> sScreens;
            u32 sHigh = 0;  // slots below are in use or were
            u32 sLive = 0;  // open handles
            luma::GrowTable<Pane> sPanes;
            u32 sPaneHigh = 0;
            LumaHandle sNextHandle = 0;
            Made* sMade = nullptr;  // in the scene's arena: as many as it holds
            luma::GrowTable<End> sEnds;
            // Star Select shows its screens (starSelectMovement). While it leaves they are still open, but not drawn and
            // take no input.
            bool sStarSelectShown = false;

            // A Star Select screen while Star Select does not show it.
            bool isUnseen(const Made& rMade) {
                return rMade.starSelect && !sStarSelectShown;
            }

            // ---- Calls ----

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1) {
                const char* args[2] = {pArg0, pArg1};
                u32 count = 0;
                while (count < 2 && args[count] != nullptr) {
                    count++;
                }
                sKernel->report(pMod, pWhere, code, args, count);
            }

            void say(const LumaMod* pMod, u32 code, const char* pRow, u32 column, const char* pName0, const char* pValue0,
                     const char* pName1, const char* pValue1) {
                LumaModLogEntry entry = {};
                entry.size = sizeof(entry);
                entry.source = LUMA_MODLOG_CONTENT;
                entry.level = LUMA_MODLOG_ERROR;
                entry.code = code;
                entry.mod = sKernel->mod_id(pMod);
                entry.file = "";
                entry.column = column;
                entry.names[0] = pName0;
                entry.values[0] = pValue0;
                entry.count = 1;
                if (pName1 != nullptr) {
                    entry.names[1] = pName1;
                    entry.values[1] = pValue1;
                    entry.count = 2;
                }
                (void)luma::modlog::add(entry, pRow);
            }

            // The first code point of pText that rFont has no glyph for, 0 when it draws them all (a surrogate pair is
            // one code point, asked of the font as itself: luma::text::firstMissing).
            u32 firstMissing(const Ui::Font& rFont, const char16_t* pText) {
                return luma::text::firstMissing(pText, [&rFont](u32 point) { return rFont.HasGlyph(static_cast< Ui::CharCode >(point)); });
            }

            // Ui.NoGlyph {pane, found, code}: the font's stand-in is drawn in its place. One entry a pane and character.
            void sayNoGlyph(const LumaMod* pMod, const char* pPane, u32 point) {
                char found[5] = {};
                luma::text::encodeUtf8(point, found);
                char code[12];
                nebula_snprintf(code, sizeof(code), "U+%04X", point);
                char column[96];
                nebula_snprintf(column, sizeof(column), "%s/%s", pPane, code);
                LumaModLogEntry entry = {};
                entry.size = sizeof(entry);
                entry.source = LUMA_MODLOG_CONTENT;
                entry.level = LUMA_MODLOG_ERROR;
                entry.code = cNoGlyphCode;
                entry.mod = sKernel->mod_id(pMod);
                entry.file = "";
                entry.column = MR::getHashCode(column);
                entry.names[0] = "pane";
                entry.values[0] = pPane;
                entry.names[1] = "found";
                entry.values[1] = found;
                entry.names[2] = "code";
                entry.values[2] = code;
                entry.count = 3;
                (void)luma::modlog::add(entry, "Ui.NoGlyph");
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
                    report(pMod, pWhere, 100u, nullptr, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            char* copyText(const char* pText) {
                const u32 length = static_cast< u32 >(strlen(pText));
                char* const pCopy = new char[length + 1];
                memcpy(pCopy, pText, length + 1);
                return pCopy;
            }

            // Where a screen opened now is shown. A stage that runs: its objects' arena and lists are there and it is
            // past its start. Star Select: the player sees it, and the call does not come from inside the load of the
            // stage behind it (a screen the stage's own objects open there would end with Star Select). Both need the
            // game's fonts to be the system archive's: before GameSystem::initAfterSystemArchiveLoaded the message font is
            // the one built into the program (ErrorMessageArchive's MessageFont26, without digits), and making the file
            // fonts deletes it: a layout made then keeps that font and its next draw goes through freed memory.
            enum Place : u8 { cNowhere, cStage, cStarSelect };
            Place placeNow() {
                const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                const GameSystemSceneController* const pController = pSystem->mSceneController;
                const GameSystemFontHolder* const pFonts = pSystem->mFontHolder;
                if (Arenas::scene() == nullptr || pController == nullptr || pFonts == nullptr || pFonts->mMessageFont == nullptr ||
                    pFonts->mEmbeddedMessageFont != nullptr) {
                    return cNowhere;
                }
                if (pController->isExistSceneObjHolder() && pController->isNerveNormal()) {
                    return cStage;
                }
                return pController->isStarSelectOnScreen() ? cStarSelect : cNowhere;
            }

            // drawsNow's passes (SceneExecutor, drawDisplayScreens).
            bool sOnlyScreens = false;  // the main screen's HUD pass with the game's HUD on a display: mods' screens alone
            bool sGiven = false;        // the screens given to a display are being drawn

            const Screen* screenWith(const LayoutActor* pActor) {
                for (u32 i = 0; i < sHigh; i++) {
                    const Screen& rScreen = sScreens.at(i);
                    if (rScreen.handle != 0 && rScreen.made != nullptr && rScreen.made->actor == pActor) {
                        return &rScreen;
                    }
                }
                return nullptr;
            }

            Screen* screenOf(const LumaMod* pMod, LumaHandle handle) {
                if (handle == 0) {
                    return nullptr;
                }
                for (u32 i = 0; i < sHigh; i++) {
                    if (sScreens.at(i).handle == handle) {
                        return sScreens.at(i).mod == pMod ? &sScreens.at(i) : nullptr;
                    }
                }
                return nullptr;
            }

            Pane* paneOf(const LumaMod* pMod, LumaHandle handle) {
                if (handle == 0) {
                    return nullptr;
                }
                for (u32 i = 0; i < sPaneHigh; i++) {
                    if (sPanes.at(i).handle == handle) {
                        return sPanes.at(i).mod == pMod ? &sPanes.at(i) : nullptr;
                    }
                }
                return nullptr;
            }

            // The text boxes a set_text reaches, as the game's MR::executeTextBoxRecursive walks them: the pane itself
            // when it holds text, then every text box under it, in the tree's order. At most `most`; returns the count.
            // A null `ppOut` counts them only.
            u32 textBoxes(Ui::Pane* pPane, Ui::TextBox** ppOut, u32 count, u32 most) {
                if (count < most) {
                    if (Ui::TextBox* const pBox = Ui::PaneCast< Ui::TextBox >(pPane); pBox != nullptr) {
                        if (ppOut != nullptr) {
                            ppOut[count] = pBox;
                        }
                        count++;
                    }
                }
                for (Ui::Pane* pChild : pPane->GetChildList()) {
                    if (count >= most) {
                        break;
                    }
                    count = textBoxes(pChild, ppOut, count, most);
                }
                return count;
            }

            // ---- Facts (harness only) ----

            void openFact(const Screen& rScreen) {
                char mod[160];
                char layout[300];
                luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rScreen.mod));
                luma::modlog::jsonString(layout, sizeof(layout), rScreen.made->layout);
                char json[640];
                nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"layout\":%s,\"layer\":\"%s\",\"reused\":%s%s}", mod, layout,
                                rScreen.made->layer == LUMA_UI_PAUSE ? "pause" : "hud", rScreen.reused ? "true" : "false",
                                rScreen.made->starSelect ? ",\"star_select\":true" : "");
                char key[48];
                nebula_snprintf(key, sizeof(key), "ui.open.%llu", static_cast< unsigned long long >(rScreen.handle));
                luma::modlog::fact(key, json);
            }

            void paneFact(const Pane& rPane, const char* pWhat) {
                char name[160];
                luma::modlog::jsonString(name, sizeof(name), rPane.pane->mName);
                char text[1200];
                text[0] = 0;
                Ui::TextBox* pFirst = nullptr;
                const u32 boxCount = textBoxes(rPane.pane, nullptr, 0, kMostBoxes);
                textBoxes(rPane.pane, &pFirst, 0, 1);
                if (const Ui::TextBox* const pText = pFirst; pText != nullptr) {
                    // The characters the pane holds (its tags left out), back to UTF-8 (the harness compares it with what
                    // the mod gave).
                    char utf8[1024];
                    u32 at = 0;
                    const TextRuns& rRuns = pText->GetTextRuns();
                    TextRunReader reader(rRuns, TextRunReader::end(rRuns));
                    u32 point = 0;
                    const MessageTagRecord* pTag = nullptr;
                    while (at + 5 < sizeof(utf8)) {
                        const TextRunReader::Item item = reader.Next(&point, &pTag);
                        if (item == TextRunReader::Item_Tag) {
                            continue;
                        }
                        if (item == TextRunReader::Item_End || point == 0) {
                            break;
                        }
                        if (point < 0x80u) {
                            utf8[at++] = static_cast< char >(point);
                        } else if (point < 0x800u) {
                            utf8[at++] = static_cast< char >(0xC0u | (point >> 6u));
                            utf8[at++] = static_cast< char >(0x80u | (point & 0x3Fu));
                        } else if (point < 0x10000u) {
                            utf8[at++] = static_cast< char >(0xE0u | (point >> 12u));
                            utf8[at++] = static_cast< char >(0x80u | ((point >> 6u) & 0x3Fu));
                            utf8[at++] = static_cast< char >(0x80u | (point & 0x3Fu));
                        } else {
                            utf8[at++] = static_cast< char >(0xF0u | (point >> 18u));
                            utf8[at++] = static_cast< char >(0x80u | ((point >> 12u) & 0x3Fu));
                            utf8[at++] = static_cast< char >(0x80u | ((point >> 6u) & 0x3Fu));
                            utf8[at++] = static_cast< char >(0x80u | (point & 0x3Fu));
                        }
                    }
                    utf8[at] = 0;
                    // ,"text":<quoted>,"boxes":N in one buffer: the quoted text leaves room for the count after it.
                    static const char kHead[] = ",\"text\":";
                    std::memcpy(text, kHead, sizeof(kHead));
                    const u32 head = sizeof(kHead) - 1u;
                    luma::modlog::jsonString(text + head, static_cast< u32 >(sizeof(text)) - head - 24u, utf8);
                    const u32 used = static_cast< u32 >(std::strlen(text));
                    nebula_snprintf(text + used, sizeof(text) - used, ",\"boxes\":%u", boxCount);
                }
                char json[1700];
                // The scale in thousandths (set_scale's; 1000 as the layout has it).
                const s32 scaleX = static_cast< s32 >(rPane.pane->mScale.x * 1000.0f + (rPane.pane->mScale.x < 0.0f ? -0.5f : 0.5f));
                const s32 scaleY = static_cast< s32 >(rPane.pane->mScale.y * 1000.0f + (rPane.pane->mScale.y < 0.0f ? -0.5f : 0.5f));
                // The place in layout units from the parent's origin (set_position's; the layout's own until set).
                nebula_snprintf(json, sizeof(json),
                                "{\"screen\":%llu,\"pane\":%s,\"kind\":%u,\"visible\":%s,\"scale_x\":%d,\"scale_y\":%d,\"x\":%.3f,"
                                "\"y\":%.3f%s}",
                                static_cast< unsigned long long >(rPane.screen), name, static_cast< u32 >(rPane.pane->mKind),
                                rPane.pane->IsVisible() ? "true" : "false", scaleX, scaleY,
                                static_cast< double >(rPane.pane->mTranslate.x), static_cast< double >(rPane.pane->mTranslate.y),
                                text);
                char key[48];
                nebula_snprintf(key, sizeof(key), "ui.%s.%llu", pWhat, static_cast< unsigned long long >(rPane.handle));
                luma::modlog::fact(key, json);
            }

            // ---- Animation ends ----

            void deliverEnd(LumaEventNode* pNode) {
                End* const pEnd = reinterpret_cast< End* >(pNode);
                const LumaMod* const pMod = pNode->mod;
                LumaEvent event = {};
                event.size = sizeof(event);
                event.kind = LUMA_UI_EVENT_ANIMATION_END;
                event.status = pEnd->status;
                event.handle = pEnd->screen;
                const LumaEventFn fn = pEnd->fn;
                void* const pUser = pEnd->user;
                pEnd->busy = false;  // free again before the mod's function, which may play again
                (void)sKernel->call(pMod, LUMA_UI_NAME, fn, pUser, &event);
            }

            void dropEnd(LumaEventNode* pNode) {
                reinterpret_cast< End* >(pNode)->busy = false;
            }

            // The screen's animation is over (`status`): its end posted when the mod asked for one.
            // An animation's end to fn, its event's handle `handle` (the screen's for play, the pane's for play_pane).
            void postEnd(const LumaMod* pMod, LumaHandle handle, s32 status, LumaEventFn fn, void* pUser) {
                if (fn == nullptr) {
                    return;
                }
                for (u32 i = 0; i <= sEnds.reserved(); i++) {
                    End* const pEnd = i < sEnds.reserved() ? &sEnds.at(i) : sEnds.reserve(i);
                    if (pEnd == nullptr) {
                        break;
                    }
                    End& rEnd = *pEnd;
                    if (rEnd.busy) {
                        continue;
                    }
                    rEnd.busy = true;
                    rEnd.node.mod = pMod;
                    rEnd.node.deliver = deliverEnd;
                    rEnd.node.drop = dropEnd;
                    rEnd.screen = handle;
                    rEnd.status = status;
                    rEnd.fn = fn;
                    rEnd.user = pUser;
                    if (sKernel->post(&rEnd.node) != LUMA_OK) {
                        rEnd.busy = false;  // the mod is gone: no one to tell
                    }
                    return;
                }
                nebula_log("ui: no memory for an animation end of %s; it is not given\n", sKernel->mod_id(pMod));
            }

            void finishPlay(Screen& rScreen, s32 status) {
                if (!rScreen.playing) {
                    return;
                }
                rScreen.playing = false;
                postEnd(rScreen.mod, rScreen.handle, status, rScreen.fn, rScreen.user);
            }

            // The pane's own animation is over (`status`).
            void finishPanePlay(Pane& rPane, s32 status) {
                if (!rPane.playing) {
                    return;
                }
                rPane.playing = false;
                postEnd(rPane.mod, rPane.handle, status, rPane.fn, rPane.user);
            }

            // ---- 1.5: toasts ----

            struct Waiting {
                const LumaMod* mod;  // null: a free entry
                u64 order;           // when it was asked
                toasts::Toast toast;
            };
            luma::GrowTable<Waiting> sWaiting;
            u32 sWaitingHigh = 0;
            u64 sToastOrder = 0;
            u32 sToastSerial = 0;
            toasts::Toast sOnScreen[toasts::cShown];
            const LumaMod* sLastServed = nullptr;
            s64 sToastNs = 0;

            void freeToast(toasts::Toast& rToast) {
                if (rToast.icon != nullptr) {
                    luma::draw::letGo(rToast.icon);
                    rToast.icon = nullptr;
                }
                rToast.mod = nullptr;
            }

            // How many of the mod's toasts wait or show.
            u32 toastsOf(const LumaMod* pMod) {
                u32 count = 0;
                for (u32 i = 0; i < sWaitingHigh; i++) {
                    count += sWaiting.at(i).mod == pMod ? 1u : 0u;
                }
                for (const toasts::Toast& rToast : sOnScreen) {
                    count += rToast.mod == pMod ? 1u : 0u;
                }
                return count;
            }

            // The next to show: the mods take turns, in the order of their ids, and each one's come oldest first.
            Waiting* nextToast() {
                const char* const pAfter = sLastServed != nullptr ? sKernel->mod_id(sLastServed) : nullptr;
                Waiting* pBest = nullptr;
                bool bestAfter = false;
                for (u32 i = 0; i < sWaitingHigh; i++) {
                    Waiting& rEntry = sWaiting.at(i);
                    if (rEntry.mod == nullptr) {
                        continue;
                    }
                    const bool after = pAfter == nullptr || strcmp(sKernel->mod_id(rEntry.mod), pAfter) > 0;
                    if (pBest == nullptr || (after && !bestAfter)) {
                        pBest = &rEntry;
                        bestAfter = after;
                        continue;
                    }
                    if (after != bestAfter) {
                        continue;
                    }
                    const s32 way = strcmp(sKernel->mod_id(rEntry.mod), sKernel->mod_id(pBest->mod));
                    if (way < 0 || (way == 0 && rEntry.order < pBest->order)) {
                        pBest = &rEntry;
                    }
                }
                return pBest;
            }

            // pText (UTF-8, already checked) as UTF-16 into pOut, at most `most` units, cut with an ellipsis.
            void toWide(const char* pText, char16_t* pOut, u32 most) {
                const unsigned char* p = reinterpret_cast< const unsigned char* >(pText);
                u32 at = 0;
                while (*p != 0) {
                    u32 point = *p++;
                    const u32 more = point >= 0xF0u ? 3u : point >= 0xE0u ? 2u : point >= 0xC0u ? 1u : 0u;
                    if (more != 0) {
                        point &= 0x3Fu >> more;
                        for (u32 i = 0; i < more && (*p & 0xC0u) == 0x80u; i++) {
                            point = (point << 6u) | (*p++ & 0x3Fu);
                        }
                    }
                    const u32 units = point >= 0x10000u ? 2u : 1u;
                    if (at + units > most) {
                        if (at == most) {
                            at--;
                        }
                        // Never half a pair before the ellipsis.
                        if (at > 0 && pOut[at - 1] >= 0xD800u && pOut[at - 1] < 0xDC00u) {
                            at--;
                        }
                        pOut[at++] = 0x2026;
                        break;
                    }
                    if (units == 2u) {
                        pOut[at++] = static_cast< char16_t >(0xD800u + ((point - 0x10000u) >> 10u));
                        pOut[at++] = static_cast< char16_t >(0xDC00u + ((point - 0x10000u) & 0x3FFu));
                    } else {
                        pOut[at++] = static_cast< char16_t >(point < 0x20u ? u' ' : point);
                    }
                }
                pOut[at] = 0;
            }

            // A text of the mod's into pOut (cap bytes). False: unreadable, not UTF-8 or longer than the room.
            bool toastText(const LumaMod* pMod, const char* pText, char* pOut, u32 cap) {
                if (sKernel->copy_text(pMod, pText, pOut, cap, nullptr) != LUMA_OK) {
                    return false;
                }
                const unsigned char* p = reinterpret_cast< const unsigned char* >(pOut);
                while (*p != 0) {
                    const u32 lead = *p++;
                    const u32 more = lead < 0x80u ? 0u : (lead & 0xE0u) == 0xC0u ? 1u : (lead & 0xF0u) == 0xE0u ? 2u
                                     : (lead & 0xF8u) == 0xF0u ? 3u : 4u;
                    if (more == 4u) {
                        return false;
                    }
                    for (u32 i = 0; i < more; i++) {
                        if ((*p & 0xC0u) != 0x80u) {
                            return false;
                        }
                        p++;
                    }
                }
                return true;
            }

            int32_t svcToast(const LumaMod* pMod, const char* pTitle, const char* pBody, LumaDrawTexture icon, float seconds) {
                const char* const pWhere = "ui.toast";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                static char title[1024];
                static char body[2048];
                if (pTitle == nullptr || !toastText(pMod, pTitle, title, sizeof(title)) || title[0] == 0) {
                    report(pMod, pWhere, 101u, "title", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                body[0] = 0;
                if (pBody != nullptr && !toastText(pMod, pBody, body, sizeof(body))) {
                    report(pMod, pWhere, 101u, "body", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (!(seconds >= 1.0f && seconds <= 15.0f)) {
                    report(pMod, pWhere, 101u, "seconds", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (toastsOf(pMod) >= LUMA_UI_TOASTS_MOST) {
                    return LUMA_E_LIMIT;
                }
                Waiting* pEntry = nullptr;
                for (u32 i = 0; i <= sWaiting.reserved() && pEntry == nullptr; i++) {
                    Waiting* const p = i < sWaiting.reserved() ? &sWaiting.at(i) : sWaiting.reserve(i);
                    if (p == nullptr) {
                        break;
                    }
                    if (p->mod == nullptr) {
                        pEntry = p;
                        sWaitingHigh = i + 1 > sWaitingHigh ? i + 1 : sWaitingHigh;
                    }
                }
                if (pEntry == nullptr) {
                    return LUMA_E_LIMIT;
                }
                const GameTexture* pIcon = nullptr;
                if (icon != 0) {
                    pIcon = luma::draw::hold(pMod, icon);
                    if (pIcon == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                }
                pEntry->mod = pMod;
                pEntry->order = ++sToastOrder;
                pEntry->toast = toasts::Toast();
                pEntry->toast.mod = pMod;
                toWide(title, pEntry->toast.title, LUMA_UI_TOAST_TITLE_MOST);
                toWide(body, pEntry->toast.body, LUMA_UI_TOAST_BODY_MOST);
                pEntry->toast.icon = pIcon;
                pEntry->toast.hold = seconds * 1000.0f;
                if (luma::modlog::facts()) {
                    char mod[160];
                    char text[1200];
                    luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(pMod));
                    luma::modlog::jsonString(text, sizeof(text), title);
                    char json[1500];
                    nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"title\":%s,\"waiting\":%u}", mod, text, toastsOf(pMod));
                    luma::modlog::fact("ui.toast", json);
                }
                return LUMA_OK;
            }

            void dropToasts(const LumaMod* pMod) {
                for (u32 i = 0; i < sWaitingHigh; i++) {
                    Waiting& rEntry = sWaiting.at(i);
                    if (rEntry.mod == pMod) {
                        freeToast(rEntry.toast);
                        rEntry.mod = nullptr;
                    }
                }
                for (toasts::Toast& rToast : sOnScreen) {
                    if (rToast.mod == pMod) {
                        freeToast(rToast);
                    }
                }
                if (sLastServed == pMod) {
                    sLastServed = nullptr;
                }
            }

            // ---- 1.5: the game's HUD parts ----

            struct HudHide {
                const LumaMod* mod;  // null: a free entry
                u32 parts;           // bit per LumaUiHudPart
            };
            luma::GrowTable<HudHide> sHudHides;
            u32 sHudHigh = 0;
            u32 sHudHidden = 0;  // every mod's together

            void gatherHud() {
                u32 parts = 0;
                for (u32 i = 0; i < sHudHigh; i++) {
                    parts |= sHudHides.at(i).mod != nullptr ? sHudHides.at(i).parts : 0u;
                }
                if (parts != sHudHidden) {
                    sHudHidden = parts;
                    if (luma::modlog::facts()) {
                        char json[32];
                        nebula_snprintf(json, sizeof(json), "{\"hidden\":%u}", parts);
                        luma::modlog::fact("ui.hud", json);
                    }
                }
            }

            int32_t svcSetVanillaHudVisible(const LumaMod* pMod, LumaUiHudPart part, bool on) {
                const char* const pWhere = "ui.set_vanilla_hud_visible";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (part > LUMA_UI_HUD_ALL) {
                    report(pMod, pWhere, 101u, "part", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                const u32 bits = part == LUMA_UI_HUD_ALL ? (1u << LUMA_UI_HUD_ALL) - 1u : 1u << part;
                HudHide* pEntry = nullptr;
                HudHide* pFree = nullptr;
                for (u32 i = 0; i < sHudHigh; i++) {
                    HudHide& rEntry = sHudHides.at(i);
                    if (rEntry.mod == pMod) {
                        pEntry = &rEntry;
                    } else if (rEntry.mod == nullptr) {
                        pFree = &rEntry;
                    }
                }
                if (pEntry == nullptr) {
                    if (on) {
                        return LUMA_OK;
                    }
                    pEntry = pFree;
                    if (pEntry == nullptr) {
                        pEntry = sHudHigh < sHudHides.reserved() ? &sHudHides.at(sHudHigh) : sHudHides.reserve(sHudHigh);
                        if (pEntry == nullptr) {
                            return LUMA_E_LIMIT;
                        }
                        sHudHigh++;
                    }
                    pEntry->mod = pMod;
                    pEntry->parts = 0;
                }
                pEntry->parts = on ? pEntry->parts & ~bits : pEntry->parts | bits;
                gatherHud();
                return LUMA_OK;
            }

            void dropHud(const LumaMod* pMod) {
                for (u32 i = 0; i < sHudHigh; i++) {
                    if (sHudHides.at(i).mod == pMod) {
                        sHudHides.at(i).mod = nullptr;
                    }
                }
                gatherHud();
            }

            // ---- 1.5: a picture pane's texture ----

            // The pane's own picture back, and the mod's let go.
            void restoreTexture(Pane& rPane, bool restore) {
                if (rPane.held == nullptr) {
                    return;
                }
                if (restore && rPane.own != nullptr) {
                    rPane.pane->GetMaterial()->SetTexture(0, *rPane.own);
                }
                luma::draw::letGo(rPane.held);
                rPane.held = nullptr;
            }

            int32_t svcSetPaneTexture(const LumaMod* pMod, LumaUiPane pane, LumaDrawTexture texture) {
                const char* const pWhere = "ui.set_pane_texture";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Pane* const pPane = paneOf(pMod, pane);
                if (pPane == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                Ui::Picture* const pPicture = Ui::PaneCast< Ui::Picture >(pPane->pane);
                if (pPicture == nullptr || pPicture->GetMaterial() == nullptr || pPicture->GetMaterial()->GetTextureNum() == 0) {
                    report(pMod, pWhere, 101u, "pane", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (texture == 0) {
                    restoreTexture(*pPane, true);
                    return LUMA_OK;
                }
                const GameTexture* const pTexture = luma::draw::hold(pMod, texture);
                if (pTexture == nullptr) {
                    report(pMod, pWhere, 101u, "texture", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (pPane->held == nullptr) {
                    // In the scene's arena, with the screen whose pane this is.
                    const NebulaArena::CurrentScope scope(Arenas::scene());
                    pPane->own = new Ui::TexMap(pPicture->GetMaterial()->GetTexture(0));
                    pPane->mine = new Ui::TexMap(pPicture->GetMaterial()->GetTexture(0));
                } else {
                    luma::draw::letGo(pPane->held);
                }
                pPane->held = pTexture;
                pPane->mine->Set(pTexture->site());
                pPicture->GetMaterial()->SetTexture(0, *pPane->mine);
                return LUMA_OK;
            }

            // ---- Ends ----

            void endPanes(LumaHandle screen, bool restore) {
                for (u32 i = 0; i < sPaneHigh; i++) {
                    Pane& rPane = sPanes.at(i);
                    if (rPane.handle == 0 || rPane.screen != screen) {
                        continue;
                    }
                    finishPanePlay(rPane, LUMA_E_CANCELLED);
                    if (restore) {
                        rPane.pane->SetVisible(rPane.visible);
                    }
                    restoreTexture(rPane, restore);
                    ::free(rPane.text);
                    rPane = Pane();
                }
                while (sPaneHigh > 0 && sPanes.at(sPaneHigh - 1).handle == 0) {
                    sPaneHigh--;
                }
            }

            // `stop`: the actor is still the scene's (close, the mod's end); else its memory is going (the scene's end).
            // The menu's rows given back their own look; the menu gone.
            void clearMenu(Menu& rMenu) {
                for (u32 i = 0; i < rMenu.count; i++) {
                    rMenu.panes[i]->mScale = rMenu.scale[i];
                    rMenu.panes[i]->SetAlphaByte(rMenu.alpha[i]);
                }
                rMenu.count = 0;
                rMenu.focus = -1;
                rMenu.chosen = -1;
            }

            // The rows drawn as the focus and on/off say.
            void lookMenu(const Menu& rMenu) {
                for (u32 i = 0; i < rMenu.count; i++) {
                    const f32 grow = static_cast< s32 >(i) == rMenu.focus ? 1.1f : 1.0f;
                    rMenu.panes[i]->mScale = Vec2f(rMenu.scale[i].x * grow, rMenu.scale[i].y * grow);
                    rMenu.panes[i]->SetAlphaByte(rMenu.on[i] ? rMenu.alpha[i] : static_cast< u8 >(rMenu.alpha[i] / 2u));
                }
            }

            // The next row that is on from `from` stepping `step` (wrapping); -1 when none is.
            s32 nextOn(const Menu& rMenu, s32 from, s32 step) {
                const s32 count = static_cast< s32 >(rMenu.count);
                for (s32 k = 1; k <= count; k++) {
                    const s32 i = ((from + step * k) % count + count) % count;
                    if (rMenu.on[i]) {
                        return i;
                    }
                }
                return -1;
            }

            void end(Screen& rScreen, const char* pWhy, bool stop) {
                clearMenu(rScreen.menu);
                if (luma::modlog::facts()) {
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "ui.end.%llu", static_cast< unsigned long long >(rScreen.handle));
                    char json[48];
                    nebula_snprintf(json, sizeof(json), "{\"why\":\"%s\"}", pWhy);
                    luma::modlog::fact(key, json);
                }
                finishPlay(rScreen, LUMA_E_CANCELLED);
                endPanes(rScreen.handle, stop);
                if (Made* const pMade = rScreen.made; pMade != nullptr && stop) {
                    MR::stopAnim(pMade->actor, 0);
                    if (!MR::isDead(pMade->actor)) {
                        pMade->actor->kill();
                    }
                    MR::showLayout(pMade->actor);
                    pMade->busy = false;
                }
                rScreen = Screen();
                sLive--;
                while (sHigh > 0 && sScreens.at(sHigh - 1).handle == 0) {
                    sHigh--;
                }
            }

            // UTF-8 to the pane's UTF-16, at most `most` units (a pair is never split). False: not UTF-8. *pCut: cut.
            bool toUtf16(const char* pText, char16_t* pOut, u32 most, bool* pCut) {
                u32 at = 0;
                *pCut = false;
                for (u32 i = 0; pText[i] != 0;) {
                    const u8 b = static_cast< u8 >(pText[i]);
                    u32 more = 0;
                    u32 point = b;
                    if (b >= 0xF0u && b <= 0xF4u) {
                        more = 3;
                        point = b & 0x07u;
                    } else if (b >= 0xE0u && b <= 0xEFu) {
                        more = 2;
                        point = b & 0x0Fu;
                    } else if (b >= 0xC2u && b <= 0xDFu) {
                        more = 1;
                        point = b & 0x1Fu;
                    } else if (b >= 0x80u) {
                        return false;
                    }
                    for (u32 k = 1; k <= more; k++) {
                        const u8 c = static_cast< u8 >(pText[i + k]);
                        if ((c & 0xC0u) != 0x80u) {
                            return false;  // a 0 ends it here as well: cut short
                        }
                        point = (point << 6u) | (c & 0x3Fu);
                    }
                    static const u32 cLeast[4] = {0u, 0x80u, 0x800u, 0x10000u};
                    if (point < cLeast[more] || (point >= 0xD800u && point <= 0xDFFFu) || point > 0x10FFFFu) {
                        return false;
                    }
                    i += more + 1;
                    const u32 units = point >= 0x10000u ? 2u : 1u;
                    if (*pCut || at + units > most) {
                        *pCut = true;
                        continue;  // the rest is still checked
                    }
                    if (units == 2u) {
                        pOut[at++] = static_cast< char16_t >(0xD800u + ((point - 0x10000u) >> 10u));
                        pOut[at++] = static_cast< char16_t >(0xDC00u + ((point - 0x10000u) & 0x3FFu));
                    } else {
                        pOut[at++] = static_cast< char16_t >(point);
                    }
                }
                pOut[at] = 0;
                return true;
            }

            // ---- The service ----

            int32_t svcOpen(const LumaMod* pMod, const char* pLayoutGiven, LumaUiLayer layer, LumaUiScreen* pOut) {
                const char* const pWhere = "ui.open";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's layout name and out through the kernel (M-029).
                char pLayoutText[1024];
                const char* const pLayout = pLayoutGiven != nullptr ? pLayoutText : nullptr;
                if (pLayoutGiven != nullptr && luma_text_in(sKernel, pMod, pLayoutGiven, pLayoutText) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "layout", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                const u32 placed = modEnum(layer);
                const char* const pWrong = pLayout == nullptr || pLayout[0] == 0                ? "layout"
                                           : placed > LUMA_UI_PAUSE                             ? "layer"
                                           : luma_out_ready(sKernel, pMod, pOut) != LUMA_OK     ? "out"
                                                                                                : nullptr;
                if (pWrong != nullptr) {
                    report(pMod, pWhere, 101u, pWrong, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                const Place place = placeNow();
                if (place == cNowhere) {
                    report(pMod, pWhere, cNoSceneCode, nullptr, nullptr);
                    return LUMA_E_BUSY;
                }
                u32 open = 0;
                u32 slot = sHigh;  // the first free slot, else a new one
                for (u32 i = 0; i < sHigh; i++) {
                    if (sScreens.at(i).handle == 0) {
                        if (slot == sHigh) {
                            slot = i;
                        }
                    } else if (sScreens.at(i).mod == pMod) {
                        open++;
                    }
                }
                if (open >= LUMA_UI_MOST_SCREENS) {
                    char text[16];
                    nebula_snprintf(text, sizeof(text), "%u", LUMA_UI_MOST_SCREENS);
                    report(pMod, pWhere, 104u, text, nullptr);
                    return LUMA_E_LIMIT;
                }
                if (sScreens.reserve(slot) == nullptr) {
                    return LUMA_E_MEMORY;
                }
                // The layout: the mod's cooked one or the game's, LayoutData/<layout>.arc in a store (references.md 4:
                // a screen has no placeholder; nothing is drawn).
                MR::FormattedName path;
                if (!MR::isExistLayoutArchive(pLayout) || !MR::makeLayoutArchiveFileNameFromPrefix(path, pLayout, false)) {
                    say(pMod, cMissingLayoutCode, "Ui.MissingLayout", MR::getHashCode(pLayout), "found", pLayout, nullptr, nullptr);
                    return LUMA_E_NOT_FOUND;
                }
                // A dead one of this mod's for this layout and layer, else a new one in the scene's arena.
                Made* pMade = nullptr;
                for (Made* p = sMade; p != nullptr; p = p->next) {
                    if (!p->busy && p->mod == pMod && p->layer == placed && p->starSelect == (place == cStarSelect) &&
                        strcmp(p->layout, pLayout) == 0) {
                        pMade = p;
                        break;
                    }
                }
                const bool reused = pMade != nullptr;
                if (pMade == nullptr) {
                    const NebulaArena::CurrentScope scope(Arenas::scene());
                    pMade = new Made();
                    if (pMade == nullptr) {
                        return LUMA_E_MEMORY;  // the scene's arena is full
                    }
                    pMade->mod = pMod;
                    pMade->layout = copyText(pLayout);
                    pMade->layer = placed;
                    // No game file at the path: a mod's own layout (one replacing the game's is the game's).
                    pMade->own = GameAssets::findGame(path.c_str()) < 0;
                    pMade->starSelect = place == cStarSelect;
                    pMade->actor = new ScreenActor(pMade->layout, placed, pMade->own, pMade->starSelect);
                    // Made after the scene's connecting, its connects are requests that run at the next movement
                    // run's start, which a stopped scene (the pause) never reaches: they run now, on either layer.
                    if (!pMade->starSelect) {
                        MR::connectNow(pMade->actor);
                    }
                    pMade->next = sMade;
                    sMade = pMade;
                }
                pMade->busy = true;
                MR::showLayout(pMade->actor);
                pMade->actor->appear();

                Screen& rScreen = sScreens.at(slot);
                rScreen = Screen();
                rScreen.handle = ++sNextHandle;
                rScreen.mod = pMod;
                rScreen.made = pMade;
                rScreen.reused = reused;
                if (slot >= sHigh) {
                    sHigh = slot + 1;
                }
                sLive++;
                if (luma::modlog::facts()) {
                    openFact(rScreen);
                }
                (void)luma_value_out(sKernel, pMod, pOut, rScreen.handle);
                return LUMA_OK;
            }

            int32_t svcPane(const LumaMod* pMod, LumaUiScreen screen, const char* pNameGiven, LumaUiPane* pOut) {
                const char* const pWhere = "ui.pane";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's pane name and out through the kernel (M-029).
                char pNameText[1024];
                const char* const pName = pNameGiven != nullptr ? pNameText : nullptr;
                if (pNameGiven != nullptr && luma_text_in(sKernel, pMod, pNameGiven, pNameText) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "name", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (pOut != nullptr && luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "out", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pName == nullptr || pName[0] == 0 || pOut == nullptr) {
                    report(pMod, pWhere, 101u, pOut == nullptr ? "out" : "name", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Ui::Pane* const pFound = pScreen->made->actor->getLayoutManager()->findPaneOrRoot(pName);
                if (pFound == nullptr || strcmp(pFound->mName, pName) != 0) {
                    char column[300];
                    nebula_snprintf(column, sizeof(column), "%s/%s", pScreen->made->layout, pName);
                    say(pMod, cMissingPaneCode, "Ui.MissingPane", MR::getHashCode(column), "layout", pScreen->made->layout, "found",
                        pName);
                    return LUMA_E_NOT_FOUND;
                }
                u32 slot = sPaneHigh;  // the first free slot, else a new one
                u32 found = 0;
                for (u32 i = 0; i < sPaneHigh; i++) {
                    if (sPanes.at(i).handle == 0) {
                        if (slot == sPaneHigh) {
                            slot = i;
                        }
                        continue;
                    }
                    if (sPanes.at(i).screen == screen && sPanes.at(i).pane == pFound) {
                        (void)luma_value_out(sKernel, pMod, pOut, sPanes.at(i).handle);
                        return LUMA_OK;
                    }
                    if (sPanes.at(i).mod == pMod) {
                        found++;
                    }
                }
                if (found >= LUMA_UI_MOST_PANES) {
                    char text[16];
                    nebula_snprintf(text, sizeof(text), "%u", LUMA_UI_MOST_PANES);
                    report(pMod, pWhere, 104u, text, nullptr);
                    return LUMA_E_LIMIT;
                }
                if (sPanes.reserve(slot) == nullptr) {
                    return LUMA_E_MEMORY;
                }
                Pane& rPane = sPanes.at(slot);
                rPane.handle = ++sNextHandle;
                rPane.screen = screen;
                rPane.mod = pMod;
                rPane.pane = pFound;
                rPane.visible = pFound->IsVisible();
                if (slot >= sPaneHigh) {
                    sPaneHigh = slot + 1;
                }
                if (luma::modlog::facts()) {
                    paneFact(rPane, "pane");
                }
                (void)luma_value_out(sKernel, pMod, pOut, rPane.handle);
                return LUMA_OK;
            }

            // A text into a pane's boxes, a box of a game layout grown to it.
            void putText(Ui::TextBox* const* ppBoxes, u32 count, const char16_t* pText, bool grows) {
                if (grows) {
                    u32 length = 0;
                    while (pText[length] != 0) {
                        length++;
                    }
                    for (u32 i = 0; i < count; i++) {
                        if (const u32 holds = ppBoxes[i]->GetTextRoom(); holds != 0 && length > holds) {
                            ppBoxes[i]->GrowTextRoom(length);
                        }
                    }
                }
                for (u32 i = 0; i < count; i++) {
                    ppBoxes[i]->SetString(pText);
                }
            }

            int32_t svcSetText(const LumaMod* pMod, LumaUiPane pane, const char* pTextGiven) {
                const char* const pWhere = "ui.set_text";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Pane* const pPane = paneOf(pMod, pane);
                if (pPane == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                Ui::TextBox* boxes[kMostBoxes];
                const u32 boxCount = textBoxes(pPane->pane, boxes, 0, kMostBoxes);
                if (boxCount == 0) {
                    report(pMod, pWhere, cNotTextCode, pPane->pane->mName, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                // The mod's text through the kernel (M-029): its first bytes, more than LUMA_UI_TEXT_MOST units' UTF-8
                // and the one after (toUtf16 reads no further), so a longer text is cut where it was.
                char textBytes[LUMA_UI_TEXT_MOST * 4u + 2u];
                const char* const pText = textBytes;
                if (const s32 copied = luma_text_in(sKernel, pMod, pTextGiven, textBytes);
                    copied != LUMA_OK && copied != LUMA_E_TOO_LARGE) {
                    report(pMod, pWhere, 101u, "text", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                // 1.0 promises LUMA_UI_TEXT_MOST units. Every box gets the same text, so the smallest room cuts it
                // (GetTextRoom: the units a box holds). A mod's own layout keeps its `length` as the cut; a game
                // layout's box that has room grows to the text, as the game's own setting does
                // (MR::setTextBoxMessageRecursive's GrowTextRoom), so its cut is LUMA_UI_TEXT_MOST.
                const Screen* const pScreen = screenOf(pMod, pPane->screen);
                const bool grows = pScreen != nullptr && pScreen->made != nullptr && !pScreen->made->own;
                u32 most = LUMA_UI_TEXT_MOST;
                for (u32 i = 0; i < boxCount; i++) {
                    const u32 holds = boxes[i]->GetTextRoom();
                    if (holds < most && !(grows && holds != 0)) {
                        most = holds;
                    }
                }
                char16_t text[LUMA_UI_TEXT_MOST + 1];
                bool cut = false;
                if (!toUtf16(pText, text, most, &cut)) {
                    report(pMod, pWhere, cNotUtf8Code, nullptr, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (cut) {
                    char limit[16];
                    nebula_snprintf(limit, sizeof(limit), "%u", most);
                    say(pMod, cTextCutCode, "Ui.TextCut", MR::getHashCode(pPane->pane->mName), "pane", pPane->pane->mName, "count",
                        limit);
                }
                putText(boxes, boxCount, text, grows);
                u32 length = 0;
                while (text[length] != 0) {
                    length++;
                }
                if (char16_t* const pKept = static_cast< char16_t* >(::realloc(pPane->text, (length + 1u) * sizeof(char16_t)));
                    pKept != nullptr) {
                    ::memcpy(pKept, text, (length + 1u) * sizeof(char16_t));
                    pPane->text = pKept;
                }
                // A character a box's font has no glyph for draws as the font's stand-in, often nothing (NumberFont has
                // no letters): the first such one is said for each font the boxes use.
                for (u32 i = 0; i < boxCount; i++) {
                    const Ui::Font* const pFont = boxes[i]->mpFont;
                    bool seen = pFont == nullptr;
                    for (u32 j = 0; j < i && !seen; j++) {
                        seen = boxes[j]->mpFont == pFont;
                    }
                    if (seen) {
                        continue;
                    }
                    if (const u32 point = firstMissing(*pFont, text); point != 0) {
                        sayNoGlyph(pMod, pPane->pane->mName, point);
                    }
                }
                if (luma::modlog::facts()) {
                    paneFact(*pPane, "text");
                }
                return LUMA_OK;
            }

            int32_t svcSetVisible(const LumaMod* pMod, LumaUiPane pane, bool on) {
                const char* const pWhere = "ui.set_visible";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Pane* const pPane = paneOf(pMod, pane);
                if (pPane == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                pPane->pane->SetVisible(on);
                pPane->asked |= cAskedVisible;
                pPane->on = on;
                if (luma::modlog::facts()) {
                    paneFact(*pPane, "visible");
                }
                return LUMA_OK;
            }

            int32_t svcShow(const LumaMod* pMod, LumaUiScreen screen, bool on) {
                const char* const pWhere = "ui.show";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (on) {
                    MR::showLayout(pScreen->made->actor);
                } else {
                    MR::hideLayout(pScreen->made->actor);
                }
                pScreen->shown = on ? 1 : 2;
                return LUMA_OK;
            }

            int32_t svcClose(const LumaMod* pMod, LumaUiScreen screen) {
                const char* const pWhere = "ui.close";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                end(*pScreen, "close", true);
                return LUMA_OK;
            }

            int32_t svcPlay(const LumaMod* pMod, LumaUiScreen screen, const char* pAnimationGiven, bool loop, LumaEventFn fn,
                            void* pUser) {
                const char* const pWhere = "ui.play";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's animation name and function through the kernel (M-029).
                char pAnimationText[1024];
                const char* const pAnimation = pAnimationGiven != nullptr ? pAnimationText : nullptr;
                if (pAnimationGiven != nullptr && luma_text_in(sKernel, pMod, pAnimationGiven, pAnimationText) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "animation", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast<const void*>(fn)) != 1) {
                    report(pMod, pWhere, 101u, "fn", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pAnimation == nullptr || pAnimation[0] == 0) {
                    report(pMod, pWhere, 101u, "animation", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                ScreenActor* const pActor = pScreen->made->actor;
                if (pActor->getLayoutManager()->getAnimTransform(pAnimation) == nullptr) {
                    char column[300];
                    nebula_snprintf(column, sizeof(column), "%s/%s", pScreen->made->layout, pAnimation);
                    say(pMod, cMissingAnimationCode, "Ui.MissingAnimation", MR::getHashCode(column), "layout",
                        pScreen->made->layout, "found", pAnimation);
                    return LUMA_E_NOT_FOUND;
                }
                finishPlay(*pScreen, LUMA_E_CANCELLED);
                // The root's control is the screen's: a play_pane on the root pane ends here as well.
                const Ui::Pane* const pRoot = pActor->getLayoutManager()->getPane(nullptr);
                for (u32 i = 0; i < sPaneHigh; i++) {
                    if (sPanes.at(i).handle != 0 && sPanes.at(i).screen == screen && sPanes.at(i).pane == pRoot) {
                        finishPanePlay(sPanes.at(i), LUMA_E_CANCELLED);
                    }
                }
                MR::startAnim(pActor, pAnimation, 0);
                // Once or looping as the mod asks, whatever the data says.
                MR::getAnimCtrl(pActor, 0)->setAttribute(loop ? FrameCtrl::EMode_LOOP : FrameCtrl::EMode_NONE);
                pScreen->playing = true;
                pScreen->loop = loop;
                // A looping animation is started again after a save state; a name too long to keep is not.
                const size_t played = ::strlen(pAnimation);
                pScreen->loopName[0] = '\0';
                if (loop && played < sizeof(pScreen->loopName)) {
                    ::memcpy(pScreen->loopName, pAnimation, played + 1);
                }
                pScreen->fn = fn;
                pScreen->user = pUser;
                if (luma::modlog::facts()) {
                    char name[160];
                    luma::modlog::jsonString(name, sizeof(name), pAnimation);
                    char json[256];
                    nebula_snprintf(json, sizeof(json), "{\"animation\":%s,\"loop\":%s,\"frames\":%d}", name,
                                    loop ? "true" : "false", static_cast< int >(MR::getAnimFrameMax(pActor, 0u)));
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "ui.play.%llu", static_cast< unsigned long long >(pScreen->handle));
                    luma::modlog::fact(key, json);
                }
                return LUMA_OK;
            }

            int32_t svcStop(const LumaMod* pMod, LumaUiScreen screen) {
                const char* const pWhere = "ui.stop";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pScreen->playing) {
                    MR::stopAnim(pScreen->made->actor, 0);
                    finishPlay(*pScreen, LUMA_E_CANCELLED);
                }
                return LUMA_OK;
            }

            int32_t svcAlive(const LumaMod* pMod, LumaUiScreen screen, bool* pOut) {
                const char* const pWhere = "ui.alive";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "out", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (screen == 0 || screen > sNextHandle) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                // A handle this run gave that is not an open screen of this mod (ended, or a pane's): false.
                (void)luma_value_out(sKernel, pMod, pOut, screenOf(pMod, screen) != nullptr);
                return LUMA_OK;
            }

            int32_t svcSetScale(const LumaMod* pMod, LumaUiPane pane, float x, float y) {
                const char* const pWhere = "ui.set_scale";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // NaN fails both comparisons; the infinities are past 64.
                if (!(x >= -64.0f && x <= 64.0f)) {
                    report(pMod, pWhere, 101u, "x", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (!(y >= -64.0f && y <= 64.0f)) {
                    report(pMod, pWhere, 101u, "y", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Pane* const pPane = paneOf(pMod, pane);
                if (pPane == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                // The pane's matrix is built again from its scale when it changes (Ui::Pane::CalculateMtx).
                pPane->pane->mScale = Vec2f(x, y);
                pPane->asked |= cAskedScale;
                pPane->scale[0] = x;
                pPane->scale[1] = y;
                if (luma::modlog::facts()) {
                    paneFact(*pPane, "scale");
                }
                return LUMA_OK;
            }

            int32_t svcSetPosition(const LumaMod* pMod, LumaUiPane pane, float x, float y) {
                const char* const pWhere = "ui.set_position";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // NaN fails both comparisons; the infinities are past 4096.
                if (!(x >= -4096.0f && x <= 4096.0f)) {
                    report(pMod, pWhere, 101u, "x", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (!(y >= -4096.0f && y <= 4096.0f)) {
                    report(pMod, pWhere, 101u, "y", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Pane* const pPane = paneOf(pMod, pane);
                if (pPane == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                // The translate the layout gave (and an animation's tracks write): replaced, its depth kept. The
                // pane's matrix is built again when it changes (Ui::Pane::CalculateMtxSelf).
                pPane->pane->mTranslate.x = x;
                pPane->pane->mTranslate.y = y;
                pPane->asked |= cAskedPlace;
                pPane->at[0] = x;
                pPane->at[1] = y;
                if (luma::modlog::facts()) {
                    paneFact(*pPane, "position");
                }
                return LUMA_OK;
            }

            int32_t svcMenuRows(const LumaMod* pMod, LumaUiScreen screen, const LumaUiMenuRow* pRowsGiven, uint32_t count) {
                const char* const pWhere = "ui.menu_rows";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's rows through the kernel (M-029).
                LumaUiMenuRow rows[LUMA_UI_MENU_ROWS_MOST];
                const LumaUiMenuRow* const pRows = rows;
                if (count > LUMA_UI_MENU_ROWS_MOST || (count != 0u && (pRowsGiven == nullptr ||
                                                                      sKernel->copy_in(pMod, rows, pRowsGiven,
                                                                                       count * sizeof(LumaUiMenuRow)) != LUMA_OK))) {
                    report(pMod, pWhere, 101u, count > LUMA_UI_MENU_ROWS_MOST ? "count" : "rows", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                Ui::Pane* found[LUMA_UI_MENU_ROWS_MOST];
                for (u32 i = 0; i < count; i++) {
                    const Pane* const pPane = paneOf(pMod, pRows[i].pane);
                    if (pPane == nullptr || pPane->screen != screen) {
                        report(pMod, pWhere, 102u, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    found[i] = pPane->pane;
                }
                Menu& rMenu = pScreen->menu;
                const s32 kept = rMenu.focus;
                clearMenu(rMenu);
                rMenu.count = count;
                for (u32 i = 0; i < count; i++) {
                    rMenu.panes[i] = found[i];
                    rMenu.on[i] = pRows[i].enabled;
                    rMenu.scale[i] = found[i]->mScale;
                    rMenu.alpha[i] = found[i]->GetAlphaByte();
                }
                // The focus stays on its row while that row is still on (rule 4), else the first row that is on.
                rMenu.focus = kept >= 0 && kept < static_cast< s32 >(count) && rMenu.on[kept] ? kept
                              : count != 0u                                                    ? nextOn(rMenu, -1, 1)
                                                                                               : -1;
                lookMenu(rMenu);
                return LUMA_OK;
            }

            int32_t svcMenuChosen(const LumaMod* pMod, LumaUiScreen screen, int32_t* pRow) {
                const char* const pWhere = "ui.menu_chosen";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pRow) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "row", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                const Screen* const pScreen = screenOf(pMod, screen);
                if (pScreen == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                const Menu& rMenu = pScreen->menu;
                (void)luma_value_out(sKernel, pMod, pRow, int32_t(rMenu.count != 0u ? rMenu.chosen : -1));
                return LUMA_OK;
            }

            int32_t svcShareRows(const LumaMod* pMod, const LumaUiMenuRow* pRowsGiven, uint32_t count) {
                const char* const pWhere = "ui.share_rows";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's rows through the kernel (M-029).
                LumaUiMenuRow rows[LUMA_UI_MENU_ROWS_MOST];
                const LumaUiMenuRow* const pRows = rows;
                if (count > LUMA_UI_MENU_ROWS_MOST || (count != 0u && (pRowsGiven == nullptr ||
                                                                      sKernel->copy_in(pMod, rows, pRowsGiven,
                                                                                       count * sizeof(LumaUiMenuRow)) != LUMA_OK))) {
                    report(pMod, pWhere, 101u, count > LUMA_UI_MENU_ROWS_MOST ? "count" : "rows", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Pane* found[LUMA_UI_MENU_ROWS_MOST];
                for (u32 i = 0; i < count; i++) {
                    found[i] = paneOf(pMod, pRows[i].pane);
                    if (found[i] == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                }
                // The mod's rows replaced: a row kept keeps its highlight and its taking until the next reading.
                for (u32 i = 0; i < sPaneHigh; i++) {
                    if (sPanes.at(i).handle != 0 && sPanes.at(i).mod == pMod) {
                        sPanes.at(i).shared = false;
                    }
                }
                for (u32 i = 0; i < count; i++) {
                    found[i]->shared = true;
                    found[i]->sharedOn = pRows[i].enabled;
                }
                for (u32 i = 0; i < sPaneHigh; i++) {
                    if (sPanes.at(i).handle != 0 && sPanes.at(i).mod == pMod && !sPanes.at(i).shared) {
                        sPanes.at(i).focused = false;
                        sPanes.at(i).chosen = false;
                    }
                }
                return LUMA_OK;
            }

            int32_t svcSharedFocus(const LumaMod* pMod, LumaUiPane* pFocused, LumaUiPane* pChosen) {
                const char* const pWhere = "ui.shared_focus";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                const bool focusedReady = luma_out_ready(sKernel, pMod, pFocused) == LUMA_OK;
                if (!focusedReady || luma_out_ready(sKernel, pMod, pChosen) != LUMA_OK) {
                    report(pMod, pWhere, 101u, !focusedReady ? "focused" : "chosen", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                LumaUiPane focused = 0;
                LumaUiPane chosen = 0;
                for (u32 i = 0; i < sPaneHigh; i++) {
                    const Pane& rPane = sPanes.at(i);
                    if (rPane.handle == 0 || rPane.mod != pMod || !rPane.shared) {
                        continue;
                    }
                    if (rPane.focused) {
                        focused = rPane.handle;
                    }
                    if (rPane.chosen) {
                        chosen = rPane.handle;
                    }
                }
                (void)luma_value_out(sKernel, pMod, pFocused, focused);
                (void)luma_value_out(sKernel, pMod, pChosen, chosen);
                return LUMA_OK;
            }

            int32_t svcPlayPane(const LumaMod* pMod, LumaUiScreen screen, LumaUiPane pane, const char* pAnimationGiven,
                                bool loop, LumaEventFn fn, void* pUser) {
                const char* const pWhere = "ui.play_pane";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's animation name and function through the kernel (M-029).
                char pAnimationText[1024];
                const char* const pAnimation = pAnimationGiven != nullptr ? pAnimationText : nullptr;
                if (pAnimationGiven != nullptr && luma_text_in(sKernel, pMod, pAnimationGiven, pAnimationText) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "animation", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast<const void*>(fn)) != 1) {
                    report(pMod, pWhere, 101u, "fn", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                Screen* const pScreen = screenOf(pMod, screen);
                Pane* const pPane = paneOf(pMod, pane);
                if (pScreen == nullptr || pPane == nullptr || pPane->screen != screen) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pAnimation == nullptr || pAnimation[0] == 0) {
                    report(pMod, pWhere, 101u, "animation", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                ScreenActor* const pActor = pScreen->made->actor;
                LayoutManager* const pManager = pActor->getLayoutManager();
                if (pManager->getAnimTransform(pAnimation) == nullptr) {
                    char column[300];
                    nebula_snprintf(column, sizeof(column), "%s/%s", pScreen->made->layout, pAnimation);
                    say(pMod, cMissingAnimationCode, "Ui.MissingAnimation", MR::getHashCode(column), "layout",
                        pScreen->made->layout, "found", pAnimation);
                    return LUMA_E_NOT_FOUND;
                }
                // The pane's own control, as ButtonPaneController makes one for its button: one animation layer, the
                // animation bound to the pane and the panes under it only. Found by the pane's name, the first of that
                // name in the tree's order, which is the pane `pane` found. The root's control is the screen's (play).
                const char* const pName = pPane->pane->mName;
                const bool root = pPane->pane == pManager->getPane(nullptr);
                if (root) {
                    finishPlay(*pScreen, LUMA_E_CANCELLED);
                } else {
                    MR::createAndAddPaneCtrl(pActor, pName, 1);
                }
                finishPanePlay(*pPane, LUMA_E_CANCELLED);
                MR::startPaneAnim(pActor, root ? nullptr : pName, pAnimation, 0);
                FrameCtrl* const pCtrl = MR::getPaneAnimCtrl(pActor, root ? nullptr : pName, 0);
                pCtrl->setAttribute(loop ? FrameCtrl::EMode_LOOP : FrameCtrl::EMode_NONE);
                pPane->playing = true;
                pPane->loop = loop;
                const size_t played = ::strlen(pAnimation);
                pPane->loopName[0] = '\0';
                if (loop && played < sizeof(pPane->loopName)) {
                    ::memcpy(pPane->loopName, pAnimation, played + 1);
                }
                pPane->fn = fn;
                pPane->user = pUser;
                if (luma::modlog::facts()) {
                    char name[160];
                    luma::modlog::jsonString(name, sizeof(name), pAnimation);
                    char json[256];
                    nebula_snprintf(json, sizeof(json), "{\"animation\":%s,\"loop\":%s,\"frames\":%d}", name,
                                    loop ? "true" : "false", static_cast< int >(pCtrl->getEnd()));
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "ui.play_pane.%llu", static_cast< unsigned long long >(pPane->handle));
                    luma::modlog::fact(key, json);
                }
                return LUMA_OK;
            }

            // ---- 1.4: corner panels and the title badge ----

            luma::GrowTable< panels::Panel > sPanelSlots;  // game thread; entries never move
            panels::Row sRowsRead[LUMA_UI_PANEL_ROWS_MOST];  // panel_rows reads here first (8 KiB: not on the stack)
            char sBadgeQuoted[4 * (LUMA_UI_BADGE_MOST + 1) * 6 + 3];
            char sBadgeJson[sizeof(sBadgeQuoted) + 48];
            u32 sPanelHigh = 0;
            u32 sPanelRevision = 0;

            // The badges set, oldest first: the newest shows; a mod's stop takes its own away.
            struct Badge {
                const LumaMod* mod;  // null: a free slot
                u32 order;           // when it was set (the newest shows)
                u32 colour;
                char16_t text[LUMA_UI_BADGE_MOST + 1];
            };
            luma::GrowTable< Badge > sBadges;
            u32 sBadgeHigh = 0;
            u32 sBadgeOrder = 0;
            u32 sBadgeRevision = 0;

            panels::Panel* panelOf(const LumaMod* pMod, LumaHandle handle) {
                for (u32 i = 0; i < sPanelHigh; i++) {
                    panels::Panel& rPanel = sPanelSlots.at(i);
                    if (handle != 0 && rPanel.handle == handle && rPanel.mod == pMod) {
                        return &rPanel;
                    }
                }
                return nullptr;
            }

            void panelFact(const panels::Panel& rPanel, const char* pState) {
                if (!luma::modlog::facts()) {
                    return;
                }
                char json[160];
                nebula_snprintf(json, sizeof(json), "{\"state\":\"%s\",\"corner\":%u,\"rows\":%u,\"on\":%s}", pState,
                                rPanel.corner, rPanel.rowCount, rPanel.on ? "true" : "false");
                char key[48];
                nebula_snprintf(key, sizeof(key), "ui.panel.%llu", static_cast< unsigned long long >(rPanel.handle));
                luma::modlog::fact(key, json);
            }

            void endPanel(panels::Panel& rPanel) {
                panelFact(rPanel, "closed");
                rPanel.handle = 0;
                rPanel.mod = nullptr;
                rPanel.rowCount = 0;
                sPanelRevision++;
            }

            int32_t svcPanelOpen(const LumaMod* pMod, LumaUiCorner corner, LumaUiPanel* pOut) {
                const char* const pWhere = "ui.panel_open";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "out", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                (void)luma_value_out(sKernel, pMod, pOut, LumaUiPanel{0});
                const u32 place = static_cast< u32 >(corner);
                if (place > LUMA_UI_BOTTOM_RIGHT) {
                    report(pMod, pWhere, 101u, "corner", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                u32 open = 0;
                panels::Panel* pFree = nullptr;
                u32 freeAt = sPanelHigh;
                for (u32 i = 0; i < sPanelHigh; i++) {
                    panels::Panel& rPanel = sPanelSlots.at(i);
                    if (rPanel.handle == 0) {
                        if (pFree == nullptr) {
                            pFree = &rPanel;
                            freeAt = i;
                        }
                        continue;
                    }
                    if (rPanel.mod == pMod) {
                        open++;
                        if (rPanel.corner == place) {
                            report(pMod, pWhere, 104u, "1", nullptr);  // Service.Limit: one panel a corner
                            return LUMA_E_LIMIT;
                        }
                    }
                }
                if (open >= LUMA_UI_PANELS_MOST) {
                    char most[8];
                    nebula_snprintf(most, sizeof(most), "%u", LUMA_UI_PANELS_MOST);
                    report(pMod, pWhere, 104u, most, nullptr);
                    return LUMA_E_LIMIT;
                }
                if (pFree == nullptr) {
                    pFree = sPanelSlots.reserve(sPanelHigh);
                    if (pFree == nullptr) {
                        return LUMA_E_MEMORY;
                    }
                    freeAt = sPanelHigh++;
                }
                (void)freeAt;
                memset(pFree, 0, sizeof(*pFree));
                pFree->handle = ++sNextHandle;
                pFree->mod = pMod;
                pFree->corner = place;
                pFree->order = sKernel->mod_order(pMod);
                pFree->on = true;
                pFree->fadeNs = 0;  // shown at once
                pFree->fadeFrom = 1.0f;
                sPanelRevision++;
                (void)luma_value_out(sKernel, pMod, pOut, pFree->handle);
                panelFact(*pFree, "open");
                return LUMA_OK;
            }

            // A keys string (NebulaPanelKeys.hpp): comma-separated items, each "key:<name>", "mouse:<button>",
            // "action:<option key>" or "action:<mod id>/<option key>".
            bool keysValid(const char* pKeys) {
                return NebulaPanelKeys::valid(pKeys);
            }

            // A mod's UTF-8 text read through the kernel into `pOut` (cut at `most` units, whole characters). False: not
            // UTF-8 or unreadable.
            bool panelText(const LumaMod* pMod, const char* pGiven, char16_t* pOut, u32 most) {
                pOut[0] = 0;
                if (pGiven == nullptr) {
                    return true;
                }
                char text[512];
                if (luma_text_in(sKernel, pMod, pGiven, text) != LUMA_OK) {
                    // Longer than the room: read the start (a label is cut on screen anyway).
                    if (sKernel->copy_in(pMod, text, pGiven, sizeof(text) - 1) != LUMA_OK) {
                        return false;
                    }
                    text[sizeof(text) - 1] = 0;
                    // Never half a character at the cut.
                    u32 end = sizeof(text) - 1;
                    while (end > 0 && (static_cast< u8 >(text[end - 1]) & 0xC0u) == 0x80u) {
                        end--;
                    }
                    if (end > 0 && static_cast< u8 >(text[end - 1]) >= 0xC0u) {
                        end--;
                    }
                    text[end] = 0;
                }
                bool cut = false;
                return toUtf16(text, pOut, most, &cut);
            }

            int32_t svcPanelRows(const LumaMod* pMod, LumaUiPanel panel, const LumaUiPanelRow* pRows, uint32_t count) {
                const char* const pWhere = "ui.panel_rows";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                panels::Panel* const pPanel = panelOf(pMod, panel);
                if (pPanel == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (count > LUMA_UI_PANEL_ROWS_MOST) {
                    report(pMod, pWhere, 101u, "count", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (count != 0 && pRows == nullptr) {
                    report(pMod, pWhere, 101u, "rows", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                // Read whole first: a refusal changes nothing.
                panels::Row* const sRead = sRowsRead;
                for (u32 i = 0; i < count; i++) {
                    LumaUiPanelRow row = {};
                    u32 size = 0;
                    if (luma_struct_size(sKernel, pMod, &pRows[i], &size) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "rows", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (size < sizeof(LumaUiPanelRow)) {
                        char found[12];
                        char least[12];
                        nebula_snprintf(found, sizeof(found), "%u", size);
                        nebula_snprintf(least, sizeof(least), "%u", static_cast< u32 >(sizeof(LumaUiPanelRow)));
                        const char* args[3] = {"LumaUiPanelRow", found, least};
                        sKernel->report(pMod, pWhere, 103u, args, 3);  // Service.StructSize
                        return LUMA_E_ARGUMENT;
                    }
                    if (luma_struct_in(sKernel, pMod, &pRows[i], size, &row) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "rows", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    const u32 kind = static_cast< u32 >(row.kind);
                    if (kind > LUMA_UI_ROW_TEXT) {
                        report(pMod, pWhere, 101u, "kind", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (!(row.fill == row.fill) || row.fill > 3.0e38f || row.fill < -3.0e38f) {
                        report(pMod, pWhere, 101u, "fill", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    panels::Row& rOut = sRead[i];
                    memset(&rOut, 0, sizeof(rOut));
                    rOut.kind = kind;
                    rOut.fill = row.fill < 0.0f ? 0.0f : row.fill > 1.0f ? 1.0f : row.fill;
                    rOut.accent = row.accent;
                    if (!panelText(pMod, row.label, rOut.label, panels::cLabelMost) ||
                        !panelText(pMod, row.value, rOut.value, panels::cValueMost)) {
                        report(pMod, pWhere, cNotUtf8Code, nullptr, nullptr);  // Ui.NotUtf8
                        return LUMA_E_ARGUMENT;
                    }
                    if (kind == LUMA_UI_ROW_KEYS) {
                        if (row.keys == nullptr || luma_text_in(sKernel, pMod, row.keys, rOut.keys) != LUMA_OK ||
                            !keysValid(rOut.keys)) {
                            report(pMod, pWhere, 101u, "keys", nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                    }
                }
                for (u32 i = 0; i < count; i++) {
                    pPanel->rows[i] = sRead[i];
                }
                pPanel->rowCount = count;
                pPanel->revision++;
                sPanelRevision++;
                panelFact(*pPanel, "rows");
                return LUMA_OK;
            }

            int32_t svcPanelVisible(const LumaMod* pMod, LumaUiPanel panel, bool on) {
                const char* const pWhere = "ui.panel_visible";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                panels::Panel* const pPanel = panelOf(pMod, panel);
                if (pPanel == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pPanel->on != on) {
                    // From where the fade is now: a call within a fade turns it back from there.
                    pPanel->fadeFrom = panels::alpha(*pPanel);
                    pPanel->fadeNs = NebulaClock::nowNs();
                    pPanel->on = on;
                    sPanelRevision++;
                }
                panelFact(*pPanel, "visible");
                return LUMA_OK;
            }

            int32_t svcPanelClose(const LumaMod* pMod, LumaUiPanel panel) {
                const char* const pWhere = "ui.panel_close";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                panels::Panel* const pPanel = panelOf(pMod, panel);
                if (pPanel == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                endPanel(*pPanel);
                return LUMA_OK;
            }

            void badgeFact() {
                if (!luma::modlog::facts()) {
                    return;
                }
                char16_t text[LUMA_UI_BADGE_MOST + 1];
                u32 colour = 0;
                const bool any = panels::badge(text, sizeof(text) / sizeof(text[0]), &colour);
                char utf8[4 * (LUMA_UI_BADGE_MOST + 1)];
                luma::modlog::toUtf8(utf8, sizeof(utf8), any ? text : u"");
                luma::modlog::jsonString(sBadgeQuoted, sizeof(sBadgeQuoted), utf8);
                nebula_snprintf(sBadgeJson, sizeof(sBadgeJson), "{\"suffix\":%s,\"colour\":%u}", sBadgeQuoted, colour);
                luma::modlog::fact("ui.badge", sBadgeJson);
            }

            void dropBadge(const LumaMod* pMod) {
                for (u32 i = 0; i < sBadgeHigh; i++) {
                    if (sBadges.at(i).mod == pMod) {
                        sBadges.at(i).mod = nullptr;
                        sBadgeRevision++;
                    }
                }
            }

            int32_t svcSetTitleBadge(const LumaMod* pMod, const char* pSuffixGiven, LumaColor colour) {
                const char* const pWhere = "ui.set_title_badge";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char suffix[4 * LUMA_UI_BADGE_MOST + 1];
                if (pSuffixGiven == nullptr || luma_text_in(sKernel, pMod, pSuffixGiven, suffix) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "suffix", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                char16_t text[LUMA_UI_BADGE_MOST + 2];
                bool cut = false;
                if (!toUtf16(suffix, text, LUMA_UI_BADGE_MOST + 1, &cut) || cut) {
                    report(pMod, pWhere, 101u, "suffix", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                u32 length = 0;
                for (; text[length] != 0; length++) {
                    if (text[length] < 0x20u || text[length] == 0x7Fu || text[length] == 0x2028u || text[length] == 0x2029u) {
                        report(pMod, pWhere, 101u, "suffix", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                }
                if (length > LUMA_UI_BADGE_MOST) {
                    report(pMod, pWhere, 101u, "suffix", nullptr);
                    return LUMA_E_ARGUMENT;
                }
                dropBadge(pMod);
                if (length != 0) {
                    Badge* pFree = nullptr;
                    for (u32 i = 0; i < sBadgeHigh && pFree == nullptr; i++) {
                        if (sBadges.at(i).mod == nullptr) {
                            pFree = &sBadges.at(i);
                        }
                    }
                    if (pFree == nullptr) {
                        pFree = sBadges.reserve(sBadgeHigh);
                        if (pFree == nullptr) {
                            return LUMA_E_MEMORY;
                        }
                        sBadgeHigh++;
                    }
                    pFree->mod = pMod;
                    pFree->order = ++sBadgeOrder;
                    pFree->colour = colour;
                    for (u32 i = 0; i <= length; i++) {
                        pFree->text[i] = text[i];
                    }
                }
                sBadgeRevision++;
                badgeFact();
                return LUMA_OK;
            }

            const LumaUiService cTable = {
                {sizeof(LumaUiService), LUMA_UI_MAJOR, LUMA_UI_MINOR},
                svcOpen,
                svcPane,
                svcSetText,
                svcSetVisible,
                svcShow,
                svcClose,
                svcPlay,
                svcStop,
                svcAlive,
                svcSetScale,
                svcMenuRows,
                svcMenuChosen,
                svcSetPosition,
                svcShareRows,
                svcSharedFocus,
                svcPlayPane,
                svcPanelOpen,
                svcPanelRows,
                svcPanelVisible,
                svcPanelClose,
                svcSetTitleBadge,
                svcToast,
                svcSetVanillaHudVisible,
                svcSetPaneTexture,
            };

            // The service's rows (services/registry.md 11: ui's block, 570-619).
            const LumaServiceRow cRows[] = {
                {cNotTextCode, "Ui.NotText", {"where", "pane", nullptr, nullptr}},
                {cNoSceneCode, "Ui.NoScene", {"where", nullptr, nullptr, nullptr}},
                {cNotUtf8Code, "Ui.NotUtf8", {"where", nullptr, nullptr, nullptr}},
            };

            // ---- The provider ----

            // The mod's stop (or its taking out): its screens stop drawing.
            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                dropToasts(pMod);
                dropHud(pMod);
                // Its panels go; its badge gives the line back to the one before it.
                for (u32 i = 0; i < sPanelHigh; i++) {
                    if (sPanelSlots.at(i).handle != 0 && sPanelSlots.at(i).mod == pMod) {
                        endPanel(sPanelSlots.at(i));
                    }
                }
                const u32 badgeWas = sBadgeRevision;
                dropBadge(pMod);
                if (sBadgeRevision != badgeWas) {
                    badgeFact();
                }
                for (u32 i = 0; i < sHigh; i++) {
                    if (sScreens.at(i).handle != 0 && sScreens.at(i).mod == pMod) {
                        end(sScreens.at(i), "mod", true);
                    }
                }
                // Its dead screens are no one's: another mod never reuses them, and the scene's end frees them.
                for (Made* p = sMade; p != nullptr; p = p->next) {
                    if (p->mod == pMod) {
                        p->mod = nullptr;
                    }
                }
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_UI_NAME,
                &cTable.base,
                nullptr,
                cRows,
                sizeof(cRows) / sizeof(cRows[0]),
                nullptr,
                nullptr,
                modGone,
                nullptr,
                registered,
            };

            // The newest shown screen with a menu, none while a host menu is open.
            Screen* topMenu() {
                Screen* pTop = nullptr;
                for (u32 i = 0; i < sHigh; i++) {
                    Screen& rScreen = sScreens.at(i);
                    if (rScreen.handle == 0 || rScreen.menu.count == 0u || rScreen.made == nullptr || rScreen.display != 0u) {
                        continue;
                    }
                    const LayoutActor* const pActor = rScreen.made->actor;
                    if (MR::isDead(pActor) || MR::isHiddenLayout(pActor) || isUnseen(*rScreen.made)) {
                        continue;
                    }
                    if (pTop == nullptr || rScreen.handle > pTop->handle) {
                        pTop = &rScreen;
                    }
                }
                return pTop == nullptr || NebulaSettingsMenu::isShown() ? nullptr : pTop;
            }

            // A screen given to a display (svc.display attach_ui) takes that display's mouse or first finger and nothing
            // else: the row under it is focused, a press takes it. Its rows' places are those of the display's shape.
            void givenMenus() {
                for (u32 i = 0; i < sHigh; i++) {
                    Screen& rScreen = sScreens.at(i);
                    if (rScreen.handle == 0 || rScreen.display == 0u || rScreen.menu.count == 0u || rScreen.made == nullptr) {
                        continue;
                    }
                    LayoutActor* const pActor = rScreen.made->actor;
                    f32 x = 0.0f;
                    f32 y = 0.0f;
                    bool pressed = false;
                    if (MR::isDead(pActor) || MR::isHiddenLayout(pActor) || isUnseen(*rScreen.made) ||
                        !luma::display::uiPointer(rScreen.display - 1u, &x, &y, &pressed)) {
                        continue;
                    }
                    Menu& rMenu = rScreen.menu;
                    LayoutManager* const pManager = pActor->getLayoutManager();
                    luma::display::shapeBegin(rScreen.display - 1u);
                    pManager->recalcForShape();
                    s32 under = -1;
                    for (u32 row = 0; row < rMenu.count && under < 0; row++) {
                        if (rMenu.panes[row]->IsVisible() && pManager->isPointing(rMenu.panes[row], Vec2f(x, y))) {
                            under = static_cast< s32 >(row);
                        }
                    }
                    luma::display::shapeEnd();
                    pManager->recalcForShape();
                    if (under >= 0 && rMenu.on[under]) {
                        if (rMenu.focus != under) {
                            rMenu.focus = under;
                            lookMenu(rMenu);
                        }
                        if (pressed) {
                            rMenu.chosen = under;
                        }
                    }
                }
            }

            // The newest shown screen with a menu takes the player's controls this frame: the
            // game's own reading after the bindings (its pad's press edges, its pointer and touch). Nothing while a
            // host menu is open. A row taken stays menu_chosen's until the next reading: this runs after the mods'
            // frame handlers (GameSystem: services::frameStart, then ui::frame), so the next frame's handlers, the
            // step's hooks between and the mods' tasks each see it once.
            void menuFrame() {
                for (u32 i = 0; i < sHigh; i++) {
                    sScreens.at(i).menu.chosen = -1;
                }
                givenMenus();
                Screen* const pTop = topMenu();
                if (pTop == nullptr) {
                    return;
                }
                Menu& rMenu = pTop->menu;
                const s32 was = rMenu.focus;
                if (MR::isPressedUp(PLAYER_1)) {
                    rMenu.focus = nextOn(rMenu, rMenu.focus < 0 ? 0 : rMenu.focus, -1);
                } else if (MR::isPressedDown(PLAYER_1)) {
                    rMenu.focus = nextOn(rMenu, rMenu.focus < 0 ? -1 : rMenu.focus, 1);
                }
                // The pointer on a row that is on focuses it; on a row that is off it does nothing (rule 2).
                bool pointedOff = false;
                for (u32 i = 0; i < rMenu.count; i++) {
                    if (rMenu.panes[i]->IsVisible() &&
                        MR::isStarPointerPointingPane(pTop->made->actor, rMenu.panes[i], rMenu.panes[i]->mName, PLAYER_1, true, "弱")) {
                        if (rMenu.on[i]) {
                            rMenu.focus = static_cast< s32 >(i);
                        } else {
                            pointedOff = true;
                        }
                        break;
                    }
                }
                if (rMenu.focus != was) {
                    lookMenu(rMenu);
                }
                // A on the focused row, once a press (rule 5); never while the pointer is on a row that is off (rule 2).
                if (MR::isPressedJump(PLAYER_1) && !pointedOff && rMenu.focus >= 0 && rMenu.on[rMenu.focus]) {
                    rMenu.chosen = rMenu.focus;
                }
                // The presses were this menu's: the game's menus under it and the player read none this frame (with
                // NebulaMenuFocus::cover, which GameSystem gave it before the menus' focus moved).
                MR::getPlayerInput(PLAYER_1)->mButton->takePresses();
            }

            // The screen's actor while it is open, shown and drawn this frame; else null.
            const LayoutActor* drawnActor(LumaHandle screen) {
                for (u32 i = 0; i < sHigh; i++) {
                    const Screen& rScreen = sScreens.at(i);
                    if (rScreen.handle != screen) {
                        continue;
                    }
                    const LayoutActor* const pActor = rScreen.made != nullptr ? rScreen.made->actor : nullptr;
                    if (pActor == nullptr || rScreen.display != 0u || MR::isDead(pActor) || MR::isHiddenLayout(pActor) ||
                        !MR::isExecuteDrawLayout(pActor) || isUnseen(*rScreen.made)) {
                        return nullptr;
                    }
                    return pActor;
                }
                return nullptr;
            }

            // The pane and every parent shown.
            bool isShownWithParents(const Ui::Pane* pPane) {
                for (; pPane != nullptr; pPane = pPane->mpParent) {
                    if (!pPane->IsVisible()) {
                        return false;
                    }
                }
                return true;
            }

            void shareFact(const Pane& rPane) {
                char name[160];
                luma::modlog::jsonString(name, sizeof(name), rPane.pane->mName);
                char json[256];
                nebula_snprintf(json, sizeof(json), "{\"screen\":%llu,\"pane\":%s,\"focused\":%s,\"chosen\":%s}",
                                static_cast< unsigned long long >(rPane.screen), name, rPane.focused ? "true" : "false",
                                rPane.chosen ? "true" : "false");
                char key[48];
                nebula_snprintf(key, sizeof(key), "ui.share.%llu", static_cast< unsigned long long >(rPane.handle));
                luma::modlog::fact(key, json);
            }

            // The mods' shared rows join the game's menu focus (share_rows): each row that is on, shown and drawn is
            // offered at its centre for the focus's next move (its update runs before the menus, the next frame), and
            // read here after this frame's move. The highlight is the pad's while it leads (NebulaMenuFocus::isActive),
            // else the pointer's; the game's decide press on the highlighted row takes it. No press is taken from the
            // game. Runs after menuFrame: while a mod's menu covers the game's, or a host menu is open, rows are still
            // offered (their places stay) but none is highlighted or taken.
            void shareFrame() {
                const bool still = NebulaSettingsMenu::isShown() || topMenu() != nullptr;
                const bool padLeads = NebulaMenuFocus::isActive();
                const bool decide = !still && MR::testPointerMenuPadDecideTrigger();
                bool pointed = false;  // the pointer highlights one row
                for (u32 i = 0; i < sPaneHigh; i++) {
                    Pane& rPane = sPanes.at(i);
                    if (rPane.handle == 0 || !rPane.shared) {
                        continue;
                    }
                    const bool wasFocused = rPane.focused;
                    const bool wasChosen = rPane.chosen;
                    rPane.focused = false;
                    rPane.chosen = false;
                    const LayoutActor* const pActor = rPane.sharedOn ? drawnActor(rPane.screen) : nullptr;
                    if (pActor != nullptr && isShownWithParents(rPane.pane)) {
                        // The key is the pane itself: one place in the focus however often it is offered.
                        NebulaMenuFocus::offerPane(rPane.pane, rPane.pane);
                        if (!still) {
                            if (padLeads) {
                                rPane.focused = NebulaMenuFocus::isTargetFocused(rPane.pane);
                            } else if (!pointed &&
                                       MR::isStarPointerPointingPane(pActor, rPane.pane, rPane.pane->mName, PLAYER_1, true, "弱")) {
                                rPane.focused = true;
                                pointed = true;
                            }
                            rPane.chosen = rPane.focused && decide;
                        }
                    }
                    if (luma::modlog::facts() && (rPane.focused != wasFocused || rPane.chosen != wasChosen)) {
                        shareFact(rPane);
                    }
                }
            }
        }  // namespace

        bool giveToDisplay(const LumaMod* pMod, LumaHandle screen, u32 display) {
            Screen* const pScreen = screenOf(pMod, screen);
            if (pScreen == nullptr) {
                return false;
            }
            pScreen->display = display;
            return true;
        }

        void displayGone(u32 output) {
            for (u32 i = 0; i < sHigh; i++) {
                Screen& rScreen = sScreens.at(i);
                if (rScreen.handle != 0 && rScreen.display == output + 1u) {
                    rScreen.display = 0;
                    rScreen.shown = 2;
                    if (rScreen.made != nullptr) {
                        MR::hideLayout(rScreen.made->actor);
                    }
                }
            }
        }

        void drawDisplayScreens(u32 output) {
            // The HUD layer's under the PAUSE layer's, and of one layer the older under the newer, as on the main screen.
            sGiven = true;
            for (u32 layer = 0; layer <= LUMA_UI_PAUSE; layer++) {
                LumaHandle last = 0;
                for (;;) {
                    const Screen* pNext = nullptr;
                    for (u32 i = 0; i < sHigh; i++) {
                        const Screen& rScreen = sScreens.at(i);
                        if (rScreen.display == output + 1u && rScreen.made != nullptr && rScreen.made->layer == layer &&
                            rScreen.handle > last && (pNext == nullptr || rScreen.handle < pNext->handle)) {
                            pNext = &rScreen;
                        }
                    }
                    if (pNext == nullptr) {
                        break;
                    }
                    last = pNext->handle;
                    const LayoutActor* const pActor = pNext->made->actor;
                    if (!MR::isDead(pActor) && !MR::isHiddenLayout(pActor) && !isUnseen(*pNext->made)) {
                        pActor->draw();
                    }
                }
            }
            sGiven = false;
        }

        void onlyScreens(bool on) {
            sOnlyScreens = on;
        }

        bool drawsNow(const LayoutActor* pActor) {
            if (sGiven || (sLive == 0 && !sOnlyScreens)) {
                return true;
            }
            const Screen* const pScreen = screenWith(pActor);
            if (luma::display::current() >= 0) {
                return pScreen == nullptr;
            }
            return pScreen != nullptr ? pScreen->display == 0u : !sOnlyScreens;
        }

        bool takesControls() {
            return sLive != 0 && topMenu() != nullptr;
        }

        // ---- Star Select (ScenarioSelectScene) ----

        namespace {
            // The open Star Select screens' actors of pFrom and those after it, oldest first (sMade is newest first),
            // as a stage's lists run them in the order they were connected. A null layer: both.
            template < typename F >
            void eachStarSelect(const Made* pFrom, const F& rRun) {
                if (pFrom != nullptr) {
                    eachStarSelect(pFrom->next, rRun);
                    if (pFrom->starSelect && pFrom->busy) {
                        rRun(*pFrom);
                    }
                }
            }

            // Star Select is over: its screens' handles end as a scene's do. Their memory goes later with the scene's
            // arena; taken off the list here, so the stage never uses one again.
            void endStarSelect() {
                for (u32 i = 0; i < sHigh; i++) {
                    Screen& rScreen = sScreens.at(i);
                    if (rScreen.handle != 0 && rScreen.made->starSelect) {
                        end(rScreen, "scene", false);
                    }
                }
                Made** ppLink = &sMade;
                while (*ppLink != nullptr) {
                    if ((*ppLink)->starSelect) {
                        *ppLink = (*ppLink)->next;
                    } else {
                        ppLink = &(*ppLink)->next;
                    }
                }
            }
        }  // namespace

        void starSelectMovement(bool up, bool shown) {
            sStarSelectShown = shown;
            if (sMade == nullptr) {
                return;
            }
            if (!up) {
                endStarSelect();
            } else if (shown) {
                eachStarSelect(sMade, [](const Made& rMade) { rMade.actor->movement(); });
            }
        }

        void starSelectCalcAnim() {
            if (sStarSelectShown) {
                eachStarSelect(sMade, [](const Made& rMade) { rMade.actor->calcAnim(); });
            }
        }

        void starSelectDraw(LumaUiLayer layer) {
            eachStarSelect(sMade, [layer](const Made& rMade) {
                if (rMade.layer == static_cast< u32 >(layer)) {
                    rMade.actor->draw();
                }
            });
        }

        void frame() {
            if (sLive == 0) {
                return;
            }
            menuFrame();
            shareFrame();
            // Animations played to their end (a loop never ends).
            for (u32 i = 0; i < sHigh; i++) {
                Screen& rScreen = sScreens.at(i);
                if (rScreen.handle != 0 && rScreen.playing && !rScreen.loop && MR::isAnimStopped(rScreen.made->actor, 0)) {
                    finishPlay(rScreen, LUMA_OK);
                }
            }
            for (u32 i = 0; i < sPaneHigh; i++) {
                Pane& rPane = sPanes.at(i);
                if (rPane.handle == 0 || !rPane.playing || rPane.loop) {
                    continue;
                }
                const Screen* const pScreen = screenOf(rPane.mod, rPane.screen);
                const LayoutActor* const pActor = pScreen != nullptr ? pScreen->made->actor : nullptr;
                if (pActor != nullptr) {
                    const bool root = rPane.pane == pActor->getLayoutManager()->getPane(nullptr);
                    if (MR::isPaneAnimStopped(pActor, root ? nullptr : rPane.pane->mName, 0)) {
                        finishPanePlay(rPane, LUMA_OK);
                    }
                }
            }
            if (!luma::modlog::facts()) {
                return;
            }
            for (u32 i = 0; i < sHigh; i++) {
                Screen& rScreen = sScreens.at(i);
                if (rScreen.handle == 0 || rScreen.frame >= 120u) {
                    continue;
                }
                // Whether the game draws it this frame (its layer runs, it is shown and alive): the picture's companion.
                const LayoutActor* const pActor = rScreen.made->actor;
                char json[96];
                nebula_snprintf(json, sizeof(json), "{\"alive\":%s,\"hidden\":%s,\"drawn\":%s}", MR::isDead(pActor) ? "false" : "true",
                                MR::isHiddenLayout(pActor) ? "true" : "false",
                                MR::isExecuteDrawLayout(pActor) &&
                                        (rScreen.made->starSelect ? sStarSelectShown : MR::isConnectToDrawTemporarily(pActor))
                                    ? "true"
                                    : "false");
                char key[48];
                nebula_snprintf(key, sizeof(key), "ui.screen.%llu", static_cast< unsigned long long >(rScreen.handle));
                luma::modlog::fact(key, json);
                rScreen.frame++;
            }
        }

        // ---- svc.state (LumaState.cpp) ----

        u64 stateMark() {
            return sNextHandle;
        }

        // Before the game's memory is put back: screens opened since `mark` close.
        void stateRewinding(u64 mark) {
            for (u32 i = 0; i < sHigh; i++) {
                Screen& rScreen = sScreens.at(i);
                if (rScreen.handle > mark) {
                    end(rScreen, "restore", true);
                }
            }
        }

        // Around a capture and a restore: what the mods changed of a layout and would not be undone by closing it (a
        // pane hidden, a menu's focused row grown) is off while the memory is copied or put back, so a screen closed
        // after the capture comes back as its layout made it. stateLay sets it again.
        void stateLift() {
            for (u32 i = 0; i < sPaneHigh; i++) {
                const Pane& rPane = sPanes.at(i);
                if (rPane.handle != 0 && (rPane.asked & cAskedVisible) != 0) {
                    rPane.pane->SetVisible(rPane.visible);
                }
                // set_pane_texture's: the layout's own picture while the memory is copied or put back.
                if (rPane.handle != 0 && rPane.held != nullptr && rPane.own != nullptr) {
                    rPane.pane->GetMaterial()->SetTexture(0, *rPane.own);
                }
            }
            for (u32 i = 0; i < sHigh; i++) {
                const Menu& rMenu = sScreens.at(i).menu;
                for (u32 row = 0; sScreens.at(i).handle != 0 && row < rMenu.count; row++) {
                    rMenu.panes[row]->mScale = rMenu.scale[row];
                    rMenu.panes[row]->SetAlphaByte(rMenu.alpha[row]);
                }
            }
        }

        void stateLay() {
            for (u32 i = 0; i < sPaneHigh; i++) {
                const Pane& rPane = sPanes.at(i);
                if (rPane.handle != 0 && (rPane.asked & cAskedVisible) != 0) {
                    rPane.pane->SetVisible(rPane.on);
                }
            }
            for (u32 i = 0; i < sPaneHigh; i++) {
                Pane& rPane = sPanes.at(i);
                if (rPane.handle == 0 || rPane.held == nullptr) {
                    continue;
                }
                if (rPane.own == nullptr) {
                    // Made since the capture that was put back: made again from the layout's picture.
                    const NebulaArena::CurrentScope scope(Arenas::scene());
                    const Ui::TexMap& rOwn = rPane.pane->GetMaterial()->GetTexture(0);
                    rPane.own = new Ui::TexMap(rOwn);
                    rPane.mine = new Ui::TexMap(rOwn);
                }
                rPane.mine->Set(rPane.held->site());
                rPane.pane->GetMaterial()->SetTexture(0, *rPane.mine);
            }
            for (u32 i = 0; i < sHigh; i++) {
                if (sScreens.at(i).handle != 0) {
                    lookMenu(sScreens.at(i).menu);
                }
            }
        }

        // After: each made screen is up exactly while an open handle uses it, and shows what its mod asked of it last.
        void stateRewound() {
            for (Made* pMade = sMade; pMade != nullptr; pMade = pMade->next) {
                bool used = false;
                for (u32 i = 0; i < sHigh; i++) {
                    used = used || (sScreens.at(i).handle != 0 && sScreens.at(i).made == pMade);
                }
                pMade->busy = used;
                if (used && MR::isDead(pMade->actor)) {
                    pMade->actor->appear();
                } else if (!used && !MR::isDead(pMade->actor)) {
                    pMade->actor->kill();
                    MR::showLayout(pMade->actor);
                }
            }
            for (u32 i = 0; i < sHigh; i++) {
                const Screen& rScreen = sScreens.at(i);
                if (rScreen.handle == 0) {
                    continue;
                }
                if (rScreen.shown == 1) {
                    MR::showLayout(rScreen.made->actor);
                } else if (rScreen.shown == 2) {
                    MR::hideLayout(rScreen.made->actor);
                }
                if (rScreen.playing && rScreen.loop && rScreen.loopName[0] != '\0') {
                    MR::startAnim(rScreen.made->actor, rScreen.loopName, 0);
                    MR::getAnimCtrl(rScreen.made->actor, 0)->setAttribute(FrameCtrl::EMode_LOOP);
                }
            }
            for (u32 i = 0; i < sPaneHigh; i++) {
                const Pane& rPane = sPanes.at(i);
                if (rPane.handle == 0) {
                    continue;
                }
                if (rPane.text != nullptr) {
                    Ui::TextBox* boxes[kMostBoxes];
                    const u32 count = textBoxes(rPane.pane, boxes, 0, kMostBoxes);
                    const Screen* const pScreen = screenOf(rPane.mod, rPane.screen);
                    putText(boxes, count, rPane.text, pScreen != nullptr && !pScreen->made->own);
                }
                if ((rPane.asked & cAskedScale) != 0) {
                    rPane.pane->mScale = Vec2f(rPane.scale[0], rPane.scale[1]);
                }
                if ((rPane.asked & cAskedPlace) != 0) {
                    rPane.pane->mTranslate.x = rPane.at[0];
                    rPane.pane->mTranslate.y = rPane.at[1];
                }
                const Screen* const pScreen = screenOf(rPane.mod, rPane.screen);
                if (rPane.playing && rPane.loop && rPane.loopName[0] != '\0' && pScreen != nullptr) {
                    LayoutActor* const pActor = pScreen->made->actor;
                    const bool root = rPane.pane == pActor->getLayoutManager()->getPane(nullptr);
                    if (!root) {
                        MR::createAndAddPaneCtrl(pActor, rPane.pane->mName, 1);
                    }
                    MR::startPaneAnim(pActor, root ? nullptr : rPane.pane->mName, rPane.loopName, 0);
                    MR::getPaneAnimCtrl(pActor, root ? nullptr : rPane.pane->mName, 0)->setAttribute(FrameCtrl::EMode_LOOP);
                }
            }
        }

        void released(const void* pStart, const void* pEnd) {
            if (sMade == nullptr) {
                return;
            }
            const auto inRange = [pStart, pEnd](const void* p) {
                return static_cast< const char* >(p) >= static_cast< const char* >(pStart) &&
                       static_cast< const char* >(p) < static_cast< const char* >(pEnd);
            };
            for (u32 i = 0; i < sHigh; i++) {
                Screen& rScreen = sScreens.at(i);
                if (rScreen.handle != 0 && inRange(rScreen.made)) {
                    end(rScreen, "scene", false);
                }
            }
            // A pane's two pictures whose memory goes (made since a capture): made again by stateLay.
            for (u32 i = 0; i < sPaneHigh; i++) {
                Pane& rPane = sPanes.at(i);
                if (rPane.handle != 0 && rPane.own != nullptr && inRange(rPane.own)) {
                    rPane.own = nullptr;
                    rPane.mine = nullptr;
                }
            }
            Made** ppLink = &sMade;
            while (*ppLink != nullptr) {
                Made* const pMade = *ppLink;
                if (inRange(pMade)) {
                    *ppLink = pMade->next;
                } else {
                    ppLink = &pMade->next;
                }
            }
        }

        namespace toasts {
            const Toast& at(s32 i) {
                return sOnScreen[i];
            }

            void hold(s32 i, bool held) {
                sOnScreen[i].held = held;
            }

            s32 step() {
                const s64 now = NebulaClock::nowNs();
                // At most a tenth of a second a step: a toast waits out a load or a stall, it is not skipped.
                f32 ms = sToastNs == 0 ? 0.0f : static_cast< f32 >(now - sToastNs) / 1000000.0f;
                ms = ms < 0.0f ? 0.0f : ms > 100.0f ? 100.0f : ms;
                sToastNs = now;
                for (Toast& rToast : sOnScreen) {
                    if (rToast.mod != nullptr && !rToast.held) {
                        rToast.ms += ms;
                        if (rToast.ms >= cInMs + rToast.hold + cOutMs) {
                            freeToast(rToast);
                        }
                    }
                }
                // The places are kept packed from the top; a waiting toast takes the first free one.
                s32 used = 0;
                for (s32 i = 0; i < cShown; i++) {
                    if (sOnScreen[i].mod != nullptr) {
                        if (used != i) {
                            sOnScreen[used] = sOnScreen[i];
                            sOnScreen[i].mod = nullptr;
                            sOnScreen[i].icon = nullptr;
                        }
                        used++;
                    }
                }
                while (used < cShown) {
                    Waiting* const pNext = nextToast();
                    if (pNext == nullptr) {
                        break;
                    }
                    sOnScreen[used] = pNext->toast;
                    sOnScreen[used].held = false;
                    sOnScreen[used].serial = ++sToastSerial;
                    sLastServed = pNext->mod;
                    pNext->mod = nullptr;
                    if (luma::modlog::facts()) {
                        char mod[160];
                        char title[512];
                        char utf8[400];
                        luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(sOnScreen[used].mod));
                        luma::modlog::toUtf8(utf8, sizeof(utf8), sOnScreen[used].title);
                        luma::modlog::jsonString(title, sizeof(title), utf8);
                        char json[720];
                        nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"title\":%s,\"place\":%d}", mod, title, used);
                        luma::modlog::fact("ui.toast_shown", json);
                    }
                    used++;
                }
                if (used == 0) {
                    sToastNs = 0;
                }
                return used;
            }
        }

        void paintHeld() {
            for (u32 i = 0; i < sPaneHigh; i++) {
                Pane& rPane = sPanes.at(i);
                if (rPane.handle != 0 && rPane.held != nullptr && rPane.mine != nullptr) {
                    rPane.pane->GetMaterial()->SetTexture(0, *rPane.mine);
                }
            }
        }

        bool hudHidden(const LayoutActor* pActor) {
            const u32 parts = sHudHidden;
            if (parts == 0 || !MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder)) {
                return false;
            }
            const GameSceneLayoutHolder* const pHolder = MR::getGameSceneLayoutHolder();
            const CounterLayoutController* const pCounters = pHolder->mCounterLayoutCtrl;
            const MarioMeter* const pHealth = pHolder->mMarioMeter;
            const MarioSubMeter* const pSub = pHolder->mMarioSubMeter;
            // Each part's layouts: the health wheel and the sub meter are made of more than one.
            const struct {
                u32 mPart;
                const LayoutActor* mActor;
            } cParts[] = {
                {LUMA_UI_HUD_HEALTH, pHealth != nullptr ? reinterpret_cast< const LayoutActor* >(pHealth->mHitPointMeter) : nullptr},
                {LUMA_UI_HUD_HEALTH, pHealth != nullptr ? reinterpret_cast< const LayoutActor* >(pHealth->mSuddenDeathMeter) : nullptr},
                {LUMA_UI_HUD_AIR, pSub != nullptr ? reinterpret_cast< const LayoutActor* >(pSub->mFlyMeter) : nullptr},
                {LUMA_UI_HUD_AIR, pSub != nullptr ? reinterpret_cast< const LayoutActor* >(pSub->mAirMeter) : nullptr},
                {LUMA_UI_HUD_STAR_BITS, pCounters != nullptr ? pCounters->mStarPieceCounter : nullptr},
                {LUMA_UI_HUD_COINS, pCounters != nullptr ? pCounters->mCoinCounter : nullptr},
                {LUMA_UI_HUD_LIVES, pCounters != nullptr ? pCounters->mPlayerLeft : nullptr},
                {LUMA_UI_HUD_STARS, pCounters != nullptr ? pCounters->mStarCounter : nullptr},
                {LUMA_UI_HUD_PURPLE_COINS, pHolder->mPurpleCoinCounter},
                {LUMA_UI_HUD_NOTES, pHolder->mNoteCounter},
            };
            for (const auto& rPart : cParts) {
                if (rPart.mActor == pActor) {
                    return (parts & (1u << rPart.mPart)) != 0;
                }
            }
            return false;
        }

        bool hudAllHidden() { return sHudHidden == (1u << LUMA_UI_HUD_ALL) - 1u; }

        const LumaServiceProvider* provider() { return &cProvider; }

        namespace panels {
            u32 revision() { return sPanelRevision; }
            u32 high() { return sPanelHigh; }
            const Panel* at(u32 i) {
                const Panel& rPanel = sPanelSlots.at(i);
                return rPanel.handle != 0 ? &rPanel : nullptr;
            }

            f32 alpha(const Panel& rPanel) {
                const f32 target = rPanel.on ? 1.0f : 0.0f;
                if (rPanel.fadeNs == 0) {
                    return target;
                }
                const f32 t = static_cast< f32 >(NebulaClock::nowNs() - rPanel.fadeNs) / (cFadeMs * 1000000.0f);
                if (t >= 1.0f) {
                    return target;
                }
                const f32 at = t < 0.0f ? 0.0f : t;
                return rPanel.fadeFrom + (target - rPanel.fadeFrom) * at;
            }

            u32 badgeRevision() { return sBadgeRevision; }

            bool badge(char16_t* pOut, u32 room, u32* pColour) {
                const Badge* pNewest = nullptr;
                for (u32 i = 0; i < sBadgeHigh; i++) {
                    const Badge& rBadge = sBadges.at(i);
                    if (rBadge.mod != nullptr && (pNewest == nullptr || rBadge.order > pNewest->order)) {
                        pNewest = &rBadge;
                    }
                }
                if (pNewest == nullptr || room == 0) {
                    if (room != 0) {
                        pOut[0] = 0;
                    }
                    *pColour = 0;
                    return false;
                }
                u32 i = 0;
                for (; pNewest->text[i] != 0 && i + 1 < room; i++) {
                    pOut[i] = pNewest->text[i];
                }
                pOut[i] = 0;
                *pColour = pNewest->colour;
                return true;
            }
        }
    }
}
