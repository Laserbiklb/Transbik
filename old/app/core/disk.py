"""Место на диске: служебные файлы Transbik — сколько занимают и как их убрать.

Перевод, фразы и готовые страницы не трогаются никогда: удаляются только файлы, которые программа
умеет сделать заново.
  temp  — временное: копии страниц для Qwen, куски «_crops», картинки-превью, прогрев. Удаляется без потерь.
  redo  — сделанная чистка (clean, lama, результаты Qwen). Удалить можно, но если снова открыть главу
          и что-то поменять, чистка пойдёт заново (Qwen — это долго).
"""
from __future__ import annotations

import json
import os
import shutil
import time

from . import paths
from pathlib import Path


def _size(p: Path) -> int:
    if p.is_file():
        try:
            return p.stat().st_size
        except OSError:
            return 0
    total = 0
    if p.is_dir():
        for f in p.rglob("*"):
            try:
                if f.is_file():
                    total += f.stat().st_size
            except OSError:
                pass
    return total


def _temp_paths(pdir: Path) -> list[Path]:
    out = [pdir / "thumbs", pdir / "qwen" / "_crops"]
    q = pdir / "qwen"
    if q.is_dir():
        for job in q.iterdir():
            if job.is_dir() and job.name != "_crops":
                # в папке куска лежит копия страницы для ComfyUI; сам результат — в job/clean
                out += [f for f in job.iterdir() if f.is_file()]
    return [p for p in out if p.exists()]


def _redo_paths(pdir: Path) -> list[Path]:
    return [p for p in (pdir / "clean", pdir / "lama", pdir / "qwen") if p.exists()]


def _libs_temp(root: Path) -> list[Path]:
    libs = root / "libs"
    data = paths.data(root)
    out = [data / "warm", data / "recent"]
    out.append(libs / "downloads")              # недокачанный архив ComfyUI
    f = paths.logs(root) / "comfyui.log"
    if f.is_file() and _size(f) > 5 * 2**20:
        out.append(f)
    return [p for p in out if p.exists()]


def _chapter_name(pdir: Path) -> tuple[str, str]:
    try:
        d = json.loads((pdir / "project.json").read_text(encoding="utf-8"))
        src = str(d.get("src") or "")
    except Exception:
        src = ""
    name = Path(src).name if src else pdir.name.rsplit("_", 1)[0]
    return name, src


def info(root: Path, current_key: str = "") -> dict:
    root = Path(root)
    chapters = []
    base = paths.projects(root)
    if base.is_dir():
        for pdir in base.iterdir():
            if not pdir.is_dir():
                continue
            temp = sum(_size(p) for p in _temp_paths(pdir))
            redo = sum(_size(p) for p in _redo_paths(pdir)) - sum(
                _size(p) for p in _temp_paths(pdir) if "qwen" in p.parts)
            name, src = _chapter_name(pdir)
            try:
                used = (pdir / "project.json").stat().st_mtime
            except OSError:
                used = 0
            chapters.append({"key": pdir.name, "name": name, "src": src, "temp": temp, "redo": max(0, redo),
                             "used": used, "open": pdir.name == current_key})
    chapters.sort(key=lambda c: -(c["temp"] + c["redo"]))
    libs = sum(_size(p) for p in _libs_temp(root))
    temp = libs + sum(c["temp"] for c in chapters)
    redo = sum(c["redo"] for c in chapters)
    return {"temp": temp, "redo": redo, "total": temp + redo, "chapters": chapters}


def _walk(p: Path, shared: list | None = None) -> int:
    """Размер папки (быстро, через scandir). shared — сюда добавляются байты файлов, у которых есть второе имя
    (жёсткая ссылка): такие файлы место на диске второй раз не занимают."""
    total = 0
    try:
        it = os.scandir(p)
    except OSError:
        return 0
    with it:
        for e in it:
            try:
                if e.is_dir(follow_symlinks=False):
                    total += _walk(Path(e.path), shared)
                elif e.is_file(follow_symlinks=False):
                    st = e.stat(follow_symlinks=False)
                    total += st.st_size
                    if shared is not None and st.st_size > 2**20:
                        if os.name == "nt":                 # в Windows число имён даёт только полный stat
                            st = os.stat(e.path)
                        if st.st_nlink > 1:
                            shared[0] += st.st_size
            except OSError:
                pass
    return total


