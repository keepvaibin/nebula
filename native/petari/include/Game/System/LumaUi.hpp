#pragma once

// LumaCore's `ui` service (docs/modding/reference/services/ui.md): a mod's or the game's screen layout shown
// over the game by the game's layout drawer, its panes found by name, their text and visibility set. The harness facts
// ui.open, ui.pane, ui.text, ui.screen, ui.end.

#include <luma_service_provider.h>
#include <luma_services.h>
#include <luma_ui.h>
#include <nebula_types.h>

namespace luma {
    namespace ui {
        // GameSystem::update, right after the services' frame start: the harness's ui.screen facts. One load while no
        // mod has a screen open.
        void frame();
        // GameSystem::update, before NebulaMenuFocus::update: a mod's shown screen with a menu is on top (as frame()
        // reads it), so it takes this frame's pad and the game's menus under it take none.
        bool takesControls();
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
    }
}
