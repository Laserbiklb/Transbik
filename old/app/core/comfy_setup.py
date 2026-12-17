"""Свой ComfyUI в папке программы: скачать (официальный ComfyUI portable), распаковать, удалить.

Всё ложится в папку программы: ComfyUI — в comfy, модели Qwen — в models\\qwen, распаковщик 7-Zip — в libs\\tools,
архив на время загрузки — в libs\\downloads (после распаковки удаляется)."""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import time
from pathlib import Path

from . import children, comfy, cuda, models

RELEASE = "https://github.com/comfyanonymous/ComfyUI/releases/latest/download/{asset}"
SEVENZR = "https://www.7-zip.org/a/7zr.exe"     # консольный 7-Zip с официального сайта (около 600 КБ)
DOWNLOAD_GB = 1.9                                # размер архива
DISK_GB = 7.0                                    # сколько займёт распакованный ComfyUI
# какие папки моделей ComfyUI как называются у разных установок
ALIASES = {"diffusion_models": ("diffusion_models", "unet"), "text_encoders": ("text_encoders", "clip"),
           "vae": ("vae",)}


# Модель Qwen на выбор — под видеокарту. Файлы: папка ComfyUI → (имя, репозиторий Hugging Face, путь в нём, ГБ)
_CO = "Comfy-Org/Qwen-Image-2.1"
_VAE = ("qwen_image_2.1_vae_bf16.safetensors", _CO, "vae/qwen_image_2.1_vae_bf16.safetensors", 0.68)
TIERS = {
    "light": {"title": "Лёгкий", "files": {
        "diffusion_models": ("qwen_image_2.1_Q4_K_M.gguf", "Abiray/Qwen-Image-2.1-GGUF", "qwen_image_2.1_Q4_K_M.gguf", 4.19),
        "text_encoders": ("qwen3vl_8b_w4a8.safetensors", _CO, "text_encoders/qwen3vl_8b_w4a8.safetensors", 6.31),
        "vae": _VAE},
        "for": "видеокарта 8–12 ГБ", "note": "Сжатая модель: влезает в небольшую видеокарту, на сложном рисунке чуть хуже."},
    "std": {"title": "Стандарт", "files": {
        "diffusion_models": ("qwen_image_2.1_int8_convrot.safetensors", _CO,
                             "diffusion_models/qwen_image_2.1_int8_convrot.safetensors", 7.26),
        "text_encoders": ("qwen3vl_8b_int8_convrot.safetensors", _CO, "text_encoders/qwen3vl_8b_int8_convrot.safetensors", 9.35),
        "vae": _VAE},
        "for": "видеокарта 12–24 ГБ", "note": "Как в «Чистке папки Qwen»: почти без потерь и быстро."},
    "max": {"title": "Максимум", "files": {
        "diffusion_models": ("qwen_image_2.1_bf16.safetensors", _CO, "diffusion_models/qwen_image_2.1_bf16.safetensors", 14.23),
        "text_encoders": ("qwen3vl_8b_bf16.safetensors", _CO, "text_encoders/qwen3vl_8b_bf16.safetensors", 17.53),
        "vae": _VAE},
        "for": "видеокарта от 24 ГБ и 32 ГБ памяти", "note": "Без сжатия: самое точное, но тяжёлое."},
}


class SetupError(Exception):
    pass


def _gb(v: float) -> str:
    return f"{v:.1f}".replace(".", ",")


def _root() -> Path:
    return comfy.ROOT


def installed() -> bool:
    inst = comfy.find_install("")
    return bool(inst and inst.get("own"))


def version() -> str:
    try:
        txt = (comfy.own_dir() / "ComfyUI" / "comfyui_version.py").read_text(encoding="utf-8")
        m = re.search(r"__version__\s*=\s*['\"]([^'\"]+)", txt)
        return m.group(1) if m else ""
    except OSError:
        return ""


