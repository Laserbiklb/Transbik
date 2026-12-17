"""Ускорение на видеокарте NVIDIA (CUDA) — по образцу LasSubbik.

Дополнение (onnxruntime-gpu и библиотеки NVIDIA, около 1,3 ГБ) скачивается один раз в libs/ort_cuda.
Считает отдельный процесс ort_worker.py: в процессе программы уже загружен onnxruntime-directml,
а две версии onnxruntime в одном процессе не уживаются. Не завелась CUDA — всё считается как раньше
(DirectML или процессор), а дополнение удаляется, чтобы не лежало зря.
"""
from __future__ import annotations

import json
import os
import pickle
import shutil
import struct
import subprocess
import sys
import threading
import urllib.request
import zipfile
from pathlib import Path

ROOT: Path | None = None
CUDA_DRIVER = 580              # CUDA 13 работает с драйвером NVIDIA не старше этого
CUDA_PARTS = {"nvidia-cuda-runtime": 13, "nvidia-cuda-nvrtc": 13, "nvidia-nvjitlink": 13, "nvidia-cublas": 13,
              "nvidia-cufft": 12, "nvidia-curand": 10, "nvidia-cudnn-cu13": 9}
_failed = ""                   # почему CUDA не завелась в этом сеансе
_worker = None
_lock = threading.RLock()
_gpu_info: dict | None = None


def init(root: Path) -> None:
    global ROOT
    ROOT = root


def _dir() -> Path:
    return (ROOT or Path(".")) / "libs" / "ort_cuda"


def _mark() -> Path:
    return _dir() / "installed.txt"


def shared_nvidia() -> Path | None:
    """Раньше библиотеки NVIDIA брались у LasSubbik. Теперь всё лежит в папке программы: качаем своё."""
    return None


def adopt_shared(stage=lambda t: None) -> None:
    """Дополнение, поставленное прежней версией, брало библиотеки NVIDIA (около 1 ГБ) из папки LasSubbik.
    Копируем их к себе, чтобы дополнение не зависело от другой программы."""
    sh = _uses_shared()
    if sh is None:
        return
    src, dst = sh / "nvidia", _dir() / "nvidia"
    try:
        if src.is_dir() and not dst.is_dir():
            stage("Копирую библиотеки NVIDIA в папку программы (около 1 ГБ, один раз)…")
            tmp = Path(str(dst) + ".part")
            shutil.rmtree(tmp, ignore_errors=True)
            shutil.copytree(src, tmp)
            os.replace(tmp, dst)
        if dst.is_dir():
            lines = [l for l in _mark().read_text(encoding="utf-8").splitlines() if not l.startswith("nvidia: ")]
            _mark().write_text("\n".join(lines), encoding="utf-8")
    except OSError as e:
        print(f"Не получилось скопировать библиотеки NVIDIA: {e}", flush=True)


def _uses_shared() -> Path | None:
    """Чьи библиотеки NVIDIA взяты при установке (записано в installed.txt)."""
    try:
        for line in _mark().read_text(encoding="utf-8").splitlines():
            if line.startswith("nvidia: "):
                return Path(line[8:].strip())
    except OSError:
        pass
    return None


def ready() -> bool:
    """Дополнение скачано (и, если библиотеки NVIDIA взяты у LasSubbik, они всё ещё там)."""
    if sys.platform != "win32" or not _mark().is_file():
        return False
    sh = _uses_shared()
    return sh is None or (sh / "nvidia").is_dir()


def usable() -> bool:
    """Можно считать на CUDA: дополнение есть и в этом сеансе не ломалось."""
    return ready() and not _failed and not os.environ.get("TRANSBIK_CPU")


def failed() -> str:
    return _failed


def gpu() -> dict:
    """Видеокарта NVIDIA и версия драйвера (через nvidia-smi). Пустой словарь — NVIDIA нет."""
    global _gpu_info
    if _gpu_info is not None:
        return _gpu_info
    info = {}
    if sys.platform == "win32":
        try:
            flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
            out = subprocess.run(["nvidia-smi", "--query-gpu=name,driver_version,memory.total",
                                  "--format=csv,noheader,nounits"],
                                 capture_output=True, text=True, timeout=8, creationflags=flags).stdout.strip()
            if out:
                parts = [x.strip() for x in out.splitlines()[0].split(",")]
                info = {"name": parts[0], "driver": parts[1] if len(parts) > 1 else ""}
                try:
                    info["vram_gb"] = round(float(parts[2]) / 1024, 1)   # память видеокарты
                except (IndexError, ValueError):
                    pass
        except Exception:
            info = {}
    _gpu_info = info
    return info


