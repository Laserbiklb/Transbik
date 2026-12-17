"""Запуск «Чистки Qwen» в ComfyUI через его API."""
from __future__ import annotations

import json
import os
import random
import re
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT: Path | None = None          # папка программы: свой ComfyUI лежит в ROOT\comfy, модели — в ROOT\models\qwen


def init(root: Path) -> None:
    global ROOT
    ROOT = Path(root)


def own_dir() -> Path:
    return ROOT / "comfy"


def qwen_models() -> Path:
    """Модели для ComfyUI (Qwen и всё, что ему нужно) — в папке программы."""
    return ROOT / "models" / "qwen"


def nodes_dir() -> Path:
    """Свои узлы ComfyUI (загрузка страницы из папки, сохранение, подгонка цвета) — часть программы."""
    return Path(__file__).resolve().parent.parent / "comfy_nodes"

# Настройки из твоего workflow «Чистка папки Qwen»
DEFAULTS = {
    "resolution": 1536,
    "steps": 25,
    "cfg": 1.0,
    "sampler": "euler",
    "scheduler": "simple",
    "threshold": 0.07,
    "grow": 12,
    "blur_radius": 6,
    "blur_sigma": 3.0,
    "cell": 48,
    "max_shift": 0.06,
    "unet": "qwen_image_2.1_int8_convrot.safetensors",
    "clip": "qwen3vl_8b_int8_convrot.safetensors",
    "vae": "qwen_image_2.1_vae_bf16.safetensors",
    "prompt": (
        "Remove all lettering from <image1>: dialogue, captions and sound effects written in letters "
        "(for example HOOMPH, BOOM, BANG, WHAM) — including large, stylized, outlined, colored, rotated or "
        "vertical letters drawn over the artwork. Restore the artwork underneath those letters naturally. "
        "Every speech bubble, thought bubble and caption box must stay: keep its shape, outline and fill color "
        "exactly, even if its color is close to the background — only the letters inside disappear, leaving "
        "the bubble empty. Keep drawn marks that are not letters: emotion marks, shock lines, squiggles, sweat "
        "drops, motion lines. Keep everything else exactly the same: characters, faces, line art, colors, "
        "shading, panel borders and composition. Do not add anything new."
    ),
    "negative": (
        "text, letters, words, numbers, captions, sound effects, sound effect lettering, leftover letters, "
        "watermark, signature, logo, missing speech bubbles, removed bubble outlines, removed emotion marks"
    ),
}


class ComfyError(Exception):
    pass


def _get(url: str, timeout: float = 5.0):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8"))


def find_server(preferred: str = "") -> str | None:
    """Работающий ComfyUI: адрес из настроек (если вписан) или тот, что запустил сам Transbik.
    Чужие ComfyUI на компьютере не ищем — у них могут не быть наших узлов и моделей."""
    urls = []
    if preferred:
        urls.append(preferred.rstrip("/"))
    if running_url():
        urls.append(running_url())
    for u in urls:
        try:
            _get(u + "/system_stats", timeout=2.0)
            return u
        except Exception:
            continue
    return None


