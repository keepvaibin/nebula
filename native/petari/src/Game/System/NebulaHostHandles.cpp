// The game's meshes and models at the host, registered and freed through here, so a save state (svc.state) keeps the ones
// it names alive (NebulaHandleLedger.hpp). With no state held each call is the host's and nothing is recorded. A file of
// its own: TypedDraw's unit tests build it without the game around the snapshots.

#include "Game/System/NebulaHandleLedger.hpp"
#include "Game/System/NebulaState.hpp"
#include <nebula_game_api.h>

extern "C" const NebulaHostServices* nebula_host(void);

namespace {
    NebulaHandleLedger< NebulaState::cSnapshotsMost > sMeshes;
    NebulaHandleLedger< NebulaState::cSnapshotsMost > sModels;
    NebulaHandleSet sNextMeshes;  // between prepareHandles and commitHandles
    NebulaHandleSet sNextModels;

    void freeMesh(u32 mesh) {
        const NebulaHostServices* const pHost = nebula_host();
        pHost->mesh_free(pHost->user, mesh);
    }

    void freeModel(u32 model) {
        const NebulaHostServices* const pHost = nebula_host();
        pHost->model_free(pHost->user, model);
    }
}  // namespace

namespace NebulaState {
    bool prepareHandles() {
        dropPrepared();
        if (sMeshes.prepare(sNextMeshes) && sModels.prepare(sNextModels)) {
            return true;
        }
        dropPrepared();
        return false;
    }

    void commitHandles(u32 slot) {
        sMeshes.commit(slot, sNextMeshes, freeMesh);
        sModels.commit(slot, sNextModels, freeModel);
    }

    void dropPrepared() {
        sNextMeshes.release();
        sNextModels.release();
    }

    void restoreHandles(u32 slot) {
        (void)sMeshes.restore(slot, freeMesh);
        (void)sModels.restore(slot, freeModel);
    }

    void releaseHandles(u32 slot) {
        sMeshes.release(slot, freeMesh);
        sModels.release(slot, freeModel);
    }

    bool handlesBroken() {
        return sMeshes.broken() || sModels.broken();
    }

    u32 meshRegister(const NebulaFrameMesh* pMesh) {
        const NebulaHostServices* const pHost = nebula_host();
        const u32 mesh = pHost->mesh_register(pHost->user, pMesh);
        sMeshes.onRegister(mesh);
        return mesh;
    }

    void meshFree(u32 mesh) {
        if (sMeshes.onFree(mesh)) {
            freeMesh(mesh);
        }
    }

    u32 modelRegister(const void* pFile, u32* pFirstMesh) {
        const NebulaHostServices* const pHost = nebula_host();
        const u32 model = pHost->model_register(pHost->user, pFile, pFirstMesh);
        sModels.onRegister(model);
        return model;
    }

    void modelFree(u32 model) {
        if (sModels.onFree(model)) {
            freeModel(model);
        }
    }
}  // namespace NebulaState