def nvidia() -> dict:
    """Видеокарта NVIDIA (Qwen в ComfyUI считается только на ней). Пустой словарь — нет."""
    try:
        return cuda.gpu() or {}
    except Exception:
        return {}


def asset() -> str:
    """Какая сборка нужна: свежая (CUDA 13) для драйвера 580+, иначе сборка на CUDA 12.6
    (она же — для старых видеокарт GTX 9xx/10xx, которые CUDA 13 уже не поддерживает)."""
    nv = nvidia()
    try:
        drv = int(str(nv.get("driver", "0")).split(".")[0])
    except ValueError:
        drv = 0
    old_card = bool(re.search(r"GTX\s*(9\d\d|10\d\d)|Quadro [MP]\d|TITAN X", nv.get("name", ""), re.I))
    if drv >= cuda.CUDA_DRIVER and not old_card:
        return "ComfyUI_windows_portable_nvidia.7z"
    return "ComfyUI_windows_portable_nvidia_cu126.7z"


def _need_names(settings: dict) -> dict:
    cs = dict(comfy.DEFAULTS)
    cs.update({k: v for k, v in (settings.get("comfy") or {}).items() if k in cs and v not in (None, "")})
    return {"diffusion_models": [cs["unet"]], "text_encoders": [cs["clip"]], "vae": [cs["vae"]]}


def _tier_names(tier: str) -> dict:
    return {f: [v[0]] for f, v in TIERS[tier]["files"].items()}


def current_tier(settings: dict) -> str:
    """Какая из трёх моделей выбрана сейчас ("" — своя, не из списка)."""
    cur = _need_names(settings)
    for k in TIERS:
        if _tier_names(k) == cur:
            return k
    return ""


def recommend() -> str:
    """Какую модель советовать этому компьютеру: по памяти видеокарты (и обычной памяти для «Максимума»)."""
    vram = float(nvidia().get("vram_gb") or 0)
    ram = _ram_gb()
    if vram and vram < 12:
        return "light"
    if vram >= 23 and (not ram or ram >= 31):
        return "max"
    return "std"


def _ram_gb() -> float:
    try:
        import psutil
        return round(psutil.virtual_memory().total / 2**30, 1)
    except Exception:
        pass
    if os.name == "nt":
        try:
            import ctypes

            class MS(ctypes.Structure):
                _fields_ = [("l", ctypes.c_ulong), ("m", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                            ("a", ctypes.c_ulonglong * 6)]
            st = MS()
            st.l = ctypes.sizeof(MS)
            ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(st))
            return round(st.total / 2**30, 1)
        except Exception:
            return 0.0
    return 0.0


def tiers_state(settings: dict) -> list[dict]:
    """Три модели: размер, сколько осталось скачать, есть ли уже, какая выбрана и какую советуем."""
    cur, rec = current_tier(settings), recommend()
    roots = None
    out = []
    for k, t in TIERS.items():
        left = 0.0
        legacy = False
        for folder, (name, _repo, _path, gb) in t["files"].items():
            if (comfy.qwen_models() / folder / name).is_file():
                continue
            if roots is None:
                roots = comfy.find_legacy()
            if _find_legacy_file(roots, folder, name):
                legacy = True
                continue
            left += gb
        out.append({"key": k, "title": t["title"], "for": t["for"], "note": t["note"],
                    "gb": round(sum(v[3] for v in t["files"].values()), 1), "left_gb": round(left, 1),
                    "ready": left == 0, "legacy": legacy, "current": k == cur, "recommended": k == rec})
    return out


def models_ready(settings: dict) -> bool:
    """Все файлы выбранной модели Qwen лежат в папке программы (быстрая проверка для опроса окна)."""
    return all((comfy.qwen_models() / f / n).is_file() for f, ns in _need_names(settings).items() for n in ns)