def possible() -> bool:
    """Видеокарта NVIDIA со свежим драйвером: CUDA-дополнение имеет смысл."""
    try:
        return int(str(gpu().get("driver", "0")).split(".")[0]) >= CUDA_DRIVER
    except ValueError:
        return False


# ---------------------------------------------------------------- скачивание
def _pypi(name: str, version: str = "") -> dict:
    url = f"https://pypi.org/pypi/{name}/{version + '/' if version else ''}json"
    with urllib.request.urlopen(url, timeout=40) as resp:
        return json.load(resp)


def _version_key(v: str) -> list:
    return [int(x) if x.isdigit() else -1 for x in v.replace("rc", ".-1.").split(".")]


def _wheels(nvidia: bool = True) -> list[dict]:
    """Какие файлы скачать: onnxruntime-gpu под эту версию Python и CUDA 13, плюс библиотеки NVIDIA под Windows."""
    py = f"cp{sys.version_info.major}{sys.version_info.minor}"
    info = _pypi("onnxruntime-gpu")
    wheels = []
    for version in sorted(info["releases"], key=_version_key, reverse=True)[:8]:
        files = [f for f in info["releases"][version] if f["filename"].endswith(f"{py}-{py}-win_amd64.whl")]
        if not files:
            continue
        needs = " ".join(_pypi("onnxruntime-gpu", version)["info"].get("requires_dist") or [])
        if "nvidia-cuda-runtime~=13" in needs:
            wheels.append(files[0])
            break
    if not wheels:
        raise RuntimeError("Не нашлось onnxruntime-gpu с CUDA 13 для этой версии Python.")
    for name, major in (CUDA_PARTS.items() if nvidia else ()):
        releases = _pypi(name)["releases"]
        found = None
        for version in sorted(releases, key=_version_key, reverse=True):
            if "rc" in version or not version.startswith(f"{major}."):
                continue
            found = next((f for f in releases[version] if f["filename"].endswith("win_amd64.whl")), None)
            if found:
                break
        if found is None:
            raise RuntimeError(f"Не нашлось {name} {major}.x для Windows.")
        wheels.append(found)
    return wheels


def install(progress, cancelled=lambda: False) -> None:
    """Скачать и распаковать дополнение CUDA. progress(доля 0..1, текст)."""
    global _failed
    progress(0.0, "Ищу дополнение CUDA…")
    shared = shared_nvidia()
    wheels = _wheels(nvidia=shared is None)
    total = sum(w["size"] for w in wheels) or 1
    tools = _dir().parent
    tools.mkdir(parents=True, exist_ok=True)
    fresh = Path(str(_dir()) + ".new")
    shutil.rmtree(fresh, ignore_errors=True)
    done = 0
    for w in wheels:
        archive = tools / w["filename"]
        if archive.is_file() and archive.stat().st_size == w["size"]:
            done += w["size"]
            continue
        part = archive.with_suffix(".part")
        have = part.stat().st_size if part.is_file() else 0
        req = urllib.request.Request(w["url"], headers={"User-Agent": "Transbik/1.0",
                                                         **({"Range": f"bytes={have}-"} if have else {})})
        with urllib.request.urlopen(req, timeout=60) as resp, open(part, "ab" if have else "wb") as out:
            if have and resp.status != 206:          # сервер не умеет докачку — с начала
                out.seek(0)
                out.truncate()
                have = 0
            done += have
            while True:
                if cancelled():
                    raise RuntimeError("Остановлено")
                chunk = resp.read(1 << 20)
                if not chunk:
                    break
                out.write(chunk)
                done += len(chunk)
                progress(min(0.92, done / total * 0.92), f"Дополнение CUDA: {done // 2**20} из {total // 2**20} МБ")
        part.replace(archive)
    progress(0.93, "Распаковка дополнения CUDA…")
    for w in wheels:
        with zipfile.ZipFile(tools / w["filename"]) as z:
            z.extractall(fresh)
    shutil.rmtree(_dir(), ignore_errors=True)
    os.replace(fresh, _dir())
    for w in wheels:
        try:
            (tools / w["filename"]).unlink()
        except OSError:
            pass
    _mark().write_text("\n".join([w["filename"] for w in wheels] + ([f"nvidia: {shared}"] if shared else [])),
                       encoding="utf-8")
    _failed = ""
    progress(1.0, "Дополнение CUDA готово")


