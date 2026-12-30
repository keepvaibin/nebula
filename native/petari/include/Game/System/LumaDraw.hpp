#pragma once

#include "Game/Ui/UiCommon.hpp"

// LumaCore's `draw` service (docs/modding/reference/services/draw.md): a mod draws at the frame's named points: in 2-D over the
// game (rectangles, lines, triangles, images, text in the game's fonts and the mod's own), clipped and transformed, and
// in 3-D in the world. Textures by content name or from the mod's pixels. Nothing a mod draws
// stays in the renderer: a mod that is off draws nothing from that frame.

#include <luma_draw.h>
#include <luma_service_provider.h>
#include <nebula_math.h>
#include <nebula_types.h>

class GameTexture;
class LayoutActor;
struct TextRuns;
namespace Ui {
    class Picture;
    class TexMap;
}

namespace luma {
    namespace draw {
        // The frame's points (LumaDrawPoint): GameScene::draw3D (the world points), GameScene::draw2D (hud.before,
        // hud.after), GameSystem::draw (loading, present). Calls the mods' functions set for it, bottom of the Mods
        // list first. One load while no mod draws at it.
        void point(u32 point);
        // svc.display: pFn(pUser, pArgument), a function of pMod's, with the 2-D calls open to it as at a 2-D point over
        // the picture being drawn; draw.screen is that picture's. `kind` names a fault in it.
        void callOnDisplay(const LumaMod* pMod, u32 kind, const void* pFn, void* pUser, const void* pArgument);
        // GameSystem::draw: true while the game loads a scene (the `loading` point's moment).
        bool isLoading();
        // GameSystem::update, after the services' frame start: textures freed last frame leave the renderer. One load
        // while none was freed.
        void frame();
        // NebulaArena::destroy: draw.mesh's models made in [pStart, pEnd) (the scene's) are forgotten.
        void released(const void* pStart, const void* pEnd);
        // For the 3-D calls: the mod drawing now at a world point; null outside a world point's call.
        const LumaMod* inWorld();
        // The primitives `count` more for the mod drawing now: false past LUMA_DRAW_PRIMITIVES_MOST this frame (said
        // once a frame, Service.Limit), nothing to draw.
        bool count(const LumaMod* pMod, const char* pWhere, u32 count);
        // A movie's subtitle (luma::movie::drawSubtitles, GameScene::draw2D over the movie): `pText` (UTF-16) centred
        // low on the screen in the game's cinema font, white over a dark shadow, wrapped inside the 4:3 frame.
        void subtitle(const TextRuns& rText);
        // draw.view (layer 7): `pTexture` (GameTexture::createPixelTarget, w x h) becomes a texture of the mod's,
        // owned by its slot from now on (counted as w x h x 4 bytes; texture_free refuses it). LUMA_OK and *pOut, or
        // LUMA_E_LIMIT, reported, and pTexture deleted.
        s32 adoptTarget(const LumaMod* pMod, const char* pWhere, GameTexture* pTexture, u32 w, u32 h, LumaHandle* pOut);
        // The mod's target texture of that handle, or null (freed: the mod's end, dropTarget).
        GameTexture* targetOf(const LumaMod* pMod, LumaHandle handle);
        // The target freed (after this frame, as a texture from pixels); nothing for a handle that is not one.
        void dropTarget(const LumaMod* pMod, LumaHandle handle);
        // A picture the game keeps (a Mii's face) as a texture of the mod's: the same handle while the mod holds one for
        // it; texture_free lets the handle go, never the picture. LUMA_OK and *pOut, or LUMA_E_LIMIT, reported.
        s32 borrowTexture(const LumaMod* pMod, const char* pWhere, const GameTexture* pTexture, u32 w, u32 h, LumaHandle* pOut);
        // The mod's draw.Texture handle as the game's texture object (GameTexture::site() for a layout pane's TexMap,
        // getWidth/getHeight), for whatever shows a mod's picture: content.model set_texture, ui.set_pane_texture. It is
        // kept alive until letGo even when the mod frees it or ends; call letGo once for each hold that gave a picture.
        // A view's picture (draw.view) too. Null: no such texture of the mod's, or no memory. Game thread.
        const GameTexture* hold(const LumaMod* pMod, LumaHandle handle);
        void letGo(const GameTexture* pTexture);
        // The life counter's portrait pane ("PicMario") of one layout: what a mod's portrait replaced.
        struct LifeIconPane {
            Ui::TexMap* own = nullptr;     // the layout's picture
            Ui::TexMap* shadow = nullptr;  // and its drop shadow's (the pane above it)
            Ui::TexMap* mine = nullptr;    // the mod's, as a layout takes it
            const GameTexture* shown = nullptr;
            // A Mii's face only: the ink line the game's own portraits are drawn with, as black copies behind it.
            Ui::Picture* line[8] = {};
            Vec2f scale;  // the drop shadow pane's own
        };
        // PlayerLeft's and PlayerMissLeft's control: the newest set_life_icon in their portrait pane, or their own
        // picture again. One load while no mod set one.
        void lifeIcon(LayoutActor* pLayout, LifeIconPane& rPane);
        // draw.view's staged views (1.3): draw.mesh's model of that name made ready in the scene. LUMA_OK; no scene:
        // LUMA_E_STATE, reported; none in the store: LUMA_E_NOT_FOUND (Content.MissingModel once a scene); no memory
        // for one more: LUMA_E_MEMORY.
        s32 stageModel(const LumaMod* pMod, const char* pWhere, const char* pName);
        // That model's rest bound: the middle of its first joint's box and the box's half diagonal (model units).
        // False when the scene has no such model.
        bool stageBound(const char* pName, Vec* pMiddle, f32* pRadius);
        // That model drawn now at `base` (under ModelSys::mViewMtx, as draw.mesh at a world point), its colours times
        // `colour`, in white light. False when the scene has no such model.
        bool stageDraw(const char* pName, const Mtx base, LumaColor colour);
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }  // namespace draw
}  // namespace luma
