#pragma once

namespace GameSceneFunction {
    void notifyEndScenarioStarter();
    void requestPlayMovieDemo();
    void requestStartGameOverDemo();
    void requestEndGameOverDemo();
    void requestEndMissDemo();
    void requestPowerStarGetDemo();
    void requestGrandStarGetDemo();
    void requestShowGalaxyMap();
    void requestShowNebulaBoard();  // the Observatory's achievement board (NebulaAchievementLuma)
    void requestStaffRoll();
    bool isExecScenarioOpeningCamera();
    bool isExecScenarioStarter();
    bool isDirectArrival();  // the scene starts in play (GameScene::isDirectArrival)
    bool isExecStageClearDemo();
    void activateDraw3D();
    void deactivateDraw3D();
};  // namespace GameSceneFunction
