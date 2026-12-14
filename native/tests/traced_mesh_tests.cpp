// SPDX-License-Identifier: GPL-3.0-only
// What draw.native's trace takes of a mod's shape (Game/System/LumaTracedMesh.hpp): the counts, the limits, every number
// finite and within reach, the normals at unit length; and the service's structures as a mod built before 1.1 has them.
#include "Game/System/LumaTracedMesh.hpp"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

using namespace luma::draw::native;

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // 1.0's frame and table, as they were: what 1.1 adds stands after them.
    static_assert(offsetof(LumaDrawNativeFrame, time) == offsetof(LumaDrawNativeFrame, metal) + sizeof(LumaDrawNativeMetal));
    static_assert(offsetof(LumaDrawNativeService, trace) == offsetof(LumaDrawNativeService, backend) + sizeof(void*));

    LumaDrawNativeMesh mesh(const LumaDrawNativeVertex* pVertices, u32 vertexCount, const u32* pIndices, u32 indexCount) {
        return {sizeof(LumaDrawNativeMesh), vertexCount, indexCount, 0, pVertices, pIndices};
    }

    bool same(const char* pA, const char* pB) {
        return pA == nullptr || pB == nullptr ? pA == pB : strcmp(pA, pB) == 0;
    }
}  // namespace

int main() {
    LumaDrawNativeVertex corner = {{1, 2, 3}, {0, 3, 4}, 0x80FF00FFu};
    const u32 indices[6] = {0, 1, 2, 2, 1, 3};
    expect(same(tracedCountsWrong(mesh(&corner, 4, indices, 6)), nullptr), "a shape of two triangles");
    expect(same(tracedCountsWrong(mesh(nullptr, 4, indices, 6)), "vertices"), "no corners given");
    expect(same(tracedCountsWrong(mesh(&corner, 2, indices, 6)), "vertices"), "too few corners");
    expect(same(tracedCountsWrong(mesh(&corner, 4, nullptr, 6)), "indices"), "no triangles given");
    expect(same(tracedCountsWrong(mesh(&corner, 4, indices, 0)), "indices"), "no triangles");
    expect(same(tracedCountsWrong(mesh(&corner, 4, indices, 5)), "indices"), "a triangle cut short");

    const u32 most = LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST;
    expect(!tracedTooLarge(mesh(&corner, most * 3, indices, most * 3)), "the most triangles, each with its own corners");
    expect(tracedTooLarge(mesh(&corner, 3, indices, most * 3 + 3)), "one triangle more");
    expect(tracedTooLarge(mesh(&corner, most * 3 + 1, indices, 3)), "corners no triangle of the most could have");
    expect(tracedTooLarge(mesh(&corner, 0xFFFFFFFFu, indices, 3)), "a count that would not fit in memory");

    expect(tracedIndicesOk(indices, 6, 4) && !tracedIndicesOk(indices, 6, 3), "an index past the corners");

    expect(tracedVertexOk(corner), "a corner");
    const f32 bad[] = {NAN, INFINITY, -INFINITY, LUMA_DRAW_NATIVE_TRACED_FAR * 1.01f, -LUMA_DRAW_NATIVE_TRACED_FAR * 1.01f};
    for (f32 value : bad) {
        for (u32 i = 0; i < 3; i++) {
            LumaDrawNativeVertex other = corner;
            other.position[i] = value;
            expect(!tracedVertexOk(other), "a place that is not finite or too far");
            other = corner;
            other.normal[i] = value;
            expect(!tracedVertexOk(other), "a normal that is not finite or too far");
        }
        f32 matrix[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        expect(tracedMatrixOk(matrix), "a place in the world");
        for (u32 i = 0; i < 12; i++) {
            const f32 kept = matrix[i];
            matrix[i] = value;
            expect(!tracedMatrixOk(matrix), "a matrix that is not finite or too far");
            matrix[i] = kept;
        }
    }

    const struct {
        f32 given[3];
        f32 wanted[3];
    } normals[] = {
        {{0, 3, 4}, {0, 0.6f, 0.8f}},
        {{0, 0, 0}, {0, 0, 0}},
        {{0, -9e6f, 0}, {0, -1, 0}},
        {{1e-30f, 0, 0}, {1, 0, 0}},
        {{1e-42f, 0, 0}, {1, 0, 0}},
    };
    for (const auto& rCase : normals) {
        LumaDrawNativeVertex one = corner;
        memcpy(one.normal, rCase.given, sizeof(one.normal));
        f32 out[3];
        tracedNormal(one, out);
        for (u32 i = 0; i < 3; i++) {
            expect(fabsf(out[i] - rCase.wanted[i]) < 1e-6f, "a normal at unit length, whatever its own");
        }
    }
    if (sFailures == 0) {
        printf("traced mesh tests passed\n");
    }
    return sFailures == 0 ? 0 : 1;
}