def models_state(settings: dict, names: dict | None = None) -> dict:
    """Модели Qwen: что уже лежит в папке программы, а что можно взять у ComfyUI, установленного отдельно."""
    have, legacy, missing = [], [], []
    roots = None
    for folder, names in (names or _need_names(settings)).items():
        for n in names:
            dst = comfy.qwen_models() / folder / n
            if dst.is_file():
                have.append(n)
                continue
            if roots is None:
                roots = comfy.find_legacy()
            src = _find_legacy_file(roots, folder, n)
            if src:
                legacy.append({"name": n, "folder": folder, "src": str(src), "gb": round(src.stat().st_size / 1e9, 2)})
            else:
                missing.append(n)
    return {"have": have, "legacy": legacy, "missing": missing,
            "legacy_gb": round(sum(x["gb"] for x in legacy), 1)}


def _find_legacy_file(roots: list[Path], folder: str, name: str) -> Path | None:
    for r in roots:
        for f in ALIASES[folder]:
            p = r / f / name
            if p.is_file():
                return p
    return None


def status(settings: dict) -> dict:
    nv = nvidia()
    return {"installed": installed(), "version": version(), "dir": str(comfy.own_dir()),
            "nvidia": bool(nv), "card": nv.get("name", ""), "asset": asset() if nv else "",
            "download_gb": DOWNLOAD_GB, "disk_gb": DISK_GB, "models": models_state(settings),
            "tiers": tiers_state(settings), "tier": current_tier(settings), "recommended": recommend()}


# ---------------------------------------------------------------- установка
def install(settings: dict, progress, cancelled, tier: str = "") -> dict | None:
    """progress(доля, текст). Качает ComfyUI portable, распаковывает в comfy, берёт модели Qwen у отдельного ComfyUI,
    докачивает выбранную модель (tier). Возвращает имена файлов модели, которые нужно вписать в настройки."""
    root = _root()
    if tier and tier not in TIERS:
        tier = ""
    if not installed():
        need = DOWNLOAD_GB + DISK_GB + 1
        free = shutil.disk_usage(root).free / 1e9
        if free < need:
            raise SetupError(f"На диске свободно {free:.0f} ГБ, а нужно около {need:.0f} ГБ. Освободи место и попробуй снова.")
        z = _get_7zr(progress)
        arc = _get_archive(progress)
        _extract(z, arc, progress, cancelled)
        try:
            arc.unlink()
        except OSError:
            pass
    adopt_models(settings, progress, cancelled)
    names = None
    if tier:
        adopt_models(settings, progress, cancelled, _tier_names(tier))
        get_tier(tier, progress, cancelled)
        t = TIERS[tier]["files"]
        names = {"unet": t["diffusion_models"][0], "clip": t["text_encoders"][0], "vae": t["vae"][0]}
    try:
        ensure_gguf(progress)          # маленький пакет для узла «Лёгкой» модели — ставим сразу, чтобы узел всегда грузился
    except SetupError:
        if names and names["unet"].lower().endswith(".gguf"):
            raise                      # без него «Лёгкая» модель не загрузится
    progress(1.0, "Готово")
    return names


def get_tier(tier: str, progress, cancelled) -> None:
    """Докачать файлы модели (с продолжением после обрыва и зеркалом — как остальные модели)."""
    files = TIERS[tier]["files"]
    table, todo = {}, []
    for folder, (name, repo, path, gb) in files.items():
        rel = f"qwen/{folder}/{name}"
        if (comfy.qwen_models() / folder / name).is_file():
            continue
        table[rel] = (repo, path)
        todo.append(rel)
    if not todo:
        return
    need = sum(files[r.split("/")[1]][3] for r in todo)
    free = shutil.disk_usage(_root()).free / 1e9
    if free < need + 1:
        raise SetupError(f"Для модели «{TIERS[tier]['title']}» нужно около {need:.0f} ГБ, а на диске свободно {free:.0f} ГБ.")
    title = TIERS[tier]["title"]
    sizes = [files[r.split("/")[1]][3] for r in todo]

    def prog(k, n, rel, done, total):
        if cancelled():
            raise SetupError("Остановлено")
        before = sum(sizes[:k])
        frac = (before + (done / total if total > 0 else 0) * sizes[k]) / (sum(sizes) or 1)
        progress(frac, f"Качаю модель Qwen «{title}»: {_gb(before + done / 1e9)} из {_gb(sum(sizes))} ГБ")
    models._download(_root(), todo, table, prog)


