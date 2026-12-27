#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaState.hpp"

namespace {
    NebulaArena* sPermanent = nullptr;
    NebulaArena* sGame = nullptr;
    NebulaArena* sSceneFiles = nullptr;
    NebulaArena* sScene = nullptr;

    void destroyArena(NebulaArena** ppArena) {
        if (*ppArena != nullptr) {
            NebulaArena::destroy(*ppArena);
            *ppArena = nullptr;
        }
    }
}  // namespace

namespace Arenas {
    void create() {
        sPermanent = NebulaArena::create(NebulaArena::root());
        sPermanent->setName("permanent");
        sGame = NebulaArena::create(NebulaArena::root());
        sGame->setName("game");
    }

    NebulaArena* permanent() {
        return sPermanent;
    }

    NebulaArena* game() {
        return sGame;
    }

    NebulaArena* sceneFiles() {
        return sSceneFiles;
    }

    NebulaArena* scene() {
        return sScene;
    }

    void createSceneFiles() {
        NebulaState::noteScene();
        sSceneFiles = NebulaArena::create(sGame);
        sSceneFiles->setName("scene files");
    }

    void createScene() {
        NebulaState::noteScene();
        sScene = NebulaArena::create(sGame);
        sScene->setName("scene");
    }

    void destroyScene() {
        destroyArena(&sScene);
    }

    void resetGame() {
        destroyArena(&sScene);
        destroyArena(&sSceneFiles);
        destroyArena(&sGame);
        sGame = NebulaArena::create(NebulaArena::root());
        sGame->setName("game");
    }
}  // namespace Arenas
