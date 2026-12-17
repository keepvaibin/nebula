"""run_reads.py: which files a program really opens while it runs (Windows x64, no administrator, nothing installed).

    python -X utf8 -I run_reads.py [--under FOLDER] [--seconds N] -- PROGRAM [ARGUMENT ...]

The program runs as a debugged child, and so do the programs it starts. The first instruction of ntdll's file calls is `mov r10, rcx`: it is
replaced by a breakpoint, and this program does that instruction's work at each hit, so the breakpoint never has to be taken out and a
second thread cannot slip past. Every path given to those calls is kept: a file opened, a folder listed, a file asked after that is not there.
A path given relative to an open folder is kept as `?/name`.
"""
import argparse
import ctypes
import ctypes.wintypes as w
import json
import os
import struct
import subprocess
import sys
import time

K = ctypes.WinDLL("kernel32", use_last_error=True) if os.name == "nt" else None
DEBUG_PROCESS, NO_WINDOW = 0x1, 0x08000000
CONTEXT_CONTROL_INTEGER = 0x100003
CONTEXT_SIZE, AT_FLAGS, AT_RCX, AT_R8, AT_R10, AT_RIP = 1232, 0x30, 0x80, 0xB8, 0xC8, 0xF8
CONTINUE, NOT_HANDLED = 0x00010002, 0x80010001
BREAKPOINT = 0x80000003
CALLS = {b"NtCreateFile": AT_R8, b"NtOpenFile": AT_R8, b"NtQueryAttributesFile": AT_RCX, b"NtQueryFullAttributesFile": AT_RCX,
         b"NtQueryInformationByName": AT_RCX}
FIRST = b"\x4c\x8b\xd1"       # mov r10, rcx


class StartupInfo(ctypes.Structure):
    _fields_ = [("cb", w.DWORD), ("r", w.LPWSTR), ("desktop", w.LPWSTR), ("title", w.LPWSTR), ("x", w.DWORD), ("y", w.DWORD), ("xs", w.DWORD),
                ("ys", w.DWORD), ("xc", w.DWORD), ("yc", w.DWORD), ("fill", w.DWORD), ("flags", w.DWORD), ("show", w.WORD), ("cb2", w.WORD),
                ("r2", ctypes.c_void_p), ("i", w.HANDLE), ("o", w.HANDLE), ("e", w.HANDLE)]


class ProcessInfo(ctypes.Structure):
    _fields_ = [("process", w.HANDLE), ("thread", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]


def _declare():
    K.GetModuleHandleW.restype = K.GetProcAddress.restype = ctypes.c_void_p
    K.GetModuleHandleW.argtypes = [w.LPCWSTR]
    K.GetProcAddress.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    K.ReadProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
    K.WriteProcessMemory.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
    K.FlushInstructionCache.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t]
    K.GetThreadContext.argtypes = K.SetThreadContext.argtypes = [w.HANDLE, ctypes.c_void_p]
    K.WaitForDebugEvent.argtypes = [ctypes.c_void_p, w.DWORD]
    K.ContinueDebugEvent.argtypes = [w.DWORD, w.DWORD, w.DWORD]
    K.CloseHandle.argtypes = [w.HANDLE]
    K.TerminateProcess.argtypes = [w.HANDLE, w.UINT]


def _read(process, at, size):
    buffer = ctypes.create_string_buffer(size)
    return buffer.raw if at and K.ReadProcessMemory(process, at, buffer, size, None) else None


def _path(process, attributes):
    """The path of an OBJECT_ATTRIBUTES in the other process, or None."""
    head = _read(process, attributes, 24)
    if not head:
        return None
    root, name = struct.unpack_from("<QQ", head, 8)
    string = _read(process, name, 16)
    if not string:
        return None
    raw = _read(process, struct.unpack_from("<Q", string, 8)[0], struct.unpack_from("<H", string, 0)[0] or 1)
    if not raw:
        return None
    path = raw.decode("utf-16-le", "replace").replace("\\", "/")
    path = path[4:] if path.startswith("/??/") else path
    return "?/" + path if root else path