def ensure_gguf(progress=lambda f, t: None) -> None:
    """Узлу ComfyUI-GGUF (для «Лёгкой» модели) нужен пакет gguf в Python самого ComfyUI."""
    inst = comfy.find_install("")
    if not inst:
        return
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    py = str(inst["python"])
    ok = children.run([py, "-s", "-c", "import gguf"], creationflags=flags).returncode == 0
    if ok:
        return
    progress(0.99, "Ставлю пакет gguf для лёгкой модели…")
    r = children.run([py, "-s", "-m", "pip", "install", "--disable-pip-version-check", "--no-warn-script-location",
                      "gguf>=0.13.0"], text=True, creationflags=flags)
    if r.returncode != 0:
        raise SetupError("Не получилось поставить пакет gguf для лёгкой модели: " + (r.stderr or r.stdout)[-300:])


def remove_tier(tier: str, settings: dict) -> float:
    """Удалить файлы модели, кроме тех, что нужны выбранной сейчас. Возвращает, сколько ГБ освободилось."""
    keep = {n for ns in _need_names(settings).values() for n in ns}
    freed = 0.0
    for folder, (name, *_rest) in TIERS[tier]["files"].items():
        p = comfy.qwen_models() / folder / name
        if name in keep or not p.is_file():
            continue
        freed += p.stat().st_size / 1e9
        p.unlink()
    return round(freed, 1)


def _get_7zr(progress) -> Path:
    exe = _root() / "libs" / "tools" / "7zr.exe"
    if exe.is_file() and exe.stat().st_size > 100_000:
        return exe
    exe.parent.mkdir(parents=True, exist_ok=True)
    part = exe.with_suffix(".exe.part")
    progress(0.0, "Скачиваю распаковщик 7-Zip…")
    models._fetch(SEVENZR, part, lambda d, t: progress(0.0, "Скачиваю распаковщик 7-Zip…"))
    part.replace(exe)
    if os.name != "nt":
        os.chmod(exe, 0o755)
    return exe


def _get_archive(progress) -> Path:
    name = asset()
    d = _root() / "libs" / "downloads"
    d.mkdir(parents=True, exist_ok=True)
    arc = d / name
    if arc.is_file():
        return arc
    part = d / (name + ".part")

    def prog(done, total):
        frac = done / total if total > 0 else 0.0
        gb = f"{_gb(done / 1e9)} из {_gb(total / 1e9)} ГБ" if total > 0 else f"{_gb(done / 1e9)} ГБ"
        progress(0.75 * frac, f"Скачиваю ComfyUI: {gb}")
    last = None
    for tries in range(4):                       # оборвалось — продолжаем с того же места
        try:
            models._fetch(RELEASE.format(asset=name), part, prog)
            last = None
            break
        except (ConnectionError, TimeoutError, OSError) as e:
            last = e
            time.sleep(3)
    if last is not None:
        raise SetupError(f"ComfyUI не скачался: {last}. Нажми «Скачать» ещё раз — загрузка продолжится с того же места.")
    part.replace(arc)
    return arc


