#pragma once

// LumaCore's `ui` service (docs/modding/reference/services/ui.md): a mod's or the game's screen layout shown
// over the game by the game's layout drawer, its panes found by name, their text and visibility set. The harness facts
// ui.open, ui.pane, ui.text, ui.screen, ui.end.

#include <luma_service_provider.h>
#include <luma_services.h>
#include <luma_ui.h>
#include <nebula_types.h>

class GameTexture;
class LayoutActor;

namespace luma {
    namespace ui {
        // GameSystem::update, right after the services' frame start: the harness's ui.screen facts. One load while no
        // mod has a screen open.
        void frame();
        // GameSystem::update, before NebulaMenuFocus::update: a mod's shown screen with a menu is on top (as frame()
        // reads it), so it takes this frame's pad and the game's menus under it take none.
        bool takesControls();
        // Star Select (ScenarioSelectScene), where no stage runs the screens opened over it: each step (`up`: its layout
        // lives; false ends the screens' handles; `shown`: the player sees it), their animation, each layer's drawing.
        void starSelectMovement(bool up, bool shown);
        void starSelectCalcAnim();
        void starSelectDraw(LumaUiLayer layer);
        // svc.state (LumaState.cpp): the newest handle so far; before a restore end what is newer; after it match the game to the table.
        u64 stateMark();
        void stateRewinding(u64 mark);
        // Around a capture and a restore: what closing a screen would not undo comes off, then on again.
        void stateLift();
        void stateLay();
        void stateRewound();
        // NebulaArena::destroy, before its memory goes: screens made in [pStart, pEnd) end ("scene"), never touched
        // again. One load while no screen was ever made.
        void released(const void* pStart, const void* pEnd);
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();

        // ui 1.4's corner panels and title badge, as the mods set them, for the screens that draw them
        // (NebulaModPanels, TitleSequenceProduct). Game thread.
        namespace panels {
            const u32 cLabelMost = 63;  // UTF-16 units of a row's label kept (longer: cut)
            const u32 cValueMost = 31;  // of its value
            const f32 cFadeMs = 120.0f;
            struct Row {
                u32 kind;  // LumaUiRowKind
                char16_t label[cLabelMost + 1];
                char16_t value[cValueMost + 1];
                f32 fill;    // 0 to 1
                u32 accent;  // 0: the panel's own; else 0xRRGGBBAA
                char keys[128];
            };
            struct Panel {
                LumaHandle handle;  // 0: a free slot
                const LumaMod* mod;
                u32 corner;   // LumaUiCorner
                s32 order;    // the mod's place in the Mods list (stacking)
                bool on;      // shown, or fading to it
                s64 fadeNs;   // when the last fade began (NebulaClock; 0: none)
                f32 fadeFrom; // the alpha the fade began from
                u32 rowCount;
                u32 revision; // its rows' (each panel_rows)
                Row rows[LUMA_UI_PANEL_ROWS_MOST];
            };
            // Changes when any panel opens, closes, fades or changes rows.
            u32 revision();
            // The slots, open ones non-null: for (i < high()) at(i).
            u32 high();
            const Panel* at(u32 i);
            // Its opacity now, its fade's way along.
            f32 alpha(const Panel& rPanel);
            // The title badge: its suffix and colour (0: the line's own); false when none is set.
            u32 badgeRevision();
            bool badge(char16_t* pOut, u32 room, u32* pColour);
        }

        // ui 1.5's toasts (NebulaModToast draws them). Game thread.
        namespace toasts {
            const s32 cShown = 3;
            struct Toast {
                const LumaMod* mod;  // null: a free place on screen
                u32 serial;          // changes with each toast
                char16_t title[LUMA_UI_TOAST_TITLE_MOST + 1];
                char16_t body[LUMA_UI_TOAST_BODY_MOST + 1];
                const GameTexture* icon;
                f32 ms;    // its time on screen so far
                f32 hold;  // and how long it stays
                bool held;  // no room for it under the HUD yet: not drawn, its time stands
            };
            const f32 cInMs = 200.0f;
            const f32 cOutMs = 250.0f;
            // Takes the clock a step: ended toasts leave, waiting ones take free places. How many places are in use.
            s32 step();
            const Toast& at(s32 i);
            void hold(s32 i, bool held);
        }

        // svc.display: the mod's screen given to the display of output display - 1, or back to the main screen (0). False:
        // no screen of pMod's.
        bool giveToDisplay(const LumaMod* pMod, LumaHandle screen, u32 display);
        // That display's end: its screens back on the main screen, hidden.
        void displayGone(u32 output);
        // The screens given to the display being drawn.
        void drawDisplayScreens(u32 output);
        // The HUD pass that follows draws the mods' screens alone (the game's HUD is on a display).
        void onlyScreens(bool on);
        // Whether pActor draws in the picture now being drawn (LayoutActor::draw). One load while no mod has a screen.
        bool drawsNow(const LayoutActor* pActor);
        // Whether a mod hides the HUD layout pActor (ui.set_vanilla_hud_visible): one load while none does.
        bool hudHidden(const LayoutActor* pActor);
        // Whether the mods hide every part of the game's HUD, as for a picture with nothing over it.
        bool hudAllHidden();
        // A picture pane set_pane_texture holds is given its texture again before a layout draws: a layout's own
        // texture animation (the HUD coin's spin) would else put its picture back.
        void paintHeld();
    }
}