def folder(root: Path, svc: dict) -> dict:
    """Вся папка программы по частям — для полосы «сколько чего занято», и свободное место на диске.
    svc — результат info(): временные файлы и сделанная чистка (они лежат внутри data и libs)."""
    root = Path(root)
    libs = root / "libs"
    data = paths.data(root)
    models = root / "models"
    sh = [0]
    qwen = _walk(models / "qwen", sh)
    parts = {
        "comfy": _walk(root / "comfy"),
        "qwen": qwen,
        "models": max(0, _walk(models) - qwen),
        "cuda": _walk(libs / "ort_cuda"),
        "redo": svc["redo"],
        "temp": svc["temp"],
    }
    libs_rest = max(0, _walk(libs) - parts["cuda"] - sum(_size(p) for p in _libs_temp(root) if libs in p.parents))
    files = 0
    for f in root.iterdir() if root.is_dir() else []:
        if f.is_file():
            files += _size(f)
    parts["app"] = _walk(root / "app") + _walk(root / "python") + libs_rest + files
    in_data = sum(_size(p) for p in _libs_temp(root) if data in p.parents)
    parts["data"] = max(0, _walk(data) - svc["redo"] - (svc["temp"] - sum(_size(p) for p in _libs_temp(root)))
                       - in_data)
    try:
        du = shutil.disk_usage(root)
        free, disk_total = du.free, du.total
    except OSError:
        free = disk_total = 0
    drive = root.drive or root.anchor or "/"
    return {"parts": parts, "total": sum(parts.values()), "shared": sh[0], "free": free, "disk_total": disk_total,
            "drive": drive}


def _rm(p: Path) -> int:
    n = _size(p)
    try:
        if p.is_dir():
            shutil.rmtree(p, ignore_errors=True)
        elif p.exists():
            p.unlink()
    except OSError:
        return 0
    return n


def clean_temp(root: Path) -> int:
    """Удалить всё временное во всех главах. Возвращает, сколько байт освободилось."""
    root = Path(root)
    freed = sum(_rm(p) for p in _libs_temp(root))
    base = paths.projects(root)
    if base.is_dir():
        for pdir in base.iterdir():
            if pdir.is_dir():
                freed += sum(_rm(p) for p in _temp_paths(pdir))
    return freed


def clean_chapter(root: Path, key: str) -> int:
    """Удалить временное и сделанную чистку одной главы. project.json (фразы, перевод) остаётся."""
    pdir = paths.projects(root) / Path(key).name
    if not (pdir / "project.json").is_file():
        return 0
    return sum(_rm(p) for p in _temp_paths(pdir) + _redo_paths(pdir))


def enforce_limit(root: Path, limit_gb: float, current_key: str = "") -> int:
    """Держать служебные файлы в пределах limit_gb: сначала временное, потом чистка давно не открытых глав.
    Открытая сейчас глава и главы, открытые за последние 2 дня, не трогаются."""
    if not limit_gb or limit_gb <= 0:
        return 0
    lim = int(limit_gb * 2**30)
    d = info(root, current_key)
    if d["total"] <= lim:
        return 0
    freed = clean_temp(root)
    total = d["total"] - freed
    fresh = time.time() - 2 * 86400
    for c in sorted(d["chapters"], key=lambda c: c["used"]):
        if total <= lim:
            break
        if c["open"] or c["used"] > fresh or not c["redo"]:
            continue
        freed_c = clean_chapter(root, c["key"])
        total -= freed_c
        freed += freed_c
    return freed
