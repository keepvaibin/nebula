#pragma once

// The world snapshot under svc.state (docs/modding/reference/services/state.md): the game's arenas but the sound
// engine's two, the world's own globals (NebulaStateSections.h) and the host handles they name, taken and put back
// between two frames, in this process and this scene only. Game thread. What it leaves out: the sound engine (music goes
// on, effects stop), the save file, the mods' own memory, the renderer's pictures of earlier frames.

#include <nebula_types.h>

struct NebulaCheckpoint;
struct NebulaFrameMesh;

namespace NebulaState {
    // Why a capture or a restore is not done now.
    enum Why : s32 {
        Why_Fine = 0,
        Why_Absent,    // this build cannot (an address sanitizer build)
        Why_Loading,   // no stage runs: boot, title, file select, a scene loading or asked for
        Why_Menu,      // a pause menu, the galaxy map, the HOME Menu, settings
        Why_Movie,     // a movie or a skipped cutscene
        Why_Cutscene,  // a cutscene or a stage's opening
        Why_Miss,      // the player is down (capture only)
        Why_Wipe,      // the screen wipes
        Why_Scene,     // the snapshot is of another scene: the stage was left, or loaded again after a miss
        Why_Saved,     // the game wrote the save file since the snapshot: putting the world back would undo it later
        Why_Files,     // the game loaded or dropped files since the snapshot
        Why_Arenas,    // the game made or dropped a part of its memory since the snapshot
        Why_Memory,    // no memory for it
        Why_Empty,     // the snapshot holds nothing
    };

    struct Snapshot;
    const u32 cSnapshotsMost = 16;

    Why whyNotCapture();
    Why whyNotRestore(const Snapshot* pSnapshot);

    // An empty snapshot; null when cSnapshotsMost exist or there is no memory.
    Snapshot* create();
    void destroy(Snapshot* pSnapshot);
    // The world now into pSnapshot (what it held before is gone). On a refusal it holds nothing.
    Why capture(Snapshot* pSnapshot);
    // The world as pSnapshot holds it. On a refusal nothing changed.
    Why restore(const Snapshot* pSnapshot);
    // A checkpoint (NebulaCheckpoint.hpp) into an empty snapshot; restore then moves the player and nothing else.
    void setCheckpoint(Snapshot* pSnapshot, const NebulaCheckpoint& rPoint);
    // What the snapshot knows of the player and the stage; false when it holds nothing.
    bool checkpoint(const Snapshot* pSnapshot, NebulaCheckpoint* pOut);
    bool isCheckpoint(const Snapshot* pSnapshot);

    bool holds(const Snapshot* pSnapshot);
    u64 bytes(const Snapshot* pSnapshot);
    const char* stageName(const Snapshot* pSnapshot);
    s32 scenario(const Snapshot* pSnapshot);

    // Once at the start: tells the arenas where the world's global sections are (NebulaArena::outside).
    void noteSections();
    // Arenas::createScene and createSceneFiles: a snapshot of the scene before is of another scene.
    void noteScene();
    // SaveRequest: the save file is about to be written.
    void noteSaveWrite();

    // The game's meshes and models at the host (NebulaHostHandles.cpp): a snapshot keeps the ones it names alive. The
    // snapshots use these four; false: no memory.
    // A capture's: prepareHandles first (false: no memory, nothing changed), then commitHandles or dropPrepared.
    bool prepareHandles();
    void commitHandles(u32 slot);
    void dropPrepared();
    void restoreHandles(u32 slot);
    void releaseHandles(u32 slot);
    bool handlesBroken();
    // TypedDraw and ModelData register and free through these.
    u32 meshRegister(const NebulaFrameMesh* pMesh);
    void meshFree(u32 mesh);
    u32 modelRegister(const void* pFile, u32* pFirstMesh);
    void modelFree(u32 model);
}  // namespace NebulaState