def build_prompt(folder: str, subfolder: str, s: dict, seed: int) -> dict:
    """Тот же граф, что «Чистка папки Qwen», в формате API."""
    p: dict = {}

    def node(i, cls, **inputs):
        p[str(i)] = {"class_type": cls, "inputs": inputs}

    node(1, "LoadImageFromFolderByIndex", folder=folder, index=0)
    if str(s["unet"]).lower().endswith(".gguf"):        # «Лёгкая» модель: сжатая GGUF, грузит узел ComfyUI-GGUF
        node(451, "UnetLoaderGGUF", unet_name=s["unet"])
    else:
        node(451, "UNETLoader", unet_name=s["unet"], weight_dtype="default")
    node(453, "CLIPLoader", clip_name=s["clip"], type="qwen_image", device="default")
    node(454, "VAELoader", vae_name=s["vae"])
    node(469, "QwenImage21Cache", model=["451", 0], device="auto", dtype="default")
    node(474, "TextEncodeQwenImage21", **{
        "clip": ["453", 0], "vae": ["454", 0], "images.image_1": ["1", 0],
        "prompt": s["prompt"], "negative_prompt": s["negative"], "resolution": int(s["resolution"]),
    })
    node(458, "KSampler", model=["469", 0], positive=["474", 0], negative=["474", 1],
         latent_image=["474", 2], seed=seed, steps=int(s["steps"]), cfg=float(s["cfg"]),
         sampler_name=s["sampler"], scheduler=s["scheduler"], denoise=1.0)
    node(457, "VAEDecode", samples=["458", 0], vae=["454", 0])
    node(3, "GetImageSize", image=["1", 0])
    node(4, "ImageScale", image=["457", 0], upscale_method="lanczos", width=["3", 0], height=["3", 1], crop="disabled")
    node(52, "MatchSoftness", original=["1", 0], qwen_small=["457", 0])
    node(51, "ColorMatchToOriginal", original=["52", 0], edited=["4", 0], cell=int(s["cell"]), max_shift=float(s["max_shift"]))
    node(5, "ImageBlend", image1=["52", 0], image2=["51", 0], blend_factor=1.0, blend_mode="difference")
    node(6, "ImageBlend", image1=["51", 0], image2=["52", 0], blend_factor=1.0, blend_mode="difference")
    node(7, "ImageBlend", image1=["5", 0], image2=["6", 0], blend_factor=1.0, blend_mode="screen")
    node(8, "ImageToMask", image=["7", 0], channel="red")
    node(9, "ImageToMask", image=["7", 0], channel="green")
    node(10, "ImageToMask", image=["7", 0], channel="blue")
    node(11, "MaskComposite", destination=["8", 0], source=["9", 0], x=0, y=0, operation="add")
    node(12, "MaskComposite", destination=["11", 0], source=["10", 0], x=0, y=0, operation="add")
    node(13, "ThresholdMask", mask=["12", 0], value=float(s["threshold"]))
    node(14, "GrowMask", mask=["13", 0], expand=int(s["grow"]), tapered_corners=True)
    node(15, "MaskToImage", mask=["14", 0])
    node(16, "ImageBlur", image=["15", 0], blur_radius=int(s["blur_radius"]), sigma=float(s["blur_sigma"]))
    node(17, "ImageToMask", image=["16", 0], channel="red")
    node(19, "ImageCompositeMasked", destination=["1", 0], source=["51", 0], x=0, y=0, resize_source=False, mask=["17", 0])
    node(50, "SaveImageToFolder", images=["19", 0], folder=folder, subfolder=subfolder, filename=["1", 1])
    return p


def patch_exported(api: dict, folder: str, subfolder: str, seed: int, resolution: int | None = None) -> dict:
    """Подставить папку и зерно в workflow, который ты сам экспортировал из ComfyUI (Export API)."""
    api = json.loads(json.dumps(api))
    found_load = found_save = False
    for n in api.values():
        if not isinstance(n, dict):
            continue
        ct = n.get("class_type")
        ins = n.setdefault("inputs", {})
        if ct == "LoadImageFromFolderByIndex":
            ins["folder"], ins["index"] = folder, 0
            found_load = True
        elif ct == "SaveImageToFolder":
            ins["folder"], ins["subfolder"] = folder, subfolder
            found_save = True
        elif ct == "KSampler" and not isinstance(ins.get("seed"), list):
            ins["seed"] = seed
        elif resolution and ct == "TextEncodeQwenImage21" and not isinstance(ins.get("resolution"), list):
            ins["resolution"] = resolution
    if not (found_load and found_save):
        raise ComfyError("В файле qwen_api.json нет узлов «Страницы из папки» и «Сохранить в папку». "
                         "Экспортируй именно workflow «Чистка папки Qwen».")
    return api


def _format_error(body: str) -> str:
    try:
        d = json.loads(body)
    except Exception:
        return body[:600]
    parts = []
    err = d.get("error")
    if isinstance(err, dict):
        parts.append(str(err.get("message", "")))
    elif err:
        parts.append(str(err))
    for nid, ne in (d.get("node_errors") or {}).items():
        for e in ne.get("errors", []):
            parts.append(f"узел {nid} ({ne.get('class_type', '?')}): {e.get('message', '')} {e.get('details', '')}")
    return "; ".join(x for x in parts if x)[:900] or body[:600]


