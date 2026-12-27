// SPDX-License-Identifier: GPL-3.0-only
// The parts of svc.state (NebulaState.cpp) that need no game: the ledger of the host's mesh and model handles, which
// keeps alive what a snapshot names and frees what nobody names, and the checkpoint's exported bytes, checked whole
// before anything is read out of them.
#include <stdlib.h>

// The ledger's memory runs out when a test says so.
static bool sNoMemory;
static void* testRealloc(void* pOld, size_t size) {
    return sNoMemory ? nullptr : ::realloc(pOld, size);
}
#define NEBULA_HANDLE_REALLOC testRealloc

#include "Game/System/NebulaCheckpoint.hpp"
#include "Game/System/NebulaHandleLedger.hpp"
#include <nebula_state_budget.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <set>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // The host: the handles it holds, and the frees of one it does not (a double free).
    std::set< uint32_t > sHost;
    uint32_t sNext;
    int sBadFrees;

    void hostFree(uint32_t id) {
        if (sHost.erase(id) == 0) {
            sBadFrees++;
        }
    }

    using Ledger = NebulaHandleLedger< 3 >;

    uint32_t make(Ledger& rLedger) {
        const uint32_t id = ++sNext;
        sHost.insert(id);
        rLedger.onRegister(id);
        return id;
    }

    void drop(Ledger& rLedger, uint32_t id) {
        if (rLedger.onFree(id)) {
            hostFree(id);
        }
    }

    bool held(uint32_t id) {
        return sHost.count(id) != 0;
    }

    void ledger() {
        Ledger ledger;
        const uint32_t before = make(ledger);  // there before the first snapshot
        const uint32_t idle = make(ledger);
        drop(ledger, idle);
        expect(!held(idle), "with no snapshot a free is the host's at once");

        expect(ledger.capture(0, hostFree), "a snapshot is taken");
        const uint32_t after = make(ledger);
        drop(ledger, before);
        expect(held(before), "a handle there at the snapshot stays when the world frees it");
        expect(ledger.heldBack() == 1, "one handle is kept for the snapshot only");

        expect(ledger.restore(0, hostFree), "the snapshot is restored");
        expect(held(before), "the restored world's handle is there");
        expect(!held(after), "a handle made after the snapshot is freed by the restore");
        expect(ledger.heldBack() == 0, "nothing is held back after the restore");

        // Made after the snapshot and freed again: gone at once.
        const uint32_t brief = make(ledger);
        drop(ledger, brief);
        expect(!held(brief), "a handle no snapshot names is freed at once");

        // Two snapshots: a handle lives while either names it.
        const uint32_t second = make(ledger);
        expect(ledger.capture(1, hostFree), "a second snapshot");
        drop(ledger, second);
        expect(held(second), "the second snapshot keeps it");
        expect(ledger.restore(0, hostFree), "back to the first");
        expect(held(second), "a handle only the second names survives a restore of the first");
        expect(ledger.restore(1, hostFree), "and to the second");
        drop(ledger, second);
        ledger.release(1, hostFree);
        expect(!held(second), "releasing the last snapshot that names it frees it");

        // Fifty rounds: the host holds the same number every time.
        size_t level = 0;
        for (int round = 0; round < 50; round++) {
            expect(ledger.restore(0, hostFree), "a round's restore");
            const uint32_t one = make(ledger);
            make(ledger);
            drop(ledger, one);
            drop(ledger, before);
            if (round == 0) {
                level = sHost.size();
            }
            expect(sHost.size() == level, "the host holds no more after each round");
        }
        ledger.release(0, hostFree);
        expect(!held(before), "what only the released snapshot named is freed");
        expect(!ledger.active(), "no snapshot: the ledger records nothing");
        expect(sBadFrees == 0, "no handle is freed twice");
    }

    // A capture into the only slot there is, and one that cannot be made, and a restore that cannot.
    void ledgerAgain() {
        sHost.clear();
        sBadFrees = 0;
        Ledger ledger;
        const uint32_t first = make(ledger);
        expect(ledger.capture(0, hostFree), "the only snapshot is taken");
        drop(ledger, first);
        const uint32_t second = make(ledger);
        expect(ledger.capture(0, hostFree), "and taken again into its slot");
        expect(!held(first), "what only the slot's old snapshot named is freed");
        drop(ledger, second);
        expect(held(second), "the ledger still records after a capture into its only slot");

        const uint32_t third = make(ledger);
        sNoMemory = true;
        NebulaHandleSet next;
        expect(!ledger.prepare(next), "no memory: the capture is refused");
        sNoMemory = false;
        expect(ledger.restore(0, hostFree), "the slot holds what it held before the refused capture");
        expect(held(second) && !held(third), "and restores it");

        drop(ledger, second);
        sNoMemory = true;
        expect(!ledger.restore(0, hostFree), "no memory: the restore says so");
        sNoMemory = false;
        expect(ledger.broken(), "and the ledger is broken from then");
        expect(!ledger.restore(0, hostFree) && !ledger.capture(1, hostFree), "nothing is put back or taken after it");
        ledger.release(0, hostFree);
        expect(held(second), "a broken ledger frees nothing the world may name");
        expect(!ledger.broken() && !ledger.active() && sBadFrees == 0, "with every snapshot released it starts over");
    }

    void budget() {
        const uint64_t cMiB = 1024ull * 1024ull;
        expect(nebula_state_budget(16384 * cMiB, false) == 2048 * cMiB, "a desktop's states have an eighth of its memory");
        expect(nebula_state_budget(8192 * cMiB, true) == 512 * cMiB, "a phone's have a sixteenth");
        expect(nebula_state_budget(512 * cMiB, true) == 128 * cMiB, "never less than 128 MiB");
        expect(nebula_state_budget(0, false) == 256 * cMiB, "a device that says nothing: 256 MiB");
        const uint64_t small = 100 * cMiB;
        expect(nebula_state_fits(small, 0, small) && nebula_state_fits(small, 40 * cMiB, 60 * cMiB), "up to the budget fits");
        expect(!nebula_state_fits(small, 60 * cMiB, 41 * cMiB) && !nebula_state_fits(small, 0, small + 1), "past it does not");
        expect(!nebula_state_fits(small, small + 1, 0), "with more held than the budget nothing more fits");
    }

    void checkpoint() {
        NebulaCheckpoint point = {};
        strcpy(point.mStage, "EggStarGalaxy");
        point.mScenario = 2;
        point.mPosition[0] = 100.5f;
        point.mPosition[1] = -20.0f;
        point.mPosition[2] = 3.0f;
        point.mFront[2] = 1.0f;
        uint8_t bytes[NebulaCheckpointBytes::cBytes];
        NebulaCheckpointBytes::write(point, bytes);
        NebulaCheckpoint back = {};
        expect(NebulaCheckpointBytes::read(bytes, sizeof(bytes), &back), "written bytes are read");
        expect(strcmp(back.mStage, point.mStage) == 0 && back.mScenario == 2 && back.mPosition[0] == 100.5f && back.mFront[2] == 1.0f,
               "what was written comes back");

        NebulaCheckpoint untouched = {};
        untouched.mScenario = 77;
        bool refused = !NebulaCheckpointBytes::read(bytes, sizeof(bytes) - 1, &untouched) && !NebulaCheckpointBytes::read(nullptr, sizeof(bytes), &untouched);
        for (uint32_t i = 0; i < sizeof(bytes); i++) {
            bytes[i] ^= 0x40;
            refused = refused && !NebulaCheckpointBytes::read(bytes, sizeof(bytes), &untouched);
            bytes[i] ^= 0x40;
        }
        expect(refused, "a short file and a changed byte anywhere are refused");

        const auto withSum = [&](const NebulaCheckpoint& rBad) {
            uint8_t bad[NebulaCheckpointBytes::cBytes];
            NebulaCheckpointBytes::write(rBad, bad);
            return NebulaCheckpointBytes::read(bad, sizeof(bad), &untouched);
        };
        NebulaCheckpoint bad = point;
        bad.mPosition[1] = NAN;
        expect(!withSum(bad), "a place that is not a number is refused");
        bad = point;
        bad.mPosition[1] = INFINITY;
        expect(!withSum(bad), "an infinite place is refused");
        bad = point;
        bad.mFront[2] = 0.0f;
        expect(!withSum(bad), "a facing of no length is refused");
        bad = point;
        bad.mStage[0] = '\0';
        expect(!withSum(bad), "no stage is refused");
        bad = point;
        strcpy(bad.mStage, "..\\x");
        expect(!withSum(bad), "a stage name with a path is refused");
        bad = point;
        bad.mScenario = -1;
        expect(!withSum(bad), "a scenario out of range is refused");
        expect(untouched.mScenario == 77, "a refused read writes nothing");
    }
}  // namespace

int main() {
    ledger();
    ledgerAgain();
    budget();
    checkpoint();
    if (sFailures == 0) {
        printf("state tests: all pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
