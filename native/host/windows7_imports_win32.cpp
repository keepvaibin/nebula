// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// An import of the FidelityFX SDK's prebuilt frame-generation libraries (their swap chains' threads,
// cmake/fidelityfx.cmake) that Windows 7 lacks: SetThreadDescription (Windows 10 1607). Their code calls it through its
// import slot, __imp_SetThreadDescription; defined here, in an object of the program itself, the slot is this file's
// pointer to galaxy::win::set_thread_description (windows_later.h), and the linker takes no import of the name from
// kernel32.lib (one member per function there). Where Windows has the function it runs as before; on Windows 7 a thread
// keeps no name. Their other one, dxgi.dll's CreateDXGIFactory2 (Windows 8.1), cannot be met so (dxgi.lib defines all
// its functions in one member): dxgi.dll is delay-loaded instead (CMakeLists.txt nebula_host_delay_loads), and only a
// running Direct3D 12 renderer calls it (none starts on Windows 7: renderer_d3d12.cpp). tools/check_win7_imports.py
// checks both.
#include "galaxy/windows_api.h"
#include "galaxy/windows_later.h"

namespace {

HRESULT WINAPI looked_up_set_thread_description(HANDLE thread, PCWSTR name) {
    return ::galaxy::win::set_thread_description(thread, name);
}

}  // namespace

extern "C" {
// The import slot (x64 names carry no decoration).
extern const void* const __imp_SetThreadDescription;
const void* const __imp_SetThreadDescription = reinterpret_cast<const void*>(&looked_up_set_thread_description);
}
