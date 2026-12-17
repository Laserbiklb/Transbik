"""Отчёт об ошибке: один zip-файл со сведениями о компьютере, журналами и настройками —
его можно просто отправить, когда что-то сломалось."""
from __future__ import annotations

import json
import os
import platform
import subprocess
import sys
import time
import zipfile

from . import paths
from pathlib import Path

TAIL = 2 * 1024 * 1024        # из каждого журнала — только последние 2 МБ
SECRET = ("tr_key", "key", "token", "api_key")


def _run(args: list[str], timeout: float = 8) -> str:
    try:
        flags = 0x08000000 if os.name == "nt" else 0       # без чёрного окна
        r = subprocess.run(args, capture_output=True, timeout=timeout, creationflags=flags)
        for enc in ("utf-8", "cp866", "cp1251"):
            try:
                return r.stdout.decode(enc).strip()
            except UnicodeDecodeError:
                continue
        return r.stdout.decode("utf-8", "replace").strip()
    except Exception as e:
        return f"(не получилось: {e})"


def _ram() -> str:
    if os.name != "nt":
        return "?"
    try:
        import ctypes

        class MS(ctypes.Structure):
            _fields_ = [("len", ctypes.c_ulong), ("load", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                        ("avail", ctypes.c_ulonglong), ("tp", ctypes.c_ulonglong), ("ap", ctypes.c_ulonglong),
                        ("tv", ctypes.c_ulonglong), ("av", ctypes.c_ulonglong), ("ex", ctypes.c_ulonglong)]
        m = MS()
        m.len = ctypes.sizeof(MS)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
        return f"{m.total / 2**30:.1f} ГБ, свободно {m.avail / 2**30:.1f} ГБ"
    except Exception:
        return "?"


def _ver(mod: str) -> str:
    try:
        m = __import__(mod)
        return getattr(m, "__version__", "есть")
    except Exception:
        return "нет"


def _mask(d):
    if isinstance(d, dict):
        return {k: ("***" if k.lower() in SECRET and v else _mask(v)) for k, v in d.items()}
    if isinstance(d, list):
        return [_mask(v) for v in d]
    return d


def system_info(root: Path, settings: dict, project=None) -> str:
    L = [f"Отчёт Transbik — {time.strftime('%Y-%m-%d %H:%M:%S')}", ""]
    L.append("== Компьютер ==")
    L.append(f"Windows: {platform.platform()}  ({platform.version()})")
    L.append(f"Процессор: {os.environ.get('PROCESSOR_IDENTIFIER') or platform.processor()}, ядер: {os.cpu_count()}")
    L.append(f"Память: {_ram()}")
    if os.name == "nt":
        L.append("Видеокарты:")
        L.append(_run(["powershell", "-NoProfile", "-Command",
                       "Get-CimInstance Win32_VideoController | ForEach-Object { '  ' + $_.Name + ' | драйвер ' + $_.DriverVersion }"]))
        smi = _run(["nvidia-smi", "--query-gpu=name,memory.total,memory.used,driver_version", "--format=csv,noheader"])
        if smi and not smi.startswith("(не"):
            L.append("NVIDIA: " + smi)
    try:
        import shutil
        du = shutil.disk_usage(root)
        L.append(f"Диск с программой: свободно {du.free / 2**30:.1f} ГБ из {du.total / 2**30:.1f} ГБ")
    except Exception:
        pass
    L += ["", "== Программа =="]
    L.append(f"Папка: {root}")
    L.append(f"Python: {sys.version.split()[0]}  ({sys.executable})")
    for m in ("numpy", "PIL", "cv2", "onnxruntime", "webview"):
        L.append(f"  {m}: {_ver(m)}")
    try:
        import onnxruntime as ort
        L.append("  onnxruntime умеет: " + ", ".join(ort.get_available_providers()))
    except Exception:
        pass
    try:
        from core import models
        for name in ("_det", "_rec"):
            m = getattr(models, name, None)
            if m is not None:
                L.append(f"  {m.name}: {m.mode or 'ещё выбирает'} (вызовов {m.calls})")
    except Exception:
        pass
    L += ["", "== ComfyUI =="]
    try:
        from core import comfy
        inst = comfy.find_install(settings.get("comfy_dir", ""))
        L.append(f"Установка: {inst['dir'] if inst else 'не установлен'}")
        try:
            L.append(f"Модели Qwen: {', '.join(sorted(p.name for p in comfy.qwen_models().rglob('*.safetensors'))) or 'нет'}")
        except Exception:
            pass
        L.append(f"Запущен программой: {comfy._URL or 'нет'}")
    except Exception as e:
        L.append(f"(не получилось: {e})")
    L.append(f"Рабочий файл Qwen: {'есть' if (root / 'qwen_api.json').is_file() else 'нет'}")
    L += ["", "== Перевод =="]
    L.append(f"Способ: {settings.get('tr_mode') or 'chatgpt'}")
    if (settings.get("tr_mode") or "") == "model":
        L.append(f"Адрес: {settings.get('tr_url') or '(по умолчанию)'}, модель: {settings.get('tr_model') or '(первая)'}")
        try:
            from core import translate
            ms = translate.models({"url": settings.get("tr_url"), "key": settings.get("tr_key")})
            L.append("Сервер отвечает, модели: " + ", ".join(ms[:10]))
        except Exception as e:
            L.append(f"Сервер не отвечает: {e}")
    L += ["", "== Открытая глава =="]
    if project is None:
        L.append("ничего не открыто")
    else:
        try:
            st = project.stats()
            pages = project.data.get("pages", [])
            L.append(f"Папка: {project.src}")
            L.append(f"Картинок: {len(project.files())}, разобрано страниц: {len(pages)}, "
                     f"фраз: {st['total']}, переведено: {st['translated']}")
            L.append(f"Настройки главы: {json.dumps(project.data.get('opts', {}), ensure_ascii=False)}")
        except Exception as e:
            L.append(f"(не получилось: {e})")
    return "\n".join(L) + "\n"


def _tail(p: Path) -> bytes:
    with open(p, "rb") as f:
        f.seek(0, 2)
        n = f.tell()
        f.seek(max(0, n - TAIL))
        data = f.read()
    return ("...(начало обрезано)...\n".encode("utf-8") + data) if n > TAIL else data


def build(root: Path, settings: dict, project=None) -> Path:
    out_dir = paths.data(root) / "Отчёты"
    out_dir.mkdir(parents=True, exist_ok=True)
    z = out_dir / f"Transbik-отчёт-{time.strftime('%Y-%m-%d_%H-%M-%S')}.zip"
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("сведения.txt", system_info(root, settings, project))
        lg = paths.logs(root)
        for p in (lg / "transbik.log", lg / "transbik.old.log", lg / "transbik-gpu.log", lg / "comfyui.log"):
            if p.is_file():
                try:
                    zf.writestr(p.name, _tail(p))
                except OSError:
                    pass
        zf.writestr("settings.json", json.dumps(_mask(settings), ensure_ascii=False, indent=1))
        if project is not None:
            pj = Path(project.dir) / "project.json"
            if pj.is_file():
                try:
                    zf.writestr("project.json", _tail(pj))
                except OSError:
                    pass
    # старые отчёты не копим: оставляем пять последних
    for old in sorted(out_dir.glob("Transbik-отчёт-*.zip"))[:-5]:
        try:
            old.unlink()
        except OSError:
            pass
    return z
