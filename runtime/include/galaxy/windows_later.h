// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Windows functions newer than Windows 7 SP1, looked up at their first call (GetProcAddress) so that the programs load on
// Windows 7 (tools/check_win7_imports.py refuses a program that imports one). Each does what the function does where
// Windows has it, else what its comment says: Windows 7's nearest call, or nothing where the call is only a hint.
#pragma once

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include "galaxy/windows_paths.h"

#include <cfgmgr32.h>
#include <processsnapshot.h>

#include <cwchar>

namespace galaxy::win {

// `name` in `folder` (a path of `length` characters, no separator at its end): the full path, or false when it is too
// long.
inline bool path_in(wchar_t (&path)[MAX_PATH], std::size_t length, const wchar_t* name) noexcept {
    const std::size_t name_length = std::wcslen(name);
    if (length == 0u || length + 1u + name_length >= MAX_PATH) {
        return false;
    }
    path[length] = L'\\';
    std::wmemcpy(path + length + 1u, name, name_length + 1u);
    return true;
}

// A system library, loaded (a handle FreeLibrary gives back). Windows 7 without KB2533623 refuses
// LOAD_LIBRARY_SEARCH_SYSTEM32 (ERROR_INVALID_PARAMETER): the file by its full path in the system folder then.
[[nodiscard]] inline HMODULE load_system_library(const wchar_t* name) noexcept {
    if (const HMODULE module = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        return module;
    }
    if (GetLastError() != ERROR_INVALID_PARAMETER) {
        return nullptr;
    }
    wchar_t path[MAX_PATH];
    const UINT folder = GetSystemDirectoryW(path, MAX_PATH);
    return folder < MAX_PATH && path_in(path, folder, name) ? LoadLibraryW(path) : nullptr;
}

// A library of the game's beside the program, its own imports from there or the system folder (APPLICATION_DIR |
// SYSTEM32); on Windows 7 without KB2533623, by its full path with the altered search order (its folder first).
[[nodiscard]] inline HMODULE load_beside_program(const wchar_t* name) noexcept {
    if (const HMODULE module = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        return module;
    }
    const DWORD refused = GetLastError();
    // From a folder of MAX_PATH characters or more, by name the system refuses the program's own folder with error 206:
    // by the \\?\ form of its full path (windows_paths.h library_path; RTQA-019, a deep install).
    if (refused == ERROR_FILENAME_EXCED_RANGE) {
        try {
            std::wstring program = ::galaxy::windows::executable_path();
            const std::size_t cut = program.find_last_of(L"\\/");
            if (cut == std::wstring::npos) {
                return nullptr;
            }
            program.resize(cut + 1u);
            return LoadLibraryExW(::galaxy::windows::library_path(program + name).c_str(), nullptr,
                                  LOAD_WITH_ALTERED_SEARCH_PATH);
        } catch (...) {
            return nullptr;
        }
    }
    if (refused != ERROR_INVALID_PARAMETER) {
        return nullptr;
    }
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0u || length >= MAX_PATH) {
        return nullptr;
    }
    std::size_t folder = length;
    while (folder > 0u && path[folder - 1u] != L'\\' && path[folder - 1u] != L'/') {
        --folder;
    }
    return folder > 1u && path_in(path, folder - 1u, name) ? LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)
                                                           : nullptr;
}

// A system library: the one already loaded, else the system folder's (kept loaded).
[[nodiscard]] inline HMODULE system_module(const wchar_t* name) noexcept {
    if (const HMODULE loaded = GetModuleHandleW(name)) {
        return loaded;
    }
    return load_system_library(name);
}

// `name` of system library `module`, as a pointer of type Fn; null where Windows has no such function.
template <typename Fn>
[[nodiscard]] inline Fn system_function(const wchar_t* module, const char* name) noexcept {
    const HMODULE loaded = system_module(module);
    return loaded != nullptr ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(loaded, name))) : nullptr;
}