def _extract(z: Path, arc: Path, progress, cancelled) -> None:
    root = _root()
    tmp = root / "comfy.part"
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    progress(0.75, "Распаковываю ComfyUI…")
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    p = subprocess.Popen([str(z), "x", str(arc), f"-o{tmp}", "-y", "-bsp1", "-bso0", "-bse1"],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                         creationflags=flags)
    children.tie(p)                      # закрыли Transbik посреди распаковки — 7-Zip не остаётся работать
    tail = b""
    try:
        while True:
            chunk = p.stdout.read1(4096) if hasattr(p.stdout, "read1") else p.stdout.read(256)
            if not chunk:
                break
            tail = (tail + chunk)[-4000:]
            m = re.findall(rb"(\d{1,3})%", tail)
            if m:
                pct = min(100, int(m[-1]))
                progress(0.75 + 0.2 * pct / 100, f"Распаковываю ComfyUI: {pct}%")
            if cancelled():
                p.kill()
                raise SetupError("Остановлено")
        code = p.wait()
    finally:
        if p.poll() is None:
            p.kill()
    if code != 0:
        shutil.rmtree(tmp, ignore_errors=True)
        msg = tail.decode("utf-8", "replace").replace("\b", "").strip()[-300:]
        try:
            arc.unlink()                          # архив, скорее всего, битый — в следующий раз скачается заново
        except OSError:
            pass
        raise SetupError(f"Архив ComfyUI не распаковался ({msg}). Нажми «Скачать» ещё раз.")
    inner = tmp / "ComfyUI_windows_portable"
    if not inner.is_dir():
        dirs = [d for d in tmp.iterdir() if d.is_dir()]
        inner = dirs[0] if len(dirs) == 1 else tmp
    if not (inner / "ComfyUI" / "main.py").is_file() or not (inner / "python_embeded" / "python.exe").is_file():
        shutil.rmtree(tmp, ignore_errors=True)
        raise SetupError("В архиве ComfyUI не оказалось нужных файлов. Нажми «Скачать» ещё раз.")
    dst = comfy.own_dir()
    if dst.exists():                              # прежняя (сломанная) установка
        old = root / "comfy.old"
        shutil.rmtree(old, ignore_errors=True)
        os.replace(dst, old)
        shutil.rmtree(old, ignore_errors=True)
    os.replace(inner, dst)
    shutil.rmtree(tmp, ignore_errors=True)


def adopt_models(settings: dict, progress=lambda f, t: None, cancelled=lambda: False, names: dict | None = None) -> int:
    """Берёт модели Qwen у ComfyUI, установленного отдельно: на том же диске — жёсткой ссылкой (мгновенно,
    места не занимает, и файл останется у Transbik, даже если тот ComfyUI удалить), на другом — копией."""
    st = models_state(settings, names)
    total = sum(x["gb"] for x in st["legacy"]) or 1
    done_gb = 0.0
    n = 0
    for x in st["legacy"]:
        src = Path(x["src"])
        dst = comfy.qwen_models() / x["folder"] / x["name"]
        dst.parent.mkdir(parents=True, exist_ok=True)
        try:
            os.link(src, dst)
            n += 1
            done_gb += x["gb"]
            continue
        except OSError:
            pass
        free = shutil.disk_usage(dst.parent).free / 1e9
        if free < x["gb"] + 1:
            raise SetupError(f"Чтобы скопировать модель {x['name']} ({x['gb']} ГБ), на диске не хватает места.")
        part = dst.with_name(dst.name + ".part")
        with open(src, "rb") as fi, open(part, "wb") as fo:
            copied = 0
            while True:
                if cancelled():
                    fo.close()
                    part.unlink(missing_ok=True)
                    raise SetupError("Остановлено")
                b = fi.read(8 * 1024 * 1024)
                if not b:
                    break
                fo.write(b)
                copied += len(b)
                progress(0.95 + 0.05 * min(1.0, (done_gb + copied / 1e9) / total),
                         f"Копирую модель Qwen {x['name']}: {_gb(copied / 1e9)} из {_gb(x['gb'])} ГБ")
        os.replace(part, dst)
        n += 1
        done_gb += x["gb"]
    return n


def remove() -> None:
    comfy.stop_server()
    d = comfy.own_dir()
    if d.exists():
        old = _root() / "comfy.old"
        shutil.rmtree(old, ignore_errors=True)
        os.replace(d, old)
        shutil.rmtree(old, ignore_errors=True)