# ---------------------------------------------------------------- ход стирания по журналу ComfyUI
# ComfyUI пишет полоску шагов «13/25 [06:20<08:25, 26.46s/it]» в свой журнал (его запускает Transbik).
# Пока ждём результат, читаем её: на каком шаге Qwen и сколько ему осталось. Если ComfyUI запущен
# не нами — журнала нет, и шагов просто не видно.
_LOG: Path | None = None
STEP: dict = {}          # {"step", "total", "eta", "t"} — последний прочитанный шаг текущего задания
_TQDM = re.compile(r"(\d+)/(\d+) \[(?:(\d+):)?(\d+):(\d+)<(?:(?:(\d+):)?(\d+):(\d+)|\?)")


def _log_size() -> int:
    try:
        return _LOG.stat().st_size if _LOG else 0
    except OSError:
        return 0


def _read_step(mark: int) -> None:
    """Последняя полоска шагов в журнале после отметки mark (то есть у текущего задания)."""
    if not _LOG:
        return
    try:
        size = _LOG.stat().st_size
        if size <= mark:
            return
        with open(_LOG, "rb") as f:
            f.seek(max(mark, size - 6000))
            text = f.read().decode("utf-8", "replace")
    except OSError:
        return
    found = None
    for m in _TQDM.finditer(text):
        found = m
    if not found:
        return
    g = found.groups()
    step, total = int(g[0]), int(g[1])
    if total <= 0 or step > total:
        return
    eta = None
    if g[6] is not None:
        eta = int(g[5] or 0) * 3600 + int(g[6]) * 60 + int(g[7])
    STEP.update(step=step, total=total, eta=eta, t=time.time())


def step_text() -> str:
    """«шаг 13 из 25» для строки хода работы, если шаг свежий."""
    if STEP and time.time() - STEP.get("t", 0) < 30:
        return f"шаг {STEP['step']} из {STEP['total']}"
    return ""


def step_eta() -> int | None:
    """Сколько секунд осталось Qwen на текущем задании (по его же полоске шагов), если известно."""
    if STEP and time.time() - STEP.get("t", 0) < 30 and STEP.get("eta") is not None:
        return int(STEP["eta"])
    return None


def clean_page(server: str, page_path: Path, work: Path, settings: dict, exported: dict | None,
               tick=None, cancelled=None) -> Path:
    """Стереть текст на одной странице. Возвращает путь к результату."""
    import shutil

    job = work / page_path.stem
    if job.exists():
        shutil.rmtree(job, ignore_errors=True)
    job.mkdir(parents=True, exist_ok=True)
    shutil.copy2(page_path, job / page_path.name)
    out = job / "clean" / (page_path.stem + ".png")
    seed = random.randint(1, 2 ** 48)
    s = dict(DEFAULTS)
    s.update({k: v for k, v in (settings or {}).items() if k in DEFAULTS and v not in (None, "")})
    if exported:
        prompt = patch_exported(exported, str(job), "clean", seed,
                                resolution=int(settings["resolution"]) if settings and settings.get("resolution") else None)
    else:
        prompt = build_prompt(str(job), "clean", s, seed)
    data = json.dumps({"prompt": prompt, "client_id": "transbik"}).encode("utf-8")
    req = urllib.request.Request(server + "/prompt", data=data, headers={"Content-Type": "application/json"})
    STEP.clear()
    mark = _log_size()
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            pid = json.loads(r.read().decode("utf-8"))["prompt_id"]
    except urllib.error.HTTPError as e:
        raise ComfyError("ComfyUI не принял задание: " + _format_error(e.read().decode("utf-8", "replace")))
    except Exception as e:
        raise ComfyError(f"Нет связи с ComfyUI: {e}")
    t0 = time.time()
    fails = 0
    while True:
        if cancelled and cancelled():
            try:
                urllib.request.urlopen(urllib.request.Request(server + "/interrupt", data=b"{}"), timeout=5)
            except Exception:
                pass
            raise ComfyError("Остановлено")
        time.sleep(2.0)
        _read_step(mark)
        if tick:
            tick(time.time() - t0)
        try:
            h = _get(f"{server}/history/{pid}", timeout=10)
            fails = 0
        except Exception:
            fails += 1
            if fails > 30:
                raise ComfyError("ComfyUI перестал отвечать")
            continue
        if pid not in h:
            continue
        st = h[pid].get("status", {})
        if st.get("status_str") == "error":
            msg = ""
            for m in st.get("messages", []):
                if m and m[0] == "execution_error":
                    d = m[1]
                    msg = f"{d.get('node_type', '')}: {d.get('exception_message', '')}"
            raise ComfyError("Ошибка в ComfyUI: " + (msg or "смотри окно ComfyUI"))
        if st.get("completed") or h[pid].get("outputs") is not None:
            for _ in range(10):
                if out.is_file():
                    return out
                time.sleep(0.5)
            raise ComfyError("ComfyUI закончил, но не сохранил картинку")


