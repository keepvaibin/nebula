"""yielding.py: a game of a long test run stands still while a speed measure runs (mend M-030).

The soak plays two hours of one process for each renderer beside everything else, so it cannot wait for a measure between pieces.
Its runs (`luma_test.py run --yield-lock <measure.lock>`) pause instead: while the measurement lock is held, the runner suspends
every process of its own game (the one it started, each one that took its place and their children; never another process), and
resumes them when the lock is free. A run is not started while the lock is held. The paused time is not the game's: the runner
adds it to the run's limit and takes it out of the pauses it judges (luma_test.py, stalls_in).

A measure trusts a paused game only by what the system says (quiet.py): every thread of the process is suspended (`suspended`).
Windows only: elsewhere nothing is paused and no process reads as suspended.

A Pause may also stand still for an interactive session (`session`, tools/gate/interactive.py: the owner's reservation, or a Nebula
game on the player's desktop that nobody scheduled): the harness gives every run one, so no scheduled game starts or runs on the card
while a person plays on it. Nothing is ended.
"""
import os
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import lockholder  # noqa: E402
import measure_wait  # noqa: E402

# The most one run stands still in all; a lock held longer ends the run as the machine's (env), never beside the measure.
LIMIT_SECONDS = 4 * 3600.0
LOOK_SECONDS = 0.5
AGAIN_AT_MOST = 20  # suspends of one process: Windows counts at most 127 for a thread


def _kernel():
    import ctypes
    from ctypes import wintypes as wt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    nt = ctypes.WinDLL("ntdll")
    k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
    k32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
    k32.OpenThread.restype = wt.HANDLE
    k32.OpenThread.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.OpenProcess.restype = wt.HANDLE
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    nt.NtQueryInformationThread.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.ULONG, ctypes.c_void_p]
    nt.NtSuspendProcess.argtypes = [wt.HANDLE]
    nt.NtResumeProcess.argtypes = [wt.HANDLE]
    return ctypes, wt, k32, nt


def _snapshot(kind, fields):
    """The entries of a Toolhelp snapshot as (ctypes entry) readings: `fields` names each entry's layout; None when it cannot be read."""
    ctypes, wt, k32, _ = _kernel()

    class Entry(ctypes.Structure):
        _fields_ = fields(ctypes, wt)
    first, following = (("Thread32First", "Thread32Next") if kind == 4 else ("Process32FirstW", "Process32NextW"))
    snapshot = k32.CreateToolhelp32Snapshot(kind, 0)
    if not snapshot or snapshot == ctypes.c_void_p(-1).value:
        return None
    out = []
    try:
        entry = Entry()
        entry.dwSize = ctypes.sizeof(Entry)
        step = getattr(k32, first)
        step.argtypes = [wt.HANDLE, ctypes.POINTER(Entry)]
        more = step(snapshot, ctypes.byref(entry))
        step = getattr(k32, following)
        step.argtypes = [wt.HANDLE, ctypes.POINTER(Entry)]
        while more:
            out.append({name: getattr(entry, name) for name, _ in Entry._fields_})
            more = step(snapshot, ctypes.byref(entry))
    finally:
        k32.CloseHandle(snapshot)
    return out


def _thread_fields(ctypes, wt):
    return [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD), ("th32OwnerProcessID", wt.DWORD),
            ("tpBasePri", wt.LONG), ("tpDeltaPri", wt.LONG), ("dwFlags", wt.DWORD)]


def _process_fields(ctypes, wt):
    return [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD), ("th32DefaultHeapID", ctypes.c_size_t),
            ("th32ModuleID", wt.DWORD), ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
            ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD), ("szExeFile", wt.WCHAR * 260)]