def trace(command, cwd=None, env=None, seconds=120, output=None):
    """(exit code or None when it was stopped for its time, {path opened}) of one run. `output`: a file its output goes to."""
    _declare()
    ntdll = K.GetModuleHandleW("ntdll.dll")         # at one address in every process until the PC starts again
    points = {}
    for name, register in CALLS.items():
        at = K.GetProcAddress(ntdll, name)
        if ctypes.string_at(at, 3) != FIRST:
            raise RuntimeError("%s does not begin as expected: another program has changed it" % name.decode())
        points[at] = register
    start, made = StartupInfo(), ProcessInfo()
    start.cb = ctypes.sizeof(start)
    if output is not None:
        import msvcrt
        handle = msvcrt.get_osfhandle(output.fileno())
        os.set_handle_inheritable(handle, True)
        start.flags, start.o, start.e = 0x100, handle, handle
    block = None if env is None else ctypes.create_unicode_buffer("".join("%s=%s\0" % i for i in sorted(env.items(), key=lambda i: i[0].upper())) + "\0")
    line = ctypes.create_unicode_buffer(subprocess.list2cmdline([str(c) for c in command]))
    if not K.CreateProcessW(None, line, None, None, output is not None, DEBUG_PROCESS | NO_WINDOW | 0x400, block, cwd and str(cwd), ctypes.byref(start), ctypes.byref(made)):
        raise ctypes.WinError(ctypes.get_last_error())
    event = ctypes.create_string_buffer(176)
    context = (ctypes.c_char * (CONTEXT_SIZE + 16))()
    base = (ctypes.addressof(context) + 15) & ~15
    processes, threads, found, code, end = {}, {}, set(), None, time.monotonic() + seconds
    root = made.pid
    try:
        while True:
            if not K.WaitForDebugEvent(event, 200):
                if time.monotonic() > end:
                    return None, found
                continue
            kind, pid, tid = struct.unpack_from("<III", event, 0)
            answer = CONTINUE
            if kind == 3:       # a process began: hFile, hProcess, hThread
                file, process, thread = struct.unpack_from("<QQQ", event, 16)
                processes[pid], threads[tid] = process, thread
                K.CloseHandle(file)
                for at in points:
                    K.WriteProcessMemory(process, at, b"\xcc", 1, None)
                    K.FlushInstructionCache(process, at, 1)
            elif kind == 2:     # a thread began
                threads[tid] = struct.unpack_from("<Q", event, 16)[0]
            elif kind == 6:     # a library was loaded
                K.CloseHandle(struct.unpack_from("<Q", event, 16)[0])
            elif kind == 4:
                threads.pop(tid, None)
            elif kind == 5:
                if pid == root:
                    code = struct.unpack_from("<I", event, 16)[0]
                processes.pop(pid, None)
            elif kind == 1:
                number, _, _, at = struct.unpack_from("<IIQQ", event, 16)
                if number == BREAKPOINT and at in points:
                    ctypes.memset(base, 0, CONTEXT_SIZE)
                    ctypes.c_uint32.from_address(base + AT_FLAGS).value = CONTEXT_CONTROL_INTEGER
                    if not K.GetThreadContext(threads[tid], base):
                        raise ctypes.WinError(ctypes.get_last_error())
                    path = _path(processes[pid], ctypes.c_uint64.from_address(base + points[at]).value)
                    if path:
                        found.add(path)
                    ctypes.c_uint64.from_address(base + AT_R10).value = ctypes.c_uint64.from_address(base + AT_RCX).value
                    ctypes.c_uint64.from_address(base + AT_RIP).value = at + len(FIRST)
                    if not K.SetThreadContext(threads[tid], base):
                        raise ctypes.WinError(ctypes.get_last_error())
                elif number != BREAKPOINT:
                    answer = NOT_HANDLED
            K.ContinueDebugEvent(pid, tid, answer)
            if kind == 5 and not processes:
                return code, found
            if time.monotonic() > end:
                return None, found
    finally:
        for process in processes.values():      # only what this call started
            K.TerminateProcess(process, 1)
        for pid in processes:
            K.DebugActiveProcessStop(pid)
        K.CloseHandle(made.process)
        K.CloseHandle(made.thread)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--under", default="")
    p.add_argument("--seconds", type=float, default=120)
    p.add_argument("command", nargs="+")
    args = p.parse_args()
    code, found = trace(args.command, seconds=args.seconds)
    under = args.under.replace("\\", "/").lower()
    print(json.dumps({"exit": code, "opened": sorted(f for f in found if f.lower().startswith(under) or f.startswith("?/"))}, indent=1))
    return 0 if code == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