# ---------------------------------------------------------------- запуск ComfyUI самим Transbik
# Если ComfyUI не запущен, а текст поверх рисунка стирать нужно, Transbik сам запускает его сервер
# в фоне (без окна ComfyUI) и закрывает при выходе. Окно ComfyUI Desktop для этого не нужно.
_PROC = None
_URL = None
FOLDERS = ("checkpoints", "classifiers", "clip_vision", "configs", "controlnet", "diffusers", "diffusion_models",
           "embeddings", "gligen", "hypernetworks", "latent_upscale_models", "loras", "model_patches",
           "audio_encoders", "photomaker", "style_models", "text_encoders", "upscale_models", "vae", "vae_approx",
           "clip", "unet", "detection")


def find_install(pref: str = "") -> dict | None:
    """Свой ComfyUI в папке программы (comfy/ComfyUI) или тот, что явно указан в настройках (comfy_dir)."""
    cands = [Path(pref)] if pref else []
    if ROOT is not None:
        cands.append(own_dir() / "ComfyUI")
    for c in cands:
        if not (c / "main.py").is_file():
            continue
        for py in (c.parent / "python_embeded" / "python.exe", c / ".venv" / "Scripts" / "python.exe",
                   c.parent / "standalone-env" / "python.exe"):
            if py.is_file():
                return {"dir": c, "python": py, "shared": None, "own": c.parent == own_dir()}
    return None


def find_legacy() -> list[Path]:
    """Папки моделей ComfyUI, установленного на компьютере отдельно (ComfyUI Desktop, portable).
    Нужны только один раз: взять оттуда уже скачанные модели Qwen, чтобы не качать их заново."""
    out = []
    for inst in _legacy_installs():
        for d in ((inst["shared"] / "models") if inst["shared"] else None, inst["dir"] / "models"):
            if d and d.is_dir() and d not in out:
                out.append(d)
    return out


def _legacy_installs() -> list[dict]:
    cands = []
    found = []
    for drive in "CDEFG":
        base = Path(f"{drive}:/Comfy-Desktop/ComfyUI-Installs")
        if base.is_dir():
            cands += [d / "ComfyUI" for d in sorted(base.iterdir()) if d.is_dir()]
        cands.append(Path(f"{drive}:/ComfyUI"))
    home = Path.home()
    cands += [home / "Documents" / "ComfyUI", home / "ComfyUI"]
    for c in cands:
        main = c / "main.py"
        if not main.is_file() or (ROOT is not None and c.parent == own_dir()):
            continue
        shared = None
        for up in (c.parent.parent.parent, c.parent.parent, c.parent):
            if (up / "ComfyUI-Shared" / "models").is_dir():
                shared = up / "ComfyUI-Shared"
                break
        found.append({"dir": c, "shared": shared})
    return found


def _alive(url: str) -> bool:
    try:
        _get(url + "/system_stats", timeout=2.0)
        return True
    except Exception:
        return False


import threading as _threading

_START_LOCK = _threading.Lock()


def start_server(work: Path, pref: str = "", tick=None, cancelled=None) -> str:
    """Запустить ComfyUI в фоне и дождаться, пока он ответит. Возвращает его адрес.
    Если его уже запускают (заранее, в фоне) — ждём тот же запуск, второй не начинаем."""
    t0 = time.time()
    while not _START_LOCK.acquire(timeout=1.0):
        if cancelled and cancelled():
            raise ComfyError("Остановлено")
        if tick:
            tick(time.time() - t0)
    try:
        return _start_server(work, pref, tick, cancelled)
    finally:
        _START_LOCK.release()


