#pragma once

#include <luma_draw_native.h>
#include <nebula_types.h>

// What draw.native's trace takes of a shape a mod gives, apart from the service (native/tests/traced_mesh_tests.cpp).

namespace luma {
    namespace draw {
        namespace native {
            // A number of a shape: finite (a NaN fails both) and within the world's reach.
            inline bool tracedNumber(f32 value) {
                return value >= -LUMA_DRAW_NATIVE_TRACED_FAR && value <= LUMA_DRAW_NATIVE_TRACED_FAR;
            }

            // The counts alone, before anything is copied: null, or the argument that is wrong.
            inline const char* tracedCountsWrong(const LumaDrawNativeMesh& rMesh) {
                if (rMesh.vertices == nullptr || rMesh.vertex_count < 3u) {
                    return "vertices";
                }
                if (rMesh.indices == nullptr || rMesh.index_count < 3u || rMesh.index_count % 3u != 0u) {
                    return "indices";
                }
                return nullptr;
            }

            // Whether a shape is over a limit by itself, whatever else is there: each corner is some triangle's, so more
            // than three a triangle of the most are over it too.
            inline bool tracedTooLarge(const LumaDrawNativeMesh& rMesh) {
                return rMesh.index_count / 3u > LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST ||
                       rMesh.vertex_count > LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST * 3u;
            }

            inline bool tracedVertexOk(const LumaDrawNativeVertex& rVertex) {
                for (u32 i = 0; i < 3; i++) {
                    if (!tracedNumber(rVertex.position[i]) || !tracedNumber(rVertex.normal[i])) {
                        return false;
                    }
                }
                return true;
            }

            // Of unit length, as the tracer reads it; nothing (the triangle's own) where the mod gave none.
            inline void tracedNormal(const LumaDrawNativeVertex& rVertex, f32* pOut) {
                // By the largest part first: no square overflows or vanishes.
                f32 most = 0.0f;
                for (u32 i = 0; i < 3; i++) {
                    const f32 part = __builtin_fabsf(rVertex.normal[i]);
                    most = part > most ? part : most;
                }
                for (u32 i = 0; i < 3; i++) {
                    pOut[i] = most > 0.0f ? rVertex.normal[i] / most : 0.0f;
                }
                const f32 length = __builtin_sqrtf(pOut[0] * pOut[0] + pOut[1] * pOut[1] + pOut[2] * pOut[2]);
                for (u32 i = 0; i < 3; i++) {
                    pOut[i] = length > 0.0f ? pOut[i] / length : 0.0f;
                }
            }

            inline bool tracedIndicesOk(const u32* pIndices, u32 count, u32 vertexCount) {
                for (u32 i = 0; i < count; i++) {
                    if (pIndices[i] >= vertexCount) {
                        return false;
                    }
                }
                return true;
            }

            inline bool tracedMatrixOk(const f32* pMatrix) {
                for (u32 i = 0; i < 12; i++) {
                    if (!tracedNumber(pMatrix[i])) {
                        return false;
                    }
                }
                return true;
            }
        }  // namespace native
    }  // namespace draw
}  // namespace luma