def suspended(pid):
    """Whether every thread of process `pid` is suspended (it then runs nothing on the processors and sends nothing to the card).
    False when it has no thread, when one thread's count cannot be read, and on systems other than Windows."""
    if os.name != "nt":
        return False
    ctypes, _, k32, nt = _kernel()
    threads = [t["th32ThreadID"] for t in (_snapshot(4, _thread_fields) or []) if t["th32OwnerProcessID"] == pid]
    for tid in threads:
        handle = k32.OpenThread(0x0800, False, tid)  # THREAD_QUERY_LIMITED_INFORMATION
        if not handle:
            return False
        count = ctypes.c_ulong(0)
        status = nt.NtQueryInformationThread(handle, 35, ctypes.byref(count), ctypes.sizeof(count), None)  # ThreadSuspendCount
        k32.CloseHandle(handle)
        if status != 0 or count.value == 0:
            return False
    return bool(threads)


def tree_pids(roots, started=lockholder.process_started):
    """The processes `roots` and everything below them. A process counts as a child only when it did not start before its parent (a
    number the system gave again is not a child)."""
    out = [p for p in roots]
    if os.name != "nt":
        return out
    processes = _snapshot(2, _process_fields) or []
    at = 0
    while at < len(out):
        parent = out[at]
        at += 1
        for p in processes:
            child = p["th32ProcessID"]
            if p["th32ParentProcessID"] != parent or child in out or child == os.getpid():
                continue
            begun, before = started(child), started(parent)
            if begun is not None and before is not None and begun >= before:
                out.append(child)
    return out


def _on_process(pid, call):
    ctypes, _, k32, nt = _kernel()
    handle = k32.OpenProcess(0x0800, False, pid)  # PROCESS_SUSPEND_RESUME
    if not handle:
        return False
    try:
        return getattr(nt, call)(handle) == 0
    finally:
        k32.CloseHandle(handle)


def suspend(pid):
    return os.name == "nt" and _on_process(pid, "NtSuspendProcess")


def resume(pid):
    return os.name == "nt" and _on_process(pid, "NtResumeProcess")


class Pause:
    """The pauses of one run for the lock `lock`. The lock is held as tools/gate/measure_wait.py reads it: the folder is there and
    its holder runs, or names no process."""

    def __init__(self, lock, limit=LIMIT_SECONDS, every=LOOK_SECONDS, clock=time.monotonic, sleep=time.sleep, say=print, session=None):
        self.lock, self.limit, self.every, self.session = lock, limit, every, session
        self.clock, self.sleep, self.say = clock, sleep, say
        self.total = 0.0  # seconds waited or stood still so far

    def held(self):
        """The holder's line while the lock is held (or why an interactive session holds the card), else None."""
        held = measure_wait.holder_of(self.lock) if self.lock else None
        if held is None and self.session is not None:
            held = self.session() or None
        return held

    def over(self, since):
        return self.total + (self.clock() - since) > self.limit

    def wait_free(self):
        """Before a start: waits while the lock is held. False when the limit passed with it still held."""
        began = self.clock()
        why = self.held()
        if why is None:
            return True
        self.say("harness: the game is not started while a speed measure runs or a person plays (%s)" % why)
        while self.held() is not None:
            if self.over(began):
                return False
            self.sleep(self.every)
        self.total += self.clock() - began
        return True

    def stand_still(self, roots, ended, once_still=None):
        """Suspends the processes of `roots()` and below while the lock is held, then resumes them. `ended()`: the run's process is
        gone. `once_still()` is called after the first suspension (nothing of the game writes any more). Returns (seconds, True when
        the lock was freed or the process ended; False when the limit passed with the lock held)."""
        began = self.clock()
        why = self.held()
        if why is None:
            return 0.0, True
        self.say("harness: the game stands still while a speed measure runs or a person plays (%s)" % why)
        done = {}
        free = True
        try:
            first = True
            while self.held() is not None and not ended():
                if self.over(began):
                    free = False
                    break
                for pid in tree_pids(roots()):
                    if done.get(pid, 0) < AGAIN_AT_MOST and not suspended(pid) and suspend(pid):
                        done[pid] = done.get(pid, 0) + 1
                if first and once_still is not None:
                    once_still()
                first = False
                self.sleep(self.every)
        finally:
            for pid, times in done.items():
                for _ in range(times):
                    resume(pid)
        seconds = self.clock() - began
        self.total += seconds
        self.say("harness: the game goes on after %.0f s" % seconds)
        return seconds, free