def interrupt(server: str) -> None:
    """Прервать то, что ComfyUI считает сейчас (например, разогрев)."""
    try:
        urllib.request.urlopen(urllib.request.Request(server + "/interrupt", data=b"{}"), timeout=5)
    except Exception:
        pass


def running_url() -> str | None:
    """Адрес ComfyUI, который запустил сам Transbik, если он работает."""
    return _URL if (_URL and _PROC and _PROC.poll() is None) else None


def _start_server(work: Path, pref: str = "", tick=None, cancelled=None) -> str:
    global _PROC, _URL
    import subprocess
    import socket

    if _URL and _PROC and _PROC.poll() is None and _alive(_URL):
        return _URL
    inst = find_install(pref)
    if not inst:
        raise ComfyError("ComfyUI ещё не установлен: на странице есть текст поверх рисунка, его стирает Qwen "
                         "в ComfyUI. Установить: Настройки → «ComfyUI и Qwen» → «Скачать».")
    port = 8188
    for p in range(8188, 8200):
        with socket.socket() as sk:
            if sk.connect_ex(("127.0.0.1", p)) != 0:
                port = p
                break
    args = [str(inst["python"]), "-s", str(inst["dir"] / "main.py"), "--listen", "127.0.0.1", "--port", str(port),
            "--disable-auto-launch"]
    # модели Qwen и свои узлы — из папки программы
    qm = qwen_models()
    for f in ("diffusion_models", "text_encoders", "vae"):
        (qm / f).mkdir(parents=True, exist_ok=True)
    cfg = Path(work) / "comfy_paths.yaml"
    cfg.parent.mkdir(parents=True, exist_ok=True)
    lines = ["transbik:", f"  base_path: {json.dumps(str(qm))}"]
    lines += [f"  {f}: {f}" for f in FOLDERS if (qm / f).is_dir()]
    lines += [f"  custom_nodes: {json.dumps(str(nodes_dir()))}"]
    cfg.write_text("\n".join(lines) + "\n", encoding="utf-8")
    args += ["--extra-model-paths-config", str(cfg)]
    global _LOG
    _LOG = Path(work) / "logs" / "comfyui.log"
    _LOG.parent.mkdir(parents=True, exist_ok=True)
    log = open(_LOG, "w", encoding="utf-8", errors="replace")
    print("Запускаю ComfyUI: " + " ".join(args), flush=True)
    _PROC = subprocess.Popen(args, cwd=str(inst["dir"]), stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    _kill_with_us(_PROC)
    url = f"http://127.0.0.1:{port}"
    t0 = time.time()
    while True:
        if cancelled and cancelled():
            stop_server()
            raise ComfyError("Остановлено")
        if _PROC.poll() is not None:
            raise ComfyError("ComfyUI не запустился (подробности в файле data\\logs\\comfyui.log в папке программы). "
                             "Нажми «Старт» ещё раз; если повторится — собери отчёт об ошибке.")
        if _alive(url):
            _URL = url
            print(f"ComfyUI запущен за {time.time() - t0:.0f} с: {url}", flush=True)
            return url
        if time.time() - t0 > 600:
            stop_server()
            raise ComfyError("ComfyUI не ответил за 10 минут. Нажми «Старт» ещё раз.")
        if tick:
            tick(time.time() - t0)
        time.sleep(2.0)


def _kill_with_us(proc) -> None:
    """Windows: ComfyUI закроется вместе с Transbik, даже если Transbik закроют аварийно
    (иначе он остался бы висеть в фоне и держать видеопамять)."""
    from . import children
    children.tie(proc)


def stop_server() -> None:
    """Закрыть ComfyUI, если его запускал Transbik."""
    global _PROC, _URL
    p, _PROC, _URL = _PROC, None, None
    if p and p.poll() is None:
        try:
            p.terminate()
            p.wait(timeout=10)
        except Exception:
            try:
                p.kill()
            except Exception:
                pass

