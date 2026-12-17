"""lockholder.py: how the lock folders (gate.lock, long.lock, move.lock, landing-runner.lock, the queue's lock, measure.lock) name their
holder in holder.txt, and when that holder is gone. One reader for every lock, so that a form one lock writes is a form every reader reads.

A holder line holds `pid N` anywhere in it (`full gate of Tree@abc pid 67700; covers main x` is one), and may hold `since T pid N`: T is
the start of process N, in whole seconds since 1970 (written by this module's `named`). The last `pid N` of the line is the holder's.
A holder is gone when its process is not running, or when it runs but started at another time than `since` says (the number was used
again). A line with no `pid` is a lock taken by hand: it is never gone.
"""
import contextlib
import ctypes
import os
import pathlib
import re
import shutil
import time

HOLDER = re.compile(r"(?:\bsince (\d+) )?\bpid (\d+)\b")


def parse(text):
    """(pid, since) of a holder line: the last `pid N` of it and its `since T`, None for what the line does not give."""
    found = HOLDER.findall(text or "")
    if not found:
        return None, None
    since, pid = found[-1]
    return int(pid), (int(since) if since else None)


def read_shared(path):
    """The bytes of a lock's file, read so that its owner can delete or rename it meanwhile. Windows refuses that to a file opened in the
    usual way: a waiter that read the line of a lock made its owner leave the lock standing, or end with an error at its own queue file."""
    if os.name != "nt":
        return pathlib.Path(path).read_bytes()
    import msvcrt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateFileW.restype = ctypes.c_void_p
    k32.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
                                ctypes.c_void_p]
    GENERIC_READ, SHARE_READ_WRITE_DELETE, OPEN_EXISTING = 0x80000000, 7, 3
    handle = k32.CreateFileW(str(path), GENERIC_READ, SHARE_READ_WRITE_DELETE, None, OPEN_EXISTING, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    with open(msvcrt.open_osfhandle(handle, os.O_RDONLY), "rb") as f:
        return f.read()


def line(lock):
    """The holder line of a lock folder; `unknown` when it has none (it is being taken or freed, or was taken by hand without one)."""
    try:
        return read_shared(pathlib.Path(lock) / "holder.txt").decode("utf-8", "replace").strip()
    except OSError:
        return "unknown"


def again(act, seconds=10.0):
    """Does `act` until Windows lets it: another program may have the file open for a moment. True when it was done."""
    end = time.monotonic() + seconds
    while True:
        try:
            act()
            return True
        except FileNotFoundError:
            return False
        except OSError:
            if time.monotonic() >= end:
                raise
            time.sleep(0.02)


def drop(path):
    """Deletes one file of a lock."""
    again(lambda: os.unlink(path))


@contextlib.contextmanager
def alone(lock, seconds=30.0):
    """One process at a time looks at a dead holder's lock and takes it away: the system's own lock on a file beside it, which no ended process keeps.
    While a dead holder's lock stands nobody can take it, so what was read under this stays true until the folder is moved."""
    path = pathlib.Path(str(lock) + ".recover")
    path.parent.mkdir(parents=True, exist_ok=True)
    end = time.monotonic() + seconds
    with open(path, "a+b") as f:
        f.seek(0)
        while True:
            try:
                if os.name == "nt":
                    import msvcrt
                    msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() >= end:
                    raise
                time.sleep(0.02)
        try:
            yield
        finally:
            if os.name == "nt":
                f.seek(0)
                msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)


def remove(lock, text):
    """Takes away the lock folder whose holder line is `text`, whole and at once: it is renamed, read again, then deleted. False when the lock
    is another's by now (it gets its lock back), so that of two who find one dead holder only one takes the lock over."""
    lock = pathlib.Path(lock)
    away = lock.with_name("%s.gone-%d-%d" % (lock.name, os.getpid(), time.time_ns()))
    with alone(lock):
        if line(lock) != text or not again(lambda: os.rename(lock, away)):
            return False
        if line(away) != text:
            again(lambda: os.rename(away, lock))
            return False
    shutil.rmtree(away, ignore_errors=True)
    return True


def process_started(pid):
    """When process `pid` started, in whole seconds since 1970; None when it cannot be read (not Windows, no such process, no right)."""
    if os.name != "nt":
        return None
    from ctypes import wintypes as wt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = wt.HANDLE
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.GetProcessTimes.argtypes = [wt.HANDLE, ctypes.POINTER(wt.FILETIME), ctypes.POINTER(wt.FILETIME),
                                    ctypes.POINTER(wt.FILETIME), ctypes.POINTER(wt.FILETIME)]
    k32.GetProcessTimes.restype = wt.BOOL
    k32.CloseHandle.argtypes = [wt.HANDLE]
    handle = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return None
    try:
        created, ended, kernel, user = wt.FILETIME(), wt.FILETIME(), wt.FILETIME(), wt.FILETIME()
        if not k32.GetProcessTimes(handle, ctypes.byref(created), ctypes.byref(ended), ctypes.byref(kernel), ctypes.byref(user)):
            return None
        ticks = (created.dwHighDateTime << 32) | created.dwLowDateTime
        return int((ticks - 116444736000000000) / 1e7)
    finally:
        k32.CloseHandle(handle)


def named(pid=None):
    """`since T pid N` for process N (this one when none is given): `pid N` alone where its start cannot be read."""
    pid = os.getpid() if pid is None else pid
    since = process_started(pid)
    return ("since %d pid %d" % (since, pid)) if since is not None else ("pid %d" % pid)


def gone(text, alive, started=process_started):
    """The pid the line names when that holder is gone (its process is not running, or runs from another start than `since`), else
    None (it lives, or the line names no process: held by hand)."""
    pid, since = parse(text)
    if pid is None:
        return None
    if not alive(pid):
        return pid
    if since is not None:
        now = started(pid)
        if now is not None and abs(now - since) > 2:
            return pid
    return None
