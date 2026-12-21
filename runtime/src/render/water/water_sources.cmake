# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The native water engine's sources (runtime/src/render/water; audit 03 §4-§6, §11), for the root CMakeLists to include:
#   GALAXY_WATER_SOURCES       the galaxy_water library: the bodies' boundary-clipped surfaces, the waves' CPU
#                              reference, the per-frame planners, the NFLD v1 stage pak's zero-copy loader and the
#                              async compute plan (queues, barriers, ring BLAS slots, TLAS snaps, caustics light space) and
#                              the GPU pass that records it (water_gpu_pass: the stage's falls and medium, the program table,
#                              the constant blocks, the async and raster recordings on a WaterGpuDevice).
#   GALAXY_WATER_TEST_SOURCES  galaxy_water_tests (T1, T4, T15, T17, T18, NFLD golden parity, the compute invariants,
#                              the TLAS snap and the ring BLAS slots, each with its planted fault refused).
#   GALAXY_WATER_SHADER_DIR    the water's compute and raster shaders (runtime/shaders/water).
#   GALAXY_WATER_SHADER_ROOT   the shader tree (runtime/shaders) galaxy_water_tests reads the water's and the clear layer's
#                              shaders from, for its shader guard and constant parity (its GALAXY_WATER_SHADER_ROOT define).
set(GALAXY_WATER_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(GALAXY_WATER_SOURCES
    "${GALAXY_WATER_DIR}/water_geometry.cpp"
    "${GALAXY_WATER_DIR}/water_waves.cpp"
    "${GALAXY_WATER_DIR}/water_plan.cpp"
    "${GALAXY_WATER_DIR}/water_pak.cpp"
    "${GALAXY_WATER_DIR}/water_compute.cpp"
    "${GALAXY_WATER_DIR}/water_gpu_pass.cpp")
set(GALAXY_WATER_TEST_SOURCES "${GALAXY_WATER_DIR}/water_tests.cpp")
get_filename_component(GALAXY_WATER_SHADER_DIR "${GALAXY_WATER_DIR}/../../../shaders/water" ABSOLUTE)
get_filename_component(GALAXY_WATER_SHADER_ROOT "${GALAXY_WATER_DIR}/../../../shaders" ABSOLUTE)