def remove(reason: str = "") -> None:
    """Убрать дополнение (не завелось или пользователь попросил)."""
    global _worker
    with _lock:
        if _worker:
            _worker.close()
            _worker = None
    shutil.rmtree(_dir(), ignore_errors=True)
    if reason:
        print(f"CUDA: дополнение удалено — {reason}", flush=True)


def _fail(reason: str) -> None:
    """CUDA не завелась: в этом сеансе больше не пробуем; дополнение удаляем, если не запустилось вообще."""
    global _failed, _worker
    _failed = reason or "не запустилась"
    print(f"CUDA: {reason}. Дальше считаю как раньше.", flush=True)
    with _lock:
        if _worker:
            _worker.close()
            _worker = None


def _tie(proc) -> None:
    try:
        from . import children
        children.tie(proc)
    except Exception:
        pass


# ---------------------------------------------------------------- помощник
class _Worker:
    def __init__(self) -> None:
        env = dict(os.environ)
        env["PYTHONPATH"] = str(_dir()) + os.pathsep + env.get("PYTHONPATH", "")
        sh = _uses_shared()
        if sh:
            env["TRANSBIK_NVIDIA"] = str(sh)       # библиотеки NVIDIA — из LasSubbik
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        log = (ROOT or Path(".")) / "data" / "logs" / "transbik-gpu.log"
        log.parent.mkdir(parents=True, exist_ok=True)
        self.log = open(log, "ab")
        self.proc = subprocess.Popen([sys.executable, "-u", str(Path(__file__).with_name("ort_worker.py"))],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, env=env,
                                     creationflags=flags)
        _tie(self.proc)                  # закроется вместе с Transbik и не будет держать видеопамять
        r = self._read()
        if not r or not r.get("ok"):
            self.close()
            raise RuntimeError((r or {}).get("error") or "помощник не запустился")

    def _read(self):
        head = self.proc.stdout.read(4)
        if len(head) < 4:
            return None
        n = struct.unpack("<I", head)[0]
        return pickle.loads(self.proc.stdout.read(n))

    def ask(self, msg: dict) -> dict:
        data = pickle.dumps(msg, protocol=5)
        self.proc.stdin.write(struct.pack("<I", len(data)) + data)
        self.proc.stdin.flush()
        r = self._read()
        if r is None:
            raise RuntimeError("помощник CUDA перестал отвечать")
        if not r.get("ok"):
            raise RuntimeError(r.get("error") or "ошибка")
        return r

    def close(self) -> None:
        try:
            self.proc.stdin.close()
            self.proc.wait(timeout=5)
        except Exception:
            try:
                self.proc.kill()
            except Exception:
                pass
        try:
            self.log.close()
        except Exception:
            pass


def _get_worker() -> _Worker:
    global _worker
    with _lock:
        if _worker is None or _worker.proc.poll() is not None:
            try:
                _worker = _Worker()
            except Exception as e:
                # совсем не запустилось (драйвер, библиотеки) — 1,3 ГБ на диске ни к чему
                _fail(str(e))
                remove(str(e))
                raise
        return _worker


class _IO:
    def __init__(self, name, shape, type_):
        self.name, self.shape, self.type = name, shape, type_


class Session:
    """Модель на CUDA с тем же видом, что у onnxruntime.InferenceSession (run, get_inputs, get_outputs)."""

    def __init__(self, path: Path | str):
        with _lock:
            r = _get_worker().ask({"op": "load", "path": str(path)})
        self.key = r["key"]
        self._in = [_IO(*x) for x in r["inputs"]]
        self._out = [_IO(*x) for x in r["outputs"]]

    def get_inputs(self):
        return self._in

    def get_outputs(self):
        return self._out

    def run(self, names, feed: dict):
        import numpy as np
        with _lock:
            return _get_worker().ask({"op": "run", "key": self.key, "names": names,
                                      "feed": {k: np.ascontiguousarray(v) for k, v in feed.items()}})["out"]


def session(path: Path | str) -> Session | None:
    """Модель на CUDA или None (дополнения нет, или CUDA не заводится — тогда считаем как раньше)."""
    if not usable():
        return None
    try:
        return Session(path)
    except Exception as e:
        if not _failed:
            _fail(str(e))
        return None
