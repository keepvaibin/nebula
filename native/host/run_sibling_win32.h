// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One program of the Windows x64 host running another in its place (host_entry_win32.cpp): the AVX2 host's entry on
// a CPU without x86-64-v3 (<name>-x86-64-v2.exe), and the Direct3D 12 host's hand-off to Direct3D 11 (host_main.cpp,
// NebulaD11). Runs `path` with this process's command line, startup information, inherited handles, environment
// and working folder in a job that ends it when this process ends, waits for it and stores its exit code: a caller
// that waits on this process sees one lifetime and one code. False when it did not start or was lost (it could not be
// put in the job, resumed, waited for or its code read: P-273); the child is ended then, and GetLastError says why.
// Only kernel32: callable before the C runtime starts.
#pragma once

#if defined(_WIN32) && defined(_M_X64)
extern "C" int nebula_run_sibling(const wchar_t* path, unsigned long* exit_code);
// nebula_run_sibling with `more` added at the end of the command line (a later launch argument wins): what this start
// took that the other program cannot take again (Dev Mode's session file).
extern "C" int nebula_run_sibling_adding(const wchar_t* path, const wchar_t* more, unsigned long* exit_code);

// The four calls the start checks, as kernel32 gives them (Windows' BOOL, HANDLE, DWORD): a test replaces them to make
// each one fail. Null takes kernel32's.
struct NebulaSiblingCalls {
    int (*assign)(void* job, void* process);                 // AssignProcessToJobObject
    unsigned long (*resume)(void* thread);                   // ResumeThread
    unsigned long (*wait)(void* handle, unsigned long ms);   // WaitForSingleObject
    int (*exit_code)(void* process, unsigned long* code);    // GetExitCodeProcess
};
extern "C" int nebula_run_sibling_with(const wchar_t* path, unsigned long* exit_code, const NebulaSiblingCalls* calls);
#endif
