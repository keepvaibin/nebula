// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Included by every header whose types depend on the GPU API its library is built for (NEBULA_GPU_VULKAN, NEBULA_GPU_METAL
// or NEBULA_GPU_D3D11; none of them: Direct3D 12). A library or source built once for the programs of several APIs defines
// NEBULA_GPU_NONE: such a type in it has the layout of one API in the programs of the others, and the linker keeps one body
// of its inline functions for both (tools/check_gpu_shared.py reads the build for the same).
#if defined(NEBULA_GPU_NONE)
#error "This source is built once for every renderer: it must not include a header that depends on the GPU API"
#endif