// Whether Windows has Media Foundation (the N and KN editions come without it): its libraries are delay-loaded, and the
// first call into a missing one raises the loader's exception instead of failing, so everything that calls it asks here
// first. MF.dll (the list of cameras) is asked with the other two: one feature pack brings all three.
[[nodiscard]] inline bool media_foundation_present() noexcept {
    static const bool present = system_module(L"mfplat.dll") != nullptr && system_module(L"mfreadwrite.dll") != nullptr &&
                                system_module(L"mf.dll") != nullptr;
    return present;
}

// SetThreadDescription (Windows 10 1607): E_NOTIMPL before it (the thread keeps no name).
inline HRESULT set_thread_description(HANDLE thread, PCWSTR name) noexcept {
    using Fn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "SetThreadDescription");
    return call != nullptr ? call(thread, name) : E_NOTIMPL;
}

// GetThreadDescription (Windows 10 1607): E_NOTIMPL and no name before it.
inline HRESULT get_thread_description(HANDLE thread, PWSTR* name) noexcept {
    using Fn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "GetThreadDescription");
    if (call == nullptr) {
        *name = nullptr;
        return E_NOTIMPL;
    }
    return call(thread, name);
}

// SetThreadInformation (Windows 8): FALSE before it (no power-throttling request).
inline BOOL set_thread_information(HANDLE thread, THREAD_INFORMATION_CLASS kind, LPVOID value, DWORD size) noexcept {
    using Fn = BOOL(WINAPI*)(HANDLE, THREAD_INFORMATION_CLASS, LPVOID, DWORD);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "SetThreadInformation");
    return call != nullptr ? call(thread, kind, value, size) : FALSE;
}

// SetProcessInformation (Windows 8): FALSE before it.
inline BOOL set_process_information(HANDLE process, PROCESS_INFORMATION_CLASS kind, LPVOID value, DWORD size) noexcept {
    using Fn = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "SetProcessInformation");
    return call != nullptr ? call(process, kind, value, size) : FALSE;
}

// PrefetchVirtualMemory (Windows 8): FALSE before it (a hint; the pages are read when touched).
inline BOOL prefetch_virtual_memory(HANDLE process, ULONG_PTR count, PWIN32_MEMORY_RANGE_ENTRY ranges, ULONG flags) noexcept {
    using Fn = BOOL(WINAPI*)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "PrefetchVirtualMemory");
    return call != nullptr ? call(process, count, ranges, flags) : FALSE;
}

// GetSystemTimePreciseAsFileTime (Windows 8), else GetSystemTimeAsFileTime (the clock's tick, about 1-16 ms).
inline void precise_system_time(FILETIME* time) noexcept {
    using Fn = VOID(WINAPI*)(LPFILETIME);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "GetSystemTimePreciseAsFileTime");
    if (call != nullptr) {
        call(time);
    } else {
        GetSystemTimeAsFileTime(time);
    }
}

// PssCaptureSnapshot (Windows 8.1): ERROR_CALL_NOT_IMPLEMENTED before it.
inline DWORD pss_capture_snapshot(HANDLE process, PSS_CAPTURE_FLAGS flags, DWORD context_flags, HPSS* snapshot) noexcept {
    using Fn = DWORD(WINAPI*)(HANDLE, PSS_CAPTURE_FLAGS, DWORD, HPSS*);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "PssCaptureSnapshot");
    return call != nullptr ? call(process, flags, context_flags, snapshot) : ERROR_CALL_NOT_IMPLEMENTED;
}

// PssFreeSnapshot (Windows 8.1).
inline DWORD pss_free_snapshot(HANDLE process, HPSS snapshot) noexcept {
    using Fn = DWORD(WINAPI*)(HANDLE, HPSS);
    static const Fn call = system_function<Fn>(L"kernel32.dll", "PssFreeSnapshot");
    return call != nullptr ? call(process, snapshot) : ERROR_CALL_NOT_IMPLEMENTED;
}

