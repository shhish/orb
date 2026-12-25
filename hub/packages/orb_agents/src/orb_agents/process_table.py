"""Read same-UID process ancestry from macOS libproc."""

import ctypes
import os
import sys

_PROC_PIDTBSDINFO = 3
_PROC_PIDPATHINFO_MAXSIZE = 4096


class _ProcBSDInfo(ctypes.Structure):
    # Darwin's struct proc_bsdinfo, from <sys/proc_info.h>.
    _fields_ = [
        ("flags", ctypes.c_uint32),
        ("status", ctypes.c_uint32),
        ("xstatus", ctypes.c_uint32),
        ("pid", ctypes.c_uint32),
        ("ppid", ctypes.c_uint32),
        ("uid", ctypes.c_uint32),
        ("gid", ctypes.c_uint32),
        ("ruid", ctypes.c_uint32),
        ("rgid", ctypes.c_uint32),
        ("svuid", ctypes.c_uint32),
        ("svgid", ctypes.c_uint32),
        ("reserved", ctypes.c_uint32),
        ("comm", ctypes.c_char * 16),
        ("name", ctypes.c_char * 32),
        ("nfiles", ctypes.c_uint32),
        ("pgid", ctypes.c_uint32),
        ("pjobc", ctypes.c_uint32),
        ("tdev", ctypes.c_uint32),
        ("tpgid", ctypes.c_uint32),
        ("nice", ctypes.c_int32),
        ("start_sec", ctypes.c_uint64),
        ("start_usec", ctypes.c_uint64),
    ]


def _read_process_table(libproc, uid: int) -> dict[int, tuple[int, str]]:
    count = libproc.proc_listallpids(None, 0)
    if count <= 0:
        return {}
    # Allow a few forks between sizing and reading the PID list.
    pids = (ctypes.c_int * (count + 32))()
    count = libproc.proc_listallpids(pids, ctypes.sizeof(pids))
    info = _ProcBSDInfo()
    info_size = ctypes.sizeof(info)
    path = ctypes.create_string_buffer(_PROC_PIDPATHINFO_MAXSIZE)
    processes = {}
    for pid in pids[: max(0, count)]:
        if pid <= 0:
            continue
        size = libproc.proc_pidinfo(
            pid, _PROC_PIDTBSDINFO, 0, ctypes.byref(info), info_size
        )
        if size != info_size or info.pid != pid or info.uid != uid:
            continue
        # The BSD command name is short. The executable path distinguishes
        # Claude.app from CLI processes that can have the same command name.
        if libproc.proc_pidpath(pid, path, ctypes.sizeof(path)) > 0:
            command = os.fsdecode(path.value)
        else:
            command = os.fsdecode(info.comm)
        processes[pid] = (info.ppid, command)
    return processes


def read_process_table() -> dict[int, tuple[int, str]]:
    if sys.platform != "darwin":
        return {}
    libproc = ctypes.CDLL("/usr/lib/libproc.dylib")
    libproc.proc_listallpids.argtypes = [ctypes.c_void_p, ctypes.c_int]
    libproc.proc_pidinfo.argtypes = [
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_uint64,
        ctypes.c_void_p,
        ctypes.c_int,
    ]
    libproc.proc_pidpath.argtypes = [ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
    return _read_process_table(libproc, os.geteuid())
