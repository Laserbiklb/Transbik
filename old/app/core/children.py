"""Программы, которые запускает Transbik (ComfyUI, помощник видеокарты, распаковка 7-Zip, установка пакетов),
закрываются вместе с ним — и при обычном закрытии окна, и если Transbik упадёт или его закроют силой.

В Windows для этого есть «задание» (job object) с флагом «закрыть всё, когда закрыто задание»: задание держит
сам Transbik, и когда его процесса не станет, Windows сама закроет всех, кто в задании. Программы, которые
открывает пользователь (Photoshop, Проводник), сюда не попадают — только то, что программа запускает для себя."""
from __future__ import annotations

import os
import threading

_JOB = None
_LOCK = threading.Lock()


def _job():
    global _JOB
    if _JOB is not None:
        return _JOB
    import ctypes
    from ctypes import wintypes

    k32 = ctypes.windll.kernel32
    k32.CreateJobObjectW.restype = wintypes.HANDLE

    class BASIC(ctypes.Structure):
        _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64), ("LimitFlags", wintypes.DWORD),
                    ("c", ctypes.c_size_t), ("d", ctypes.c_size_t), ("e", wintypes.DWORD),
                    ("f", ctypes.c_size_t), ("g", wintypes.DWORD), ("h", wintypes.DWORD)]

    class IO(ctypes.Structure):
        _fields_ = [("x", ctypes.c_uint64 * 6)]

    class EXT(ctypes.Structure):
        _fields_ = [("Basic", BASIC), ("Io", IO), ("p1", ctypes.c_size_t), ("p2", ctypes.c_size_t),
                    ("p3", ctypes.c_size_t), ("p4", ctypes.c_size_t)]

    job = k32.CreateJobObjectW(None, None)
    if not job:
        return None
    info = EXT()
    info.Basic.LimitFlags = 0x2000              # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not k32.SetInformationJobObject(wintypes.HANDLE(job), 9, ctypes.byref(info), ctypes.sizeof(info)):
        k32.CloseHandle(wintypes.HANDLE(job))
        return None
    _JOB = job                                   # держим до конца работы Transbik — не закрываем
    return _JOB


def tie(proc) -> None:
    """Привязать запущенный процесс к Transbik: закроется вместе с ним. Всё, что этот процесс запустит
    потом сам (ComfyUI, pip), тоже попадает в задание."""
    if os.name != "nt" or proc is None:
        return
    try:
        import ctypes
        from ctypes import wintypes

        k32 = ctypes.windll.kernel32
        k32.OpenProcess.restype = wintypes.HANDLE
        with _LOCK:
            job = _job()
        if not job:
            return
        h = k32.OpenProcess(0x0101, False, proc.pid)     # PROCESS_TERMINATE | PROCESS_SET_QUOTA
        if h:
            k32.AssignProcessToJobObject(wintypes.HANDLE(job), wintypes.HANDLE(h))
            k32.CloseHandle(wintypes.HANDLE(h))
    except Exception:
        pass


def run(args: list, **kw):
    """Как subprocess.run(..., capture_output=True), но процесс закроется вместе с Transbik."""
    import subprocess

    text = kw.pop("text", False)
    p = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL,
                         text=text, **kw)
    tie(p)
    out, err = p.communicate()
    return subprocess.CompletedProcess(args, p.returncode, out, err)
