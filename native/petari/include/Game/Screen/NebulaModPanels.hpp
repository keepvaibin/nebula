#pragma once

// The mods' corner panels (ui 1.4 panel_open, luma::ui::panels): each drawn in Nebula's own panel style (a rounded dark
// frame with a shadow, pill bars, keycaps) in its corner of the screen, those of several mods in one corner stacked
// toward the middle in the Mods list's order. Over the HUD and the mods' own drawing, under the mod log's notice, the
// pause screens and the settings menu; hidden while Settings or the HOME Menu is open. Made in a game scene's layouts
// only when the session has mods, and for Star Select once a panel was opened.
namespace NebulaModPanels {
    void make();    // GameSceneLayoutHolder::init (every game scene: it forgets the last scene's)
    void update();  // GameScene::update, once a frame
    void draw();    // GameScene::draw, before the mod log's notice
    // Star Select's (ScenarioSelectScene): each step while the player sees it, its drawing, and its end.
    void starSelectUpdate();
    void starSelectDraw();
    void starSelectEnd();
};  // namespace NebulaModPanels
