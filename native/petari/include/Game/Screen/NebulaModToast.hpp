#pragma once

// ui.toast's banners (luma::ui::toasts, LumaUi.cpp) on screen: at the right, under the HUD's top row, in the mods'
// panels' style. GameScene steps and draws it over everything else of its 2D, in every scene it runs (the title, the
// file select, the Observatory and the stages); a toast's time goes on across scenes.
namespace NebulaModToast {
    void make();
    void update();
    void draw();
}  // namespace NebulaModToast
