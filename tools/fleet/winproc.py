"""winproc.py: what the lease tool asks the system about processes: whether one runs, its tree, and a job that ends with its owner.

`alive` is strict: a process counts as gone only when the system says there is none of that number. A refusal (another user's, an
elevated one) is a running process. tools/gate/measure_wait.py calls such a process gone, so it is not used here.
"""
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
for folder in (HERE, HERE.parent / "gate"):
    if str(folder) not in sys.path:
        sys.path.insert(0, str(folder))
import lockholder  # noqa: E402

WINDOWS = os.name == "nt"
# Servers a run may start that outlive it and serve others: never ended with a run's processes.
SHARED = ("adb.exe", "sccache.exe", "mspdbsrv.exe", "vctip.exe", "conhost.exe")


def _k32():
    import ctypes
    from ctypes import wintypes as wt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = wt.HANDLE
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
    k32.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    k32.CreateJobObjectW.restype = wt.HANDLE
    k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wt.LPCWSTR]
    k32.AssignProcessToJobObject.argtypes = [wt.HANDLE, wt.HANDLE]
    k32.SetInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD]
    k32.QueryInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
    return ctypes, wt, k32


def peek(path):
    """The bytes of a file of another program, which may delete or rename it while it is read. Windows refuses that to a file opened in the
    usual way: gate.py then ended with an error at its own queue file, or left its lock standing."""
    if os.name != "nt":
        with open(path, "rb") as f:
            return f.read()
    import msvcrt
    ctypes, _, k32 = _k32()
    k32.CreateFileW.restype = ctypes.c_void_p
    k32.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
                                ctypes.c_void_p]
    GENERIC_READ, SHARE_READ_WRITE_DELETE, OPEN_EXISTING = 0x80000000, 7, 3
    handle = k32.CreateFileW(str(path), GENERIC_READ, SHARE_READ_WRITE_DELETE, None, OPEN_EXISTING, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    with open(msvcrt.open_osfhandle(handle, os.O_RDONLY), "rb") as f:
        return f.read()


def alive(pid):
    if not WINDOWS:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except OSError:
            return True
        return True
    ctypes, wt, k32 = _k32()
    handle = k32.OpenProcess(0x1000, False, pid)
    if not handle:
        return ctypes.get_last_error() != 87  # ERROR_INVALID_PARAMETER: there is no such process
    try:
        code = wt.DWORD(0)
        return not k32.GetExitCodeProcess(handle, ctypes.byref(code)) or code.value == 259
    finally:
        k32.CloseHandle(handle)


started = lockholder.process_started


def processes():
    """[(pid, parent pid, program name)] of every process; None when the system does not say."""
    if not WINDOWS:
        out = subprocess.run(["ps", "-axo", "pid=,ppid=,comm="], capture_output=True, text=True)
        rows = [line.split(None, 2) for line in out.stdout.splitlines()]
        return [(int(r[0]), int(r[1]), r[2]) for r in rows if len(r) == 3]
    import yielding
    rows = yielding._snapshot(2, yielding._process_fields)
    return None if rows is None else [(r["th32ProcessID"], r["th32ParentProcessID"], r["szExeFile"]) for r in rows]


def descendants(pid, since=None, rows=None):
    """The running processes below `pid`, which may have ended itself: [(pid, name)]. A child that began before `since` (the start of
    process `pid`) is another's: the number was used again. None when the processes cannot be listed."""
    rows = processes() if rows is None else rows
    if rows is None:
        return None
    found, at, seen = [], [(pid, since)], {pid}
    while at:
        parent, begun = at.pop()
        for child, above, name in rows:
            if above != parent or child in seen:
                continue
            start = started(child)
            if begun is not None and start is not None and start < begun - 1:
                continue
            seen.add(child)
            found.append((child, name))
            at.append((child, start))
    return found


def end(pid):
    if not WINDOWS:
        try:
            os.kill(pid, 9)
        except OSError:
            return False
        return True
    _, _, k32 = _k32()
    handle = k32.OpenProcess(0x0001, False, pid)
    if not handle:
        return False
    try:
        return bool(k32.TerminateProcess(handle, 1))
    finally:
        k32.CloseHandle(handle)


class Job:
    """The processes of one run. Windows ends every one of them when this process ends, however it ends, so a lock whose holder is gone
    has nothing of that run still on the machine. Elsewhere it is a session of its own, ended by close()."""

    def __init__(self):
        self.handle = None
        self.child = None
        if WINDOWS:
            _, _, k32 = _k32()
            self.handle = k32.CreateJobObjectW(None, None)
            if not self.handle:
                raise OSError("no job object could be made")
            self._limits(0x2000)  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE

    def _limits(self, flags):
        ctypes, wt, k32 = _k32()

        class Basic(ctypes.Structure):
            _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64), ("LimitFlags", wt.DWORD), ("c", ctypes.c_size_t),
                        ("d", ctypes.c_size_t), ("e", wt.DWORD), ("f", ctypes.c_size_t), ("g", wt.DWORD), ("h", wt.DWORD)]

        class Extended(ctypes.Structure):
            _fields_ = [("Basic", Basic), ("io", ctypes.c_uint64 * 6), ("m", ctypes.c_size_t * 4)]
        info = Extended()
        info.Basic.LimitFlags = flags
        if not k32.SetInformationJobObject(self.handle, 9, ctypes.byref(info), ctypes.sizeof(info)):
            raise OSError("the job's limits could not be set")

    def start(self, command, **options):
        """Starts `command` as the job's first process: on Windows it is in the job before it runs one instruction."""
        if not WINDOWS:
            self.child = subprocess.Popen(command, start_new_session=True, **options)
            return self.child
        ctypes, wt, k32 = _k32()
        self.child = subprocess.Popen(command, creationflags=0x4, **options)  # CREATE_SUSPENDED
        handle = int(self.child._handle)
        if not k32.AssignProcessToJobObject(self.handle, handle):
            self.child.kill()
            raise OSError("the run could not be put in its job (error %d)" % ctypes.get_last_error())
        nt = ctypes.WinDLL("ntdll")
        nt.NtResumeProcess.argtypes = [wt.HANDLE]
        nt.NtResumeProcess(handle)
        return self.child

    def running(self):
        """[(pid, name)] of the job's running processes, without the shared servers."""
        if not WINDOWS:
            rows = descendants(self.child.pid) or []
            return rows
        ctypes, wt, k32 = _k32()

        class Ids(ctypes.Structure):
            _fields_ = [("assigned", wt.DWORD), ("listed", wt.DWORD), ("pids", ctypes.c_size_t * 4096)]
        ids = Ids()
        k32.QueryInformationJobObject(self.handle, 3, ctypes.byref(ids), ctypes.sizeof(ids), None)
        names = {pid: name for pid, _, name in processes() or []}
        mine = [int(ids.pids[i]) for i in range(min(ids.listed, 4096))]
        return [(pid, names.get(pid, "?")) for pid in mine if names.get(pid, "?").lower() not in SHARED and alive(pid)]

    def stop(self):
        """Ends the run's processes, the shared servers apart. Returns what was ended."""
        ended = self.running()
        for pid, _ in ended:
            end(pid)
        if self.child is not None and self.child.poll() is None:
            self.child.kill()
        return ended

    def close(self):
        """After stop(): a shared server the run started goes on."""
        if self.handle:
            self._limits(0)
            _k32()[2].CloseHandle(self.handle)
            self.handle = None