// A device context's logical pixels per inch: Windows 7's DPI, the system's for every window.
[[nodiscard]] inline UINT device_context_dpi(HWND window) noexcept {
    const HDC dc = GetDC(window);
    const int dpi = dc != nullptr ? GetDeviceCaps(dc, LOGPIXELSX) : 0;
    if (dc != nullptr) {
        ReleaseDC(window, dc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96u;
}

// GetDpiForWindow (Windows 10 1607), else the system's DPI.
[[nodiscard]] inline UINT dpi_for_window(HWND window) noexcept {
    using Fn = UINT(WINAPI*)(HWND);
    static const Fn call = system_function<Fn>(L"user32.dll", "GetDpiForWindow");
    return call != nullptr ? call(window) : device_context_dpi(window);
}

// GetDpiForSystem (Windows 10 1607), else the screen's DPI.
[[nodiscard]] inline UINT dpi_for_system() noexcept {
    using Fn = UINT(WINAPI*)();
    static const Fn call = system_function<Fn>(L"user32.dll", "GetDpiForSystem");
    return call != nullptr ? call() : device_context_dpi(nullptr);
}

// AdjustWindowRectExForDpi (Windows 10 1607), else AdjustWindowRectEx (the system's DPI: Windows 7 scales every window by
// it).
inline BOOL adjust_window_rect_for_dpi(LPRECT rect, DWORD style, BOOL menu, DWORD extended, UINT dpi) noexcept {
    using Fn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static const Fn call = system_function<Fn>(L"user32.dll", "AdjustWindowRectExForDpi");
    return call != nullptr ? call(rect, style, menu, extended, dpi) : AdjustWindowRectEx(rect, style, menu, extended);
}

// SetProcessDpiAwarenessContext (Windows 10 1703), else SetProcessDPIAware (system DPI awareness, Windows Vista).
inline BOOL set_process_dpi_awareness_context(DPI_AWARENESS_CONTEXT context) noexcept {
    using Fn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    static const Fn call = system_function<Fn>(L"user32.dll", "SetProcessDpiAwarenessContext");
    return call != nullptr ? call(context) : SetProcessDPIAware();
}

// GetCurrentInputMessageSource (Windows 8): FALSE before it (no message is known to be injected).
inline BOOL current_input_message_source(INPUT_MESSAGE_SOURCE* source) noexcept {
    using Fn = BOOL(WINAPI*)(INPUT_MESSAGE_SOURCE*);
    static const Fn call = system_function<Fn>(L"user32.dll", "GetCurrentInputMessageSource");
    return call != nullptr ? call(source) : FALSE;
}

// Pen input's readers (Windows 8): FALSE before it, where no pointer message is sent either.
inline BOOL pointer_type(UINT32 id, POINTER_INPUT_TYPE* type) noexcept {
    using Fn = BOOL(WINAPI*)(UINT32, POINTER_INPUT_TYPE*);
    static const Fn call = system_function<Fn>(L"user32.dll", "GetPointerType");
    return call != nullptr ? call(id, type) : FALSE;
}

inline BOOL pointer_pen_info(UINT32 id, POINTER_PEN_INFO* info) noexcept {
    using Fn = BOOL(WINAPI*)(UINT32, POINTER_PEN_INFO*);
    static const Fn call = system_function<Fn>(L"user32.dll", "GetPointerPenInfo");
    return call != nullptr ? call(id, info) : FALSE;
}

inline BOOL pointer_device_rects(HANDLE device, RECT* device_rect, RECT* display_rect) noexcept {
    using Fn = BOOL(WINAPI*)(HANDLE, RECT*, RECT*);
    static const Fn call = system_function<Fn>(L"user32.dll", "GetPointerDeviceRects");
    return call != nullptr ? call(device, device_rect, display_rect) : FALSE;
}

// CM_Register_Notification (Windows 8): CR_CALL_NOT_IMPLEMENTED before it (no device-change notification).
inline CONFIGRET cm_register_notification(PCM_NOTIFY_FILTER filter, PVOID context, PCM_NOTIFY_CALLBACK callback,
                                          PHCMNOTIFICATION notification) noexcept {
    using Fn = CONFIGRET(WINAPI*)(PCM_NOTIFY_FILTER, PVOID, PCM_NOTIFY_CALLBACK, PHCMNOTIFICATION);
    static const Fn call = system_function<Fn>(L"cfgmgr32.dll", "CM_Register_Notification");
    return call != nullptr ? call(filter, context, callback, notification) : CR_CALL_NOT_IMPLEMENTED;
}

}  // namespace galaxy::win
#endif
