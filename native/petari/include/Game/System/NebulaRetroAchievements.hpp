#pragma once

// The game's side of RetroAchievements: its state each step for the host, which lays it out as the Wii's memory. Nothing
// is read while RetroAchievements is off.
namespace NebulaRetroAchievements {
    void sceneStart();  // GameScene::start: the next step is not yet a stage in play
    void update();      // GameScene::update
    bool takeUnlocked(char* pTitle, u32 capacity);
};  // namespace NebulaRetroAchievements
