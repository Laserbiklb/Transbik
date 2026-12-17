"""Transbik — перевод главы комикса. Запускается через Transbik.bat."""
from __future__ import annotations

import hashlib
import json
import re
import os
import subprocess
import sys
import threading
import time
import traceback
_T0 = time.perf_counter()      # замер скорости запуска (для сравнения с Transbik 2)
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

APP = Path(__file__).resolve().parent
ROOT = APP.parent
DATA = ROOT / "data"          # всё своё: настройки, «Проекты», недавние главы, журналы (обновление его не трогает)
LOGS = DATA / "logs"
sys.path.insert(0, str(APP))


def _ms_since_process_start() -> int:
    """Сколько миллисекунд прошло с запуска процесса программы. Только для замера скорости, ни на что не влияет."""
    try:
        if os.name == "nt":
            import ctypes
            from ctypes import wintypes
            k = ctypes.windll.kernel32
            created, ended, kern, user, now = (wintypes.FILETIME() for _ in range(5))
            k.GetCurrentProcess.restype = wintypes.HANDLE
            k.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
            if k.GetProcessTimes(k.GetCurrentProcess(), ctypes.byref(created), ctypes.byref(ended),
                                 ctypes.byref(kern), ctypes.byref(user)):
                k.GetSystemTimeAsFileTime(ctypes.byref(now))
                ticks = lambda t: (t.dwHighDateTime << 32) | t.dwLowDateTime
                return int((ticks(now) - ticks(created)) / 10000)
    except Exception:
        pass
    return int((time.perf_counter() - _T0) * 1000)


def _stage(text: str) -> None:
    """Что сейчас делается при запуске — заставка Transbik.exe показывает это вместо «Запускаю…»,
    чтобы долгий запуск не казался зависшим. Пустая строка — запуск закончился."""
    try:
        f = ROOT / "libs" / "startup.txt"
        if text:
            f.parent.mkdir(exist_ok=True)
            f.write_text(text, encoding="utf-8")
        elif f.exists():
            f.unlink()
    except Exception:
        pass


_stage("Загружаю части программы…")
from core import fonts as fontlib
from core import comfy, comfy_setup, cuda, disk, lama, models, notify, recent, report, sam, spell, translate, typeset, watermark  # noqa: E402
from core.project import Cancelled, Project  # noqa: E402

PORT = int(os.environ.get("TRANSBIK_PORT", "8765"))
SETTINGS = DATA / "settings.json"
comfy.init(ROOT)
STATE = {"project": None}
JOB = {"running": False, "title": "", "done": 0, "total": 0, "msg": "", "error": "", "result": None,
       "cancel": False, "id": 0, "started": 0.0, "ended": 0.0, "page": None, "pages": None}
LOCK = threading.Lock()


_SET_LOCK = threading.RLock()
_SET_CACHE: dict = {"key": None, "text": ""}


def load_settings() -> dict:
    """Настройки из settings.json. Файл читается заново, только если он изменился, а чтение и запись
    не пересекаются: иначе опрос окна раз в секунду мог прочитать недописанный файл и на миг «сбросить»
    настройки (например, выключить мастерскую)."""
    with _SET_LOCK:
        try:
            st = SETTINGS.stat()
            key = (st.st_mtime_ns, st.st_size)
            if key != _SET_CACHE["key"]:
                _SET_CACHE["text"] = SETTINGS.read_text(encoding="utf-8")
                _SET_CACHE["key"] = key
            return json.loads(_SET_CACHE["text"])
        except Exception:
            return {}


def save_settings(s: dict) -> None:
    text = json.dumps(s, ensure_ascii=False, indent=1)
    with _SET_LOCK:
        tmp = SETTINGS.with_suffix(".json.tmp")
        tmp.write_text(text, encoding="utf-8")
        for k in range(20):              # целиком и сразу: другой процесс не увидит полфайла
            try:
                tmp.replace(SETTINGS)
                break
            except PermissionError:      # Windows: файл на миг занят антивирусом или редактором
                if k == 19:
                    SETTINGS.write_text(text, encoding="utf-8")
                    tmp.unlink(missing_ok=True)
                time.sleep(0.03)
        _SET_CACHE["key"] = None


def ps_dialog(script: str) -> str:
    """Системное окно выбора папки или файла (через PowerShell)."""
    if os.name != "nt":
        return ""
    full = ("[Console]::OutputEncoding=[Text.Encoding]::UTF8;"
            "Add-Type -AssemblyName System.Windows.Forms;"
            "$f=New-Object System.Windows.Forms.Form;$f.TopMost=$true;$f.ShowInTaskbar=$false;"
            "$f.WindowState='Minimized';$f.Show();$f.Hide();" + script + ";$f.Dispose()")
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-STA", "-Command", full], capture_output=True, stdin=subprocess.DEVNULL,
                           timeout=600, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return r.stdout.decode("utf-8", "replace").strip()
    except Exception:
        return ""


NATIVE = {"win": None, "webview": None, "frameless": False, "hwnd": 0}   # собственное окно программы, если оно открыто

_PICKER_CS = r"""
using System;
using System.Runtime.InteropServices;
public static class TransbikFolderPicker {
    [ComImport, Guid("DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7")]
    private class FileOpenDialog { }
    [ComImport, Guid("42f85136-db7e-439c-85f1-e4075d135fc8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IFileDialog {
        [PreserveSig] int Show(IntPtr parent);
        void SetFileTypes(); void SetFileTypeIndex(); void GetFileTypeIndex(); void Advise(); void Unadvise();
        void SetOptions(uint fos); void GetOptions(out uint fos);
        void SetDefaultFolder(); void SetFolder(IShellItem psi); void GetFolder(); void GetCurrentSelection();
        void SetFileName(); void GetFileName();
        void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string title);
        void SetOkButtonLabel(); void SetFileNameLabel();
        void GetResult(out IShellItem item);
    }
    [ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellItem {
        void BindToHandler(); void GetParent();
        void GetDisplayName(uint sigdn, [MarshalAs(UnmanagedType.LPWStr)] out string name);
    }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = true)]
    private static extern int SHCreateItemFromParsingName(string path, IntPtr pbc, ref Guid riid, out IShellItem item);
    public static string Show(IntPtr owner, string title, string start) {
        IFileDialog d = (IFileDialog)new FileOpenDialog();
        d.SetOptions(0x20 | 0x40 | 0x800);
        d.SetTitle(title);
        if (!String.IsNullOrEmpty(start)) {
            Guid iid = new Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE");
            IShellItem si;
            if (SHCreateItemFromParsingName(start, IntPtr.Zero, ref iid, out si) == 0) d.SetFolder(si);
        }
        if (d.Show(owner) != 0) return "";
        IShellItem it; d.GetResult(out it);
        string p; it.GetDisplayName(0x80058000, out p);
        return p;
    }
}
"""


def _start_dir() -> str:
    """С какой папки открывать выбор: рядом с прошлой главой."""
    last = load_settings().get("last", "")
    for p in (os.path.dirname(last.rstrip("\\/")) if last else "", last):
        if p and os.path.isdir(p):
            return p
    return ""


def pick_folder() -> str:
    """Выбор папки с главой: современное окно Windows (как в Проводнике)."""
    start = _start_dir()
    win, wv = NATIVE["win"], NATIVE["webview"]
    if win is not None:
        try:
            r = win.create_file_dialog(wv.FileDialog.FOLDER, directory=start)
            return str(r[0]) if r else ""
        except Exception:
            traceback.print_exc()
    if os.name != "nt":
        return ""
    # Окно программы открыто через браузер: то же современное окно выбора, но через PowerShell.
    import base64
    script = ("[Console]::OutputEncoding=[Text.Encoding]::UTF8;$ErrorActionPreference='Stop';"
              "try{Add-Type -AssemblyName System.Windows.Forms;Add-Type -TypeDefinition @'\n" + _PICKER_CS + "\n'@;"
              "$f=New-Object System.Windows.Forms.Form;$f.TopMost=$true;$f.ShowInTaskbar=$false;"
              "$f.WindowState='Minimized';$f.Show();$f.Hide();"
              "$p=[TransbikFolderPicker]::Show($f.Handle,'Папка с главой комикса','" + start.replace("'", "''") + "');"
              "$f.Dispose();[Console]::Out.Write('OK|'+$p)}catch{[Console]::Out.Write('ERR|'+$_.Exception.Message)}")
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-STA", "-EncodedCommand",
                            base64.b64encode(script.encode("utf-16-le")).decode("ascii")], capture_output=True, stdin=subprocess.DEVNULL,
                           timeout=900, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        out = r.stdout.decode("utf-8", "replace").strip()
        if out.startswith("OK|"):
            return out[3:].strip()
        print("Современное окно выбора папки не открылось:", out or r.stderr.decode("utf-8", "replace")[:500], flush=True)
    except Exception:
        traceback.print_exc()
    return ps_dialog("$d=New-Object System.Windows.Forms.FolderBrowserDialog;"
                     "$d.Description='Папка с главой комикса';"
                     "if($d.ShowDialog($f) -eq 'OK'){[Console]::Out.Write($d.SelectedPath)}")


def pick_font() -> str:
    return ps_dialog("$d=New-Object System.Windows.Forms.OpenFileDialog;"
                     "$d.Filter='Шрифты (*.ttf;*.otf;*.ttc)|*.ttf;*.otf;*.ttc';$d.Title='Выбери шрифт';"
                     "if($d.ShowDialog($f) -eq 'OK'){[Console]::Out.Write($d.FileName)}")


def open_path(p: Path) -> None:
    p.mkdir(parents=True, exist_ok=True) if not p.suffix else None
    if os.name == "nt":
        os.startfile(str(p))  # noqa


def _gb(p: Path | None) -> float:
    try:
        return round(p.stat().st_size / 1e9, 2) if p else 0
    except OSError:
        return 0


def _ram_gb() -> float:
    """Сколько обычной памяти в компьютере, ГБ (0 — не узнали)."""
    try:
        if sys.platform == "win32":
            import ctypes

            class MS(ctypes.Structure):
                _fields_ = [("dwLength", ctypes.c_ulong), ("dwMemoryLoad", ctypes.c_ulong),
                            ("ullTotalPhys", ctypes.c_ulonglong), ("ullAvailPhys", ctypes.c_ulonglong),
                            ("ullTotalPageFile", ctypes.c_ulonglong), ("ullAvailPageFile", ctypes.c_ulonglong),
                            ("ullTotalVirtual", ctypes.c_ulonglong), ("ullAvailVirtual", ctypes.c_ulonglong),
                            ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]
            m = MS()
            m.dwLength = ctypes.sizeof(MS)
            ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
            return round(m.ullTotalPhys / 2**30, 1)
        return round(os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / 2**30, 1)
    except Exception:
        return 0.0


def _qwen_fit(unet_gb: float, clip_gb: float) -> dict | None:
    """Пойдёт ли чистка Qwen на этом компьютере: None — нормально, иначе {lvl: slow|no, why}."""
    nv = cuda.gpu()
    vram, ram = float(nv.get("vram_gb") or 0), _ram_gb()
    unet_gb = unet_gb or 7.0
    clip_gb = clip_gb or 8.0
    if not nv.get("name"):
        return {"lvl": "no", "why": "нет видеокарты NVIDIA — на процессоре одна страница займёт часы. Лучше умная заливка (LaMa)"}
    if ram and ram + vram < unet_gb + clip_gb:
        return {"lvl": "no", "why": f"памяти не хватит: модели {unet_gb + clip_gb:.0f} ГБ, а в компьютере {ram:.0f} ГБ + видеокарта {vram:.0f} ГБ"}
    notes = []
    if vram and vram < unet_gb + 1:
        notes.append(f"видеокарта {vram:.0f} ГБ, а модель {str(round(unet_gb, 1)).replace(".", ",")} ГБ — часть считается в обычной памяти")
    if ram and ram < unet_gb + clip_gb + 6:
        notes.append(f"обычной памяти {ram:.0f} ГБ — впритык")
    if notes:
        return {"lvl": "slow", "why": "на этом компьютере будет медленно: " + "; ".join(notes) +
                ". Быстрее — умная заливка (LaMa) или «Быстро» в Настройках → «ComfyUI и Qwen»"}
    return None


def models_info() -> dict:
    """Что за модели стоят, есть ли они на диске и на чём считают — для блока «Модели и ускорение»."""
    s = load_settings()
    gpu = models.gpu_available()
    out = []
    names = {"detector.onnx": "Поиск текста (ogkalu comic-text-and-bubble-detector)",
             "ppocrv6/inference.onnx": "Распознавание текста (PP-OCRv6)"}
    run = {"detector.onnx": models._det, "ppocrv6/inference.onnx": models._rec}
    for rel, title in names.items():
        p = models.find_model(rel, ROOT)
        m = run.get(rel)
        dev = (m.mode if m and m.mode else None) or ("cuda" if cuda.usable() else "gpu" if gpu else "cpu")
        out.append({"kind": "own", "name": title, "file": rel, "ok": bool(p), "gb": _gb(p),
                    "path": str(p) if p else "", "dev": dev, "sure": bool(m and m.mode)})
    for key, rel_main, dev_now in (("lama", "lama/lama_fp32.onnx", lama.device()),
                                   ("sam", "sam2/onnx/vision_encoder.onnx_data", sam.device())):
        p = models.find_model(rel_main, ROOT)
        gb = round(sum(_gb(models.find_model(r, ROOT)) for r in models.EXTRA[key]["files"]), 2)
        out.append({"kind": "extra", "key": key, "name": models.EXTRA[key]["title"],
                    "file": rel_main.split("/")[-1], "ok": bool(p) and models.extra_ready(ROOT, key), "gb": gb,
                    "path": str(p) if p else "", "dev": dev_now or ("cuda" if cuda.usable() else "gpu" if gpu else "cpu"),
                    "sure": bool(dev_now)})
    cs = dict(comfy.DEFAULTS)
    cs.update({k: v for k, v in (s.get("comfy") or {}).items() if k in cs and v not in (None, "")})
    inst = None
    try:
        inst = comfy.find_install(s.get("comfy_dir", ""))
    except Exception:
        pass
    roots = [comfy.qwen_models()]
    if inst:
        roots.append(Path(inst["dir"]) / "models")
    for key, title, folders in (("unet", "Чистка: Qwen-Image (основная модель)", ("diffusion_models", "unet")),
                                ("clip", "Чистка: текстовый кодировщик", ("text_encoders", "clip")),
                                ("vae", "Чистка: VAE", ("vae",))):
        fn = cs.get(key) or ""
        p = next((r / f / fn for r in roots for f in folders if fn and (r / f / fn).is_file()), None)
        out.append({"kind": "comfy", "name": title, "file": fn, "ok": bool(p), "gb": _gb(p),
                    "path": str(p) if p else "", "dev": "gpu", "sure": False, "noinst": not inst})
    un = next((o for o in out if o["kind"] == "comfy" and o["name"].startswith("Чистка: Qwen")), None)
    cl = next((o for o in out if o["kind"] == "comfy" and "кодировщик" in o["name"]), None)
    if un:
        un["fit"] = _qwen_fit(un.get("gb") or 0, (cl or {}).get("gb") or 0)
    tr = {"kind": "tr", "name": "Перевод (LM Studio)", "file": s.get("tr_model") or "", "ok": None, "gb": 0,
          "path": "", "dev": "", "sure": False}
    if (s.get("tr_mode") or "chatgpt") == "model":
        try:
            ids = translate._call({"url": s.get("tr_url") or translate.DEFAULT_URL, "key": s.get("tr_key") or ""},
                                  "/models", None, 2)
            ids = [str(m.get("id")) for m in (ids.get("data") or [])]
            tr["ok"] = (tr["file"] in ids) if tr["file"] else bool(ids)
            tr["note"] = "" if tr["ok"] else ("LM Studio отвечает, но такой модели в нём нет" if ids else "в LM Studio нет моделей")
        except Exception:
            tr["ok"] = False
            tr["note"] = "LM Studio не отвечает (не запущен сервер)"
    else:
        tr["note"] = "сейчас перевод через ChatGPT — локальная модель не нужна"
    out.append(tr)
    nv = cuda.gpu()
    cu = {"ready": cuda.ready(), "usable": cuda.usable(), "possible": cuda.possible(), "failed": cuda.failed(),
          "card": nv.get("name", ""), "driver": nv.get("driver", ""), "need": cuda.CUDA_DRIVER,
          "shared": bool(cuda.shared_nvidia()), "vram": nv.get("vram_gb") or 0}
    return {"items": out, "ram": _ram_gb(), "gpu": gpu, "comfy": bool(inst), "missing": models.missing_models(ROOT), "cuda": cu}


def _brush_opts(b: dict) -> dict:
    """Настройки кисти мастерской из запроса: тип, жёсткость, непрозрачность/сила, нажим, зерно."""
    from core import brushlib
    o = {"tip": b.get("tip") if b.get("tip") in brushlib.TIPS else "hard",
         "hard": int(max(0, min(100, float(b.get("hard", 80))))),
         "str": int(max(1, min(100, float(b.get("str", 50)))))}
    if b.get("prs"):
        o["prs"] = True
    if b.get("pra"):
        o["pra"] = True
    if b.get("grain"):
        o["grain"] = True
    fl = int(max(1, min(100, float(b.get("flow", 100) or 100))))
    if fl < 100:
        o["flow"] = fl            # «Нажим» как в фотошопе: сколько краски за один проход
    if b.get("ab"):
        o["ab"] = True            # аэрограф: пока держишь кнопку на месте, краска копится
    if isinstance(b.get("seed"), int) and not isinstance(b.get("seed"), bool):
        o["seed"] = int(b["seed"]) & 0xFFFFFFFF   # капли распылителя и брызг — те же, что показало окно
    return o


def _pts(b: dict) -> list:
    return [[round(float(p_[0]), 1), round(float(p_[1]), 1)] + ([round(max(0.0, min(1.0, float(p_[2]))), 2)] if len(p_) > 2 else [])
            for p_ in (b.get("pts") or [])[:5000] if len(p_) >= 2]


def _hexc(c, d="#000000") -> str:
    return c.lower() if isinstance(c, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", c) else d


def start_job(title: str, fn, pages: list[int] | None = None) -> bool:
    with LOCK:
        if JOB["running"]:
            return False
        if WARM["prompting"] and WARM["server"]:
            threading.Thread(target=comfy.interrupt, args=(WARM["server"],), daemon=True).start()
        JOB.update(running=True, title=title, done=0, total=0, msg="Начинаю…", error="", result=None,
                   cancel=False, id=JOB["id"] + 1, started=time.time(), ended=0.0, page=None, pages=pages,
                   rate=(load_settings().get("timing") or {}).get(title))

    def progress(done, total, msg):
        cur = None
        if JOB["pages"] is not None:
            cur = JOB["pages"][done] if done < len(JOB["pages"]) else None
        elif done < total:
            cur = done
        JOB.update(done=done, total=total, msg=msg, page=cur)
        # счётчик секунд («Qwen стирает текст… 6 мин 18 с») в журнал не пишем каждые 2 секунды
        key = re.sub(r"\d+ мин \d+ с$", "", msg)
        if key != last.get("key"):
            last["key"] = key
            print(f"{time.strftime('%H:%M:%S')} [{title}] {done}/{total} {msg}", flush=True)

    last: dict = {}

    def run():
        try:
            JOB["result"] = fn(progress, lambda: JOB["cancel"])
            errs = (JOB["result"] or {}).get("errors") if isinstance(JOB["result"], dict) else None
            for e in errs or []:
                print(f"{time.strftime('%H:%M:%S')} [{title}] ошибка: {e}", flush=True)
        except Cancelled:
            JOB["msg"] = "Остановлено"
        except Exception as e:
            known = isinstance(e, (comfy.ComfyError, FileNotFoundError, translate.TranslateError))
            if not known:            # у понятных ошибок (нет связи и т. п.) длинный след в журнале не нужен
                traceback.print_exc()
            JOB["error"] = str(e) if known else f"{type(e).__name__}: {e}"
        finally:
            if JOB["error"]:
                print(f"{time.strftime('%H:%M:%S')} [{title}] ошибка: {JOB['error']}", flush=True)
            print(f"{time.strftime('%H:%M:%S')} [{title}] заняло {int(time.time() - JOB['started'])} с", flush=True)
            JOB["ended"] = time.time()
            JOB["page"] = None
            JOB["running"] = False
            try:
                _job_finished(title)
            except Exception:
                traceback.print_exc()

    threading.Thread(target=run, daemon=True).start()
    return True


WARM = {"state": "", "server": None, "warmed": set(), "prompting": False, "key": None}


def _exported() -> dict | None:
    ef = DATA / "qwen_api.json"
    try:
        return json.loads(ef.read_text(encoding="utf-8")) if ef.is_file() else None
    except Exception:
        return None


def _prewarm_once() -> None:
    """Пока человек переводит, заранее запустить ComfyUI и один раз прогнать Qwen на крошечной
    картинке: модели загрузятся, и на «Старт» первая страница не ждёт ни запуска, ни загрузки."""
    s = load_settings()
    pr = STATE["project"]
    if not s.get("prewarm", True) or pr is None or JOB["running"] or pr.data["opts"].get("lama"):
        return
    try:
        wanted = any(pr.qwen_wanted(i) for i in range(len(pr.data.get("pages", []))))
    except Exception:
        return
    if not wanted:
        return
    server = comfy.find_server(s.get("comfy_url", ""))
    if server and server in WARM["warmed"]:
        return
    if not server:
        if not comfy.find_install(s.get("comfy_dir", "")):
            return
        WARM["state"] = "starting"
        print("Заранее запускаю ComfyUI для Qwen…", flush=True)
        try:
            server = comfy.start_server(DATA, s.get("comfy_dir", ""), cancelled=lambda: JOB["running"])
        except Exception as e:
            WARM["state"] = ""
            print(f"Заранее запустить ComfyUI не получилось: {e}", flush=True)
            return
    if JOB["running"]:
        WARM["state"] = ""
        return
    # крошечная картинка: Qwen загрузит модели, а считать почти нечего
    from PIL import Image, ImageDraw
    wdir = DATA / "warm"
    wdir.mkdir(parents=True, exist_ok=True)
    img = Image.new("RGB", (512, 512), "white")
    ImageDraw.Draw(img).ellipse((60, 60, 452, 452), outline="black", width=6)
    src = wdir / "warmup.png"
    img.save(src)
    WARM.update(state="warming", prompting=True, server=server)
    t0 = time.time()
    try:
        comfy.clean_page(server, src, wdir, {"resolution": 512, "steps": 2}, _exported(),
                         cancelled=lambda: JOB["running"])
        WARM["warmed"].add(server)
        WARM["state"] = "ready"
        print(f"Qwen прогрет заранее за {time.time() - t0:.0f} с — на «Старт» модели уже загружены.", flush=True)
    except Exception as e:
        WARM["state"] = ""
        if not JOB["running"]:
            print(f"Прогреть Qwen заранее не получилось: {e}", flush=True)
    finally:
        WARM["prompting"] = False


def _prewarm_loop() -> None:
    while True:
        time.sleep(5)
        try:
            _prewarm_once()
        except Exception:
            traceback.print_exc()
            time.sleep(60)


def _job_finished(title: str) -> None:
    """После работы: запомнить, сколько секунд уходит на одну страницу (для «осталось ≈»),
    и показать уведомление Windows, если окно Transbik не перед глазами."""
    took = JOB["ended"] - JOB["started"]
    stopped = JOB["msg"] == "Остановлено"
    s = load_settings()
    if not JOB["error"] and not stopped and JOB["total"] and took > 3:
        rate = took / JOB["total"]
        old = (s.get("timing") or {}).get(title)
        s.setdefault("timing", {})[title] = round(rate if not old else 0.5 * old + 0.5 * rate, 2)
        save_settings(s)
    if stopped or took < 20 or not s.get("notify", True) or notify.window_in_front():
        return
    res = JOB["result"] if isinstance(JOB["result"], dict) else {}
    errs = res.get("errors") or []
    m, sec = divmod(int(took), 60)
    t = f"{m} мин {sec} с" if m else f"{sec} с"
    pr = STATE["project"]
    where = f"«{pr.src.name}»: " if pr else ""
    if JOB["error"]:
        notify.toast("Transbik — ошибка", where + f"{title} остановилась. {JOB['error']}")
    elif errs:
        notify.toast("Transbik — готово, но есть ошибки", where + f"{title}: ошибок {len(errs)}. Подробности в «Сообщениях».")
    else:
        notify.toast("Transbik — готово", where + f"{title} закончена, заняло {t}.")


def _eta() -> int | None:
    """Сколько примерно секунд осталось: по скорости этой работы и по прошлым разам."""
    if not JOB["running"] or not JOB["total"]:
        return None
    el = time.time() - JOB["started"]
    done, total, hist = JOB["done"], JOB["total"], JOB.get("rate")
    q = comfy.step_eta() if "Qwen" in str(JOB.get("msg") or "") else None
    if q is not None:
        # Qwen сам говорит, сколько ему осталось на этой странице; остальные страницы — по средней
        left = max(0, total - done - 1)
        per = (el / done) if done > 0 else (hist or 0)
        return int(q + left * per)
    if done > 0:
        cur = el / done
        rate = cur if not hist else (cur * done + hist * 2) / (done + 2)
    elif hist:
        rate = hist
    else:
        return None
    left = int(rate * total - el)
    return left if left > 0 else None          # прошлый раз уже пройден, а работа идёт — честно «не знаю»


def font_name(p: str) -> str:
    return os.path.basename(p) if p else ""


def page_view(pr: Project, i: int) -> dict:
    """Страница в том виде, в каком её показывает окно."""
    p = pr.data["pages"][i]
    return {"i": i, "file": p["file"], "w": p["w"], "h": p["h"], "items": p["items"],
            "done": bool(p.get("done")) and (pr.out / f"{pr.out_name(p)}.png").is_file(),
            "t": f"{p.get('done', 0)}_{p.get('sig', '')}", "stale": bool(p.get("done")) and pr.needs_render(p),
            "error": p.get("error", ""), "warns": p.get("warns", []), "brush": len(p.get("brush") or []),
            "stack": [_slim(e) for e in pr.stack(p)]}


def _slim(e: dict) -> dict:
    """Слой для окна: без точек мазков (их может быть очень много) — только сколько их."""
    if "p" in e:
        return dict(e, ops=len(e.get("ops") or []))
    if isinstance(e.get("mask"), dict):
        return dict(e, mask={"on": e["mask"].get("on", True), "n": len(e["mask"].get("ops") or [])})
    return e


GLOBAL_OPTS = {"fast": True, "psd_original": False, "lama": False, "no_sfx": False, "psd": True}     # настройки чистки — общие для всех глав


def global_opts(s: dict | None = None) -> dict:
    g = dict(GLOBAL_OPTS)
    g.update({k: bool(v) for k, v in ((s or load_settings()).get("clean_opts") or {}).items() if k in GLOBAL_OPTS})
    return g


def _apply_global_opts(pr: Project) -> None:
    """Открытая глава берёт общие настройки чистки. Самый первый раз общие берутся из этой главы."""
    s = load_settings()
    if "clean_opts" not in s:
        s["clean_opts"] = {k: bool(pr.data["opts"].get(k, v)) for k, v in GLOBAL_OPTS.items()}
        save_settings(s)
    g = global_opts(s)
    if any(pr.data["opts"].get(k) != v for k, v in g.items()):
        pr.data["opts"].update(g)
        pr.save()


# Загрузки в фоне (модели, дополнение CUDA): программой можно пользоваться, пока качается.
_DL_QUEUE: list = []                 # загрузки, которые ждут своей очереди: (название, ключ, функция)
_DL_LOCK = threading.Lock()
DL = {"running": False, "title": "", "frac": 0.0, "msg": "", "error": "", "cancel": False, "finished": "", "key": ""}


class _DlStop(Exception):
    pass


def start_dl(title: str, key: str, fn) -> bool:
    """fn(progress(доля, текст), cancelled) — качает; по окончании уведомление Windows и строка внизу окна."""
    with _DL_LOCK:
        if DL["running"]:
            if key == DL["key"] or any(q[1] == key for q in _DL_QUEUE):
                return True                   # это уже качается или стоит в очереди
            _DL_QUEUE.append((title, key, fn))  # одна загрузка за раз: следующая начнётся сама
            return True
        DL.update(running=True, title=title, frac=0.0, msg=f"{title}…", error="", cancel=False, finished="", key=key)

    def progress(frac: float, msg: str) -> None:
        if DL["cancel"]:
            raise _DlStop()
        DL["frac"], DL["msg"] = max(0.0, min(1.0, float(frac))), msg

    def run():
        try:
            fn(progress, lambda: DL["cancel"])
            DL["finished"] = f"{title}: готово."
            print(f"{title}: скачано", flush=True)
            if load_settings().get("notify", True):
                notify.toast("Transbik — скачано", f"{title}: готово, можно пользоваться.")
        except _DlStop:
            DL["finished"] = f"{title}: отменено."
        except Exception as e:
            traceback.print_exc()
            stop = "Остановлено" in str(e)
            DL["error"] = "" if stop else f"{title}: не скачалось — {e}"
            DL["finished"] = f"{title}: отменено." if stop else ""
        finally:
            with _DL_LOCK:
                DL["running"] = False
                nxt = _DL_QUEUE.pop(0) if _DL_QUEUE and not DL["cancel"] else None
                if DL["cancel"]:
                    _DL_QUEUE.clear()         # «Отменить» отменяет и очередь
            if nxt:
                start_dl(*nxt)
    threading.Thread(target=run, daemon=True).start()
    return True


def _wait_dl(key: str, progress, cancelled) -> None:
    """Работе нужна модель, которая сейчас качается в фоне, — ждём её, а не качаем второй раз."""
    while _dl_has(key):
        if cancelled():
            return
        progress(0, 1, f"Жду, пока скачается: {DL['msg']}")
        time.sleep(0.5)


def _dl_has(key: str) -> bool:
    """Эта загрузка идёт сейчас или ждёт в очереди."""
    return (DL["running"] and DL["key"] == key) or any(q[1] == key for q in _DL_QUEUE)


# Скорость и качество Qwen: сколько шагов считать и до какого размера уменьшать картинку для Qwen
QWEN_SPEED = {"fast": {"steps": 14, "resolution": 1280},
              "normal": {"steps": 25, "resolution": 1536},      # как в «Чистке папки Qwen»
              "quality": {"steps": 40, "resolution": 1536}}


def qwen_speed(s: dict) -> tuple[str, bool]:
    """Выбранная скорость и выбрана ли она самой программой (под модель: «Лёгкой» — быстро, остальным — обычно)."""
    v = s.get("qwen_speed")
    if v in QWEN_SPEED:
        return v, False
    return ("fast" if comfy_setup.current_tier(s) == "light" else "normal"), True


def qwen_opts(s: dict) -> dict:
    """Настройки Qwen для работы: из настроек плюс шаги и размер по выбранной скорости
    (если шаги или размер вписаны в настройки вручную, они главнее)."""
    c = dict(s.get("comfy") or {})
    for k, v in QWEN_SPEED[qwen_speed(s)[0]].items():
        if c.get(k) in (None, ""):
            c[k] = v
    return c


def _set_qwen(tier: str) -> None:
    """Вписать в настройки файлы выбранной модели Qwen."""
    t = comfy_setup.TIERS[tier]["files"]
    s = load_settings()
    c = dict(s.get("comfy") or {})
    c.update(unet=t["diffusion_models"][0], clip=t["text_encoders"][0], vae=t["vae"][0])
    s["comfy"] = c
    save_settings(s)
    print(f"Модель Qwen: {comfy_setup.TIERS[tier]['title']}", flush=True)


def _comfy_ok(s: dict) -> bool:
    """ComfyUI для Qwen есть, работает или как раз качается."""
    return bool(comfy.find_server(s.get("comfy_url", "")) or comfy.find_install(s.get("comfy_dir", ""))
                or _dl_has("comfy"))


def _wait_cuda(progress, cancelled) -> None:
    """Дополнение CUDA качается (согласились на него перед этой работой) — ждём и считаем уже на видеокарте."""
    if _dl_has("cuda"):
        _wait_dl("cuda", progress, cancelled)
        models.unload()
        lama.unload()
        sam.unload()


def _mb_progress(progress, title: str):
    """Обёртка для models.download_*: (k, n, файл, сколько, всего) → доля и «N из M МБ»."""
    def dl(k, n, rel, done, total):
        part = (done / total) if total > 0 else 0.0
        mb = f"{done / 1e6:.0f} из {total / 1e6:.0f} МБ" if total > 0 else f"{done / 1e6:.0f} МБ"
        progress((k + part) / max(1, n), f"{title}: {mb}")
    return dl


def _busy_dev() -> str:
    """На чём сейчас считает работа: cuda, gpu, cpu (для значка внизу окна) или пусто — не понять."""
    msg = str(JOB.get("msg") or "")
    if "Qwen" in msg or "ComfyUI" in msg:
        return "gpu"                       # Qwen в ComfyUI всегда на видеокарте
    modes = [getattr(models._det, "mode", None), getattr(models._rec, "mode", None), lama.device(), sam.device()]
    modes = [m for m in modes if m]
    if "cuda" in modes:
        return "cuda"
    if "gpu" in modes:
        return "gpu"
    if modes:
        return "cpu"
    if models._det is not None or models._rec is not None:      # модель ещё выбирает, где быстрее
        return "gpu" if models.gpu_available() else "cpu"
    return ""


_FOLDER = {"key": None, "t": 0.0, "val": (0, False)}


def _folder_info(pr) -> tuple:
    """Сколько картинок в папке и поменялись ли они. Папку смотрим не чаще раза в 2 секунды:
    окно спрашивает состояние каждую секунду, а на большой главе это десятки обращений к диску."""
    now = time.time()
    key = (id(pr), len(pr.data.get("pages") or []))
    if _FOLDER["key"] != key or now - _FOLDER["t"] > 2.0:
        try:
            _FOLDER["val"] = (len(pr.files()), pr.changed())
        except OSError:
            _FOLDER["val"] = (0, False)
        _FOLDER["key"], _FOLDER["t"] = key, now
    return _FOLDER["val"]


def state() -> dict:
    for k in range(3):
        try:
            return _state()
        except RuntimeError:             # страницу как раз меняет фоновая работа — спросим ещё раз
            time.sleep(0.02)
    return _state()


def _state() -> dict:
    pr: Project | None = STATE["project"]
    s = load_settings()
    job = {k: JOB[k] for k in ("running", "title", "done", "total", "msg", "error", "result", "id", "page")}
    job["eta"] = _eta()
    job["dev"] = _busy_dev() if JOB["running"] else ""
    job["elapsed"] = int((time.time() if JOB["running"] else JOB["ended"]) - JOB["started"]) if JOB["started"] else 0
    out = {"job": job,
           "last": s.get("last", ""), "comfy_url": s.get("comfy_url", ""), "tr_mode": s.get("tr_mode") or "chatgpt", "tr_model": s.get("tr_model", ""), "project": None,
           "exported": (DATA / "qwen_api.json").is_file(), "recent": recent.listing(s), "notify": s.get("notify", True), "spell": s.get("spell", True), "workshop": bool(s.get("workshop", False)), "ws_nobg": bool(s.get("ws_nobg", True)), "qwen_sfx_sec": (s.get("timing") or {}).get("Qwen: перерисовать звук"), "my_colors": s.get("my_colors", []), "lama_ready": lama.ready(ROOT), "comfy_ok": bool(s.get("comfy_url") or comfy.running_url() or comfy.find_install(s.get("comfy_dir", "")) or _dl_has("comfy")), "qwen_ok": bool(s.get("comfy_url") or _dl_has("comfy") or comfy_setup.models_ready(s)), "sam_ready": sam.ready(ROOT), "dl": dict({k: DL[k] for k in ("running", "title", "frac", "msg", "error", "finished", "key")}, queued=[q[1] for q in _DL_QUEUE]), "clean_opts": global_opts(s),
           "prewarm": s.get("prewarm", True), "warm": WARM["state"],
           "wm": {**watermark.current(), "active": watermark.active()},
           "drop": {"n": DROP["n"], "msg": DROP["msg"]}}
    if pr:
        d, sfx = typeset.default_fonts()
        pages = [page_view(pr, i) for i in range(len(pr.data["pages"]))]
        nfiles, changed = _folder_info(pr)
        out["project"] = {"src": str(pr.src), "name": pr.src.name, "pages": pages, "files": nfiles,
                          "fonts": {"dialog": pr.data["fonts"].get("dialog", ""), "sfx": pr.data["fonts"].get("sfx", ""),
                                    "dialog_name": fontlib.name_of(pr.font("dialog")), "sfx_name": fontlib.name_of(pr.font("sfx")),
                                    "dialog_path": pr.font("dialog"), "sfx_path": pr.font("sfx"),
                                    "names": {it["font"]: fontlib.name_of(it["font"]) for p_ in pr.data["pages"]
                                              for it in p_["items"] if it.get("font")},
                                    "dialog_default": not pr.data["fonts"].get("dialog"),
                                    "sfx_default": not pr.data["fonts"].get("sfx")},
                          "opts": pr.data["opts"], "stats": pr.stats(), "changed": changed, "parts": len(pr.parts()),
                          "out": str(pr.out), "numbered": str(pr.numbered_dir()), "unsaved": pr.unsaved(),
                          "hist": pr.history()}
    return out


_TOOL_RU = {"orig": "Вернуть оригинал", "erase": "Точечная восстанавливающая", "recl": "Вернуть чистку", "stamp": "Штамп",
            "smudge": "Палец", "blur": "Размытие", "sharp": "Резкость", "dodge": "Осветлить", "burn": "Затемнить"}


def _describe(path: str, body: dict, pr) -> str:
    """Как назвать правку в списке «Последние действия»."""
    try:
        if path == "/api/item":
            n = ""
            try:
                n = pr.page(int(body["page"]))["items"][int(body["index"])]["n"]
            except Exception:
                pass
            a = body.get("adj") or {}
            if "ru" in body:
                return f"Текст фразы {n}"
            if "adj" in body:
                old_ = {}
                try:
                    old_ = pr.page(int(body["page"]))["items"][int(body["index"])].get("adj") or {}
                except Exception:
                    pass
                dflt = {"dx": 0, "dy": 0, "scale": 1, "rot": 0, "ls": 1, "vs": 1, "hs": 1}
                ch = {k for k in set(a) | set(old_) if a.get(k, dflt.get(k)) != old_.get(k, dflt.get(k))}
                for keys, t in (({"warp"}, "Изгиб"), ({"mesh"}, "Сетка"), ({"persp"}, "Перспектива"), ({"rot"}, "Поворот"),
                                ({"flipx", "flipy"}, "Отражение"), ({"dx", "dy"}, "Сдвиг"), ({"scale"}, "Размер"),
                                ({"track", "kern"}, "Трекинг"), ({"skew"}, "Наклон"), ({"base"}, "Смещение"), ({"caps"}, "Регистр"),
                                ({"ls"}, "Строки"), ({"vs", "hs"}, "Ширина и высота букв"), ({"vert"}, "Столбиком")):
                    if ch & keys:
                        return f"{t} фразы {n}"
                return f"Сброс фразы {n}" if not body.get("adj") else f"Место и форма фразы {n}"
            for k, t in (("fx", "Стили"), ("stroke", "Обводка"), ("color", "Цвет"), ("font", "Шрифт"), ("hide", "Видимость"),
                         ("align", "Выравнивание"), ("bold", "Жирность"), ("kind", "Тип")):
                if k in body:
                    return f"{t} фразы {n}"
            return f"Фраза {n}"
        if path == "/api/brush":
            return "Кисть: " + _TOOL_RU.get(body.get("tool"), "стереть")
        if path == "/api/emask":
            return "Ластик текста" if not body.get("clear") else "Вернуть всё стёртое"
        if path == "/api/layer":
            op = body.get("op")
            if op == "set":
                ks = set((body.get("patch") or {}).keys())
                nm = ""
                try:
                    nm = next((e.get("name") for e in pr.stack(pr.page(int(body["page"]))) if e.get("i") == body.get("id")), "")
                except Exception:
                    pass
                for keys, t in (({"x", "y"} if not ks & {"w", "h"} else set(), "Сдвиг"), ({"w", "h"}, "Размер"), ({"rot"}, "Поворот"),
                                ({"flipx", "flipy"}, "Отражение"), ({"nobg"}, "Фон"), ({"adj"}, "Коррекция"), ({"fx"}, "Стили"),
                                ({"op"}, "Непрозрачность"), ({"blend"}, "Наложение"), ({"hide"}, "Видимость"), ({"clip"}, "Обтравка"),
                                ({"name"}, "Имя")):
                    if ks & keys:
                        return f"{t} «{nm}»" if nm else t
                return "Картинка"
            if op == "paint" and body.get("src") == "path":
                return "Обвести контур"
            if op == "paint" and body.get("tip") in ("pencil", "spray"):
                return {"pencil": "Карандаш — штрих", "spray": "Распылитель"}[body["tip"]]
            return {"add": "Картинка добавлена",
                    "paint": "Кисть — мазок", "fillpath": "Залить контур", "bucket": "Заливка", "grad": "Градиент", "fillsel": "Заполнить выделение",
                    "mask": "Маска картинки", "del": "Удалить слой", "move": "Порядок слоёв", "group": "Группа",
                    "gset": "Группа", "merge": "Слить слои", "new": "Новый слой кистей", "lset": "Слой кистей",
                    "match": "Подогнать цвета", "paste": "Вставить слой"}.get(op, "Слои")
        if path == "/api/paste_item":
            return "Вставить фразу"
    except Exception:
        pass
    return "Правка"


def api(path: str, body: dict):
    if path == "/api/timing":       # окно сообщает время (замер скорости для сравнения с Transbik 2)
        try:
            print(f"Замер: {str(body.get('what'))[:80]} — {int(body.get('ms'))} мс", flush=True)
        except Exception:
            pass
        return {"ok": True}
    if path == "/api/wsdrop":
        # окно говорит: картинку перетащили на страницу мастерской — оно само кладёт её слоем, папку не открываем
        DROP["ws"] = time.time()
        return {"ok": True}
    pr: Project | None = STATE["project"]
    if pr is not None:
        pr.hint = _describe(path, body, pr)
    if path == "/api/state":
        return state()
    if path == "/api/pick_folder":
        return {"path": pick_folder()}
    if path == "/api/win":
        return win_op(body.get("op") or "", body)
    if path == "/api/models":
        return models_info()
    if path == "/api/models_dl":
        if not models.missing_models(ROOT):
            return {"ok": True}
        ok = start_dl("Модели поиска и распознавания", "own",
                      lambda progress, cancelled: models.download_missing(
                          ROOT, _mb_progress(progress, "Модели поиска и распознавания")))
        return {"ok": ok} if ok else {"error": "Уже идёт загрузка — дождись её или отмени внизу окна"}
    if path == "/api/need":
        # перед функцией: каких моделей не хватает и не предложить ли один раз дополнение CUDA
        keys = [k for k in (body.get("keys") or []) if k in models.GROUPS and not _dl_has(k)]   # что уже качается — не спрашиваем
        out = {"need": models.need(ROOT, keys), "cuda": None}
        if body.get("cuda") and not load_settings().get("cuda_asked"):
            try:
                if cuda.possible() and not cuda.ready() and not _dl_has("cuda"):
                    out["cuda"] = {"card": cuda.gpu().get("name", "")}
            except Exception:
                pass
        if body.get("lama_offer") and not load_settings().get("lama_asked") and not lama.ready(ROOT) \
                and not _dl_has("lama"):
            out["lama_offer"] = models.GROUPS["lama"]
        return out
    if path == "/api/asked":
        # «один раз предложить»: больше не спрашивать
        what = body.get("what")
        if what in ("cuda", "lama"):
            s = load_settings()
            s[what + "_asked"] = True
            save_settings(s)
        return {"ok": True}
    if path == "/api/comfy_status":
        s = load_settings()
        st = comfy_setup.status(s)
        st["speed"], st["speed_auto"] = qwen_speed(s)
        st["busy"] = ("качается…" if DL["running"] and DL["key"] == "comfy" else
                      "в очереди" if _dl_has("comfy") else "")
        return st
    if path in ("/api/comfy_install", "/api/comfy_tier"):
        # свой ComfyUI в папку программы, модели Qwen у ComfyUI, установленного отдельно, и выбранная модель (tier)
        tier = body.get("tier") or ""
        if tier and tier not in comfy_setup.TIERS:
            return {"error": "Нет такой модели"}
        if not comfy_setup.nvidia() and not comfy_setup.installed():
            return {"error": "Qwen в ComfyUI считается только на видеокарте NVIDIA, а её не видно. Чисти умной заливкой (LaMa)."}
        s = load_settings()
        st = next((t for t in comfy_setup.tiers_state(s) if t["key"] == tier), None)
        if path == "/api/comfy_tier" and st and st["ready"] and comfy_setup.installed() and not st["legacy"]:
            _set_qwen(tier)                          # уже скачана — просто переключаем
            return {"ok": True, "switched": True}

        def fn(progress, cancelled):
            names = comfy_setup.install(load_settings(), progress, cancelled, tier)
            if names:
                _set_qwen(tier)
        title = f"Модель Qwen «{comfy_setup.TIERS[tier]['title']}»" if tier and comfy_setup.installed() else "ComfyUI"
        return {"ok": start_dl(title, "comfy", fn)}
    if path == "/api/comfy_tier_rm":
        tier = body.get("tier") or ""
        if tier not in comfy_setup.TIERS:
            return {"error": "Нет такой модели"}
        if _dl_has("comfy") or JOB["running"]:
            return {"error": "Подожди, пока закончится загрузка или работа"}
        return {"ok": True, "freed": comfy_setup.remove_tier(tier, load_settings())}
    if path == "/api/comfy_remove":
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        if _dl_has("comfy"):
            return {"error": "ComfyUI сейчас качается — сначала отмени загрузку внизу окна"}
        comfy_setup.remove()
        return {"ok": True}
    if path == "/api/dl_cancel":
        DL["cancel"] = True
        return {"ok": True}
    if path == "/api/extra_dl":
        # скачать дополнительную модель: умная заливка LaMa или SAM для чистки «по объекту»
        key = body.get("key")
        if key not in models.EXTRA:
            return {"error": "Нет такой модели"}
        if models.extra_ready(ROOT, key):
            return {"ok": True}
        title = models.EXTRA[key]["title"]
        ok = start_dl(title, key, lambda progress, cancelled: models.download_extra(
            ROOT, key, _mb_progress(progress, title)))
        return {"ok": ok} if ok else {"error": "Уже идёт загрузка — дождись её или отмени внизу окна"}
    if path == "/api/cuda_dl":
        # дополнение CUDA для видеокарты NVIDIA (около 1,3 ГБ)
        def fn(progress, cancelled):
            cuda.install(progress, cancelled)
            if not JOB["running"]:          # модели перезагрузятся уже на CUDA
                models.unload()
                lama.unload()
                sam.unload()
        ok = start_dl("Дополнение CUDA", "cuda", fn)
        return {"ok": ok} if ok else {"error": "Уже идёт загрузка — дождись её или отмени внизу окна"}
    if path == "/api/cuda_rm":
        cuda.remove("убрано пользователем")
        models.unload()
        lama.unload()
        sam.unload()
        return models_info()
    if path == "/api/models_open":
        which = body.get("which")
        if which == "comfy":
            comfy.qwen_models().mkdir(parents=True, exist_ok=True)
            open_path(comfy.qwen_models())
        else:
            p = next((models.find_model(r, ROOT) for r in models.FILES if models.find_model(r, ROOT)), None)
            open_path(p.parent if p and which != "own" else ROOT / "models")
        return {"ok": True}
    if path == "/api/open":
        src = (body.get("path") or "").strip().strip('"')
        if not src:
            return {"error": "Укажи папку с главой"}
        if os.path.isfile(src):                 # перетащили или указали картинку — берём её папку
            src = os.path.dirname(src)
        if JOB["running"]:
            return {"error": "Сначала дождись конца работы или нажми «Стоп»."}
        _flush_project()
        try:
            STATE["project"] = Project(ROOT, src)
        except FileNotFoundError as e:
            return {"error": str(e)}
        _apply_global_opts(STATE["project"])
        s = load_settings()
        s["last"] = src
        recent.remember(s, src, _progress(STATE["project"]))
        save_settings(s)
        return state()
    if path == "/api/recent_forget":
        s = load_settings()
        items = [r for r in s.get("recent", []) if isinstance(r, dict)]
        idx = next((i for i, r in enumerate(items) if recent._same(r.get("path", ""), body.get("path") or "")), -1)
        gone = items[idx] if idx >= 0 else None
        recent.forget(s, body.get("path") or "")
        save_settings(s)
        return {**state(), "gone": gone, "gone_at": idx}
    if path == "/api/recent_restore":
        # «Вернуть» после удаления главы со стартового экрана: на прежнее место в списке
        rec = body.get("rec")
        if isinstance(rec, dict) and rec.get("path"):
            s = load_settings()
            items = [r for r in s.get("recent", []) if not recent._same(r.get("path", ""), rec["path"])]
            at = int(body.get("at", 0))
            items.insert(max(0, min(len(items), at)), rec)
            s["recent"] = items
            save_settings(s)
        return state()
    if path == "/api/report":
        try:
            z = report.build(ROOT, load_settings(), pr)
        except Exception as e:
            traceback.print_exc()
            return {"error": f"Не получилось собрать отчёт: {e}"}
        print(f"Собран отчёт об ошибке: {z}", flush=True)
        if os.name == "nt":
            subprocess.Popen(["explorer", "/select,", str(z)])
        return {"ok": True, "path": str(z), "name": z.name}
    if path == "/api/tr_settings":
        # чем переводить: вручную через ChatGPT или моделью по адресу (LM Studio, OpenRouter…)
        st = load_settings()
        if body:
            for k in ("tr_mode", "tr_url", "tr_model", "tr_key"):
                if k in body:
                    st[k] = str(body[k] or "").strip()
            save_settings(st)
        return {"tr_mode": st.get("tr_mode") or "chatgpt", "tr_url": st.get("tr_url") or translate.DEFAULT_URL,
                "tr_model": st.get("tr_model") or "", "tr_key": st.get("tr_key") or ""}
    if path == "/api/tr_test":
        st = load_settings()
        cfg = {"url": body.get("tr_url", st.get("tr_url")), "key": body.get("tr_key", st.get("tr_key")), "model": ""}
        try:
            return {"models": translate.models(cfg)}
        except translate.TranslateError as e:
            return {"error": str(e)}
    if path == "/api/qwen_speed":
        s = load_settings()
        v = body.get("speed")
        if v in QWEN_SPEED:
            s["qwen_speed"] = v
        else:
            s.pop("qwen_speed", None)              # «само»: под выбранную модель
        save_settings(s)
        sp, auto = qwen_speed(s)
        return {"speed": sp, "auto": auto}
    if path == "/api/settings":
        s = load_settings()
        s["comfy_url"] = (body.get("comfy_url") or "").strip()
        save_settings(s)
        return {"ok": True}
    if path == "/api/wm":
        # водяной знак: общий для всех глав
        s = load_settings()
        cfg = {**watermark.DEFAULT, **(s.get("wm") or {})}
        for k in watermark.DEFAULT:
            if k in body:
                cfg[k] = body[k]
        watermark.configure(cfg)
        s["wm"] = watermark.current()
        save_settings(s)
        return {**watermark.current(), "active": watermark.active()}
    if path == "/api/wm_pick":
        f = ps_dialog("$d=New-Object System.Windows.Forms.OpenFileDialog;"
                      "$d.Filter='Картинки (*.png;*.webp;*.jpg;*.jpeg)|*.png;*.webp;*.jpg;*.jpeg';$d.Title='Выбери логотип для водяного знака';"
                      "if($d.ShowDialog($f) -eq 'OK'){[Console]::Out.Write($d.FileName)}")
        if not f:
            return {"cancel": True}
        try:
            from PIL import Image
            with Image.open(f) as im:          # своя копия в папке программы: оригинал можно переносить
                dst = DATA / "watermark.png"
                dst.parent.mkdir(parents=True, exist_ok=True)
                im.convert("RGBA").save(dst)
        except Exception as e:
            return {"error": f"Не получилось открыть картинку: {e}"}
        return api("/api/wm", {"image": str(dst), "kind": "image", "on": True})
    if path == "/api/mycolors":
        # «Мои цвета» в окне выбора цвета — общие для всех глав
        s = load_settings()
        if "colors" in body:
            cols = [str(c).lower() for c in (body.get("colors") or []) if re.fullmatch(r"#[0-9a-fA-F]{6}", str(c))]
            s["my_colors"] = list(dict.fromkeys(cols))[:24]
            save_settings(s)
        return {"colors": s.get("my_colors", [])}
    if path == "/api/emask":
        # ластик текста: стереть часть букв фразы (место запоминается на странице)
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        i, ix = int(body["page"]), int(body["index"])
        try:
            if body.get("clear"):
                pr.emask_add(i, ix, None)
            else:
                pts = _pts(body)
                if not pts:
                    return {"error": "Пустой мазок"}
                o = {"pts": pts, "r": round(max(0.5, min(400.0, float(body.get("r", 10)))), 1)}
                o.update(_brush_opts(body))
                o.pop("str", None)
                if body.get("v") == "restore":
                    o["v"] = "restore"
                pr.emask_add(i, ix, o)
        except ValueError as e:
            return {"error": str(e)}
        return {"ok": True, "page": page_view(pr, i), "hist": pr.history()}
    if path == "/api/mybrushes":
        # «Мои кисти» мастерской — общие для всех глав
        s = load_settings()
        if "brushes" in body:
            keep = []
            for b in (body.get("brushes") or [])[:30]:
                if not isinstance(b, dict):
                    continue
                o = _brush_opts(b)
                o["name"] = re.sub(r"[\x00-\x1f]", "", str(b.get("name") or "Моя кисть"))[:40]
                o["r"] = round(max(0.5, min(400.0, float(b.get("r", 12)))), 1)
                o["opac"] = int(max(1, min(100, float(b.get("opac", 100)))))
                keep.append(o)
            s["my_brushes"] = keep
            save_settings(s)
        return {"brushes": s.get("my_brushes", [])}
    if path == "/api/qwenfill":
        # «Заполнить» выделение нейросетью Qwen (ComfyUI) с подсказкой
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        i = int(body["page"])
        try:
            crop, box, maskh = pr.qwen_crop(i)
        except ValueError as e:
            return {"error": str(e)}
        s = load_settings()
        if not _comfy_ok(s):
            return {"error": "need_comfy"}
        prompt = re.sub(r"[\x00-\x1f]", " ", str(body.get("prompt") or "")).strip()[:400]

        def fn(progress, cancelled):
            import numpy as np
            from PIL import Image
            progress(0, 1, "Qwen дорисовывает выделение…")
            _wait_dl("comfy", lambda k, n, t: progress(0, 1, t), cancelled)
            server = comfy.find_server(s.get("comfy_url", ""))
            if not server:
                progress(0, 1, "Запускаю ComfyUI…")
                server = comfy.start_server(DATA, s.get("comfy_dir", ""), cancelled=cancelled)
            work = pr.dir / "qwenfill"
            work.mkdir(parents=True, exist_ok=True)
            src = work / f"fill_{int(time.time())}.png"
            Image.fromarray(crop).save(src)
            st_ = qwen_opts(s)
            if prompt:
                st_["prompt"] = prompt
            st_["resolution"] = int(min(1024, max(512, max(crop.shape[:2]))))

            def tick(sec, part=""):
                progress(0, 1, f"Qwen дорисовывает выделение… {int(sec // 60)} мин {int(sec % 60)} с")
            out = comfy.clean_page(server, src, work, st_, None, tick=tick, cancelled=cancelled)
            res = np.asarray(Image.open(out).convert("RGB"))
            if res.shape[:2] != crop.shape[:2]:
                res = np.asarray(Image.fromarray(res).resize((crop.shape[1], crop.shape[0]), Image.LANCZOS))
            pr.qwen_patch(i, res, box, maskh)
            progress(1, 1, "Готово")
            return {"kind": "qwenfill", "page": i}
        return {"ok": start_job("Qwen: заполнить выделение", fn, [i])}
    if path == "/api/ui":
        # память окна: {"k": "tb_…", "v": строка или null}
        k, v = str(body.get("k", "")), body.get("v")
        if not k.startswith("tb_") or len(k) > 60 or (v is not None and (not isinstance(v, str) or len(v) > 20000)):
            return {"ok": False}
        s = load_settings()
        ui = dict(s.get("ui") or {})
        if v is None:
            ui.pop(k, None)
        else:
            ui[k] = v
        s["ui"] = ui
        save_settings(s)
        return {"ok": True}
    if path == "/api/wsopts":
        # настройки мастерской: убирать фон у вставленных картинок
        s = load_settings()
        if "nobg" in body:
            s["ws_nobg"] = bool(body["nobg"])
            save_settings(s)
        return {"nobg": bool(s.get("ws_nobg", True))}
    if path == "/api/qwensfx":
        # Qwen перерисовывает звук прямо в рисунке — русскими буквами, тем же штрихом и перспективой
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        i, ix = int(body["page"]), int(body["index"])
        s = load_settings()
        if not _comfy_ok(s):
            return {"error": "need_comfy"}
        try:
            crop, box, it = pr.qwen_sfx_crop(i, ix)
        except ValueError as e:
            return {"error": str(e)}
        text = re.sub(r"[\x00-\x1f]", " ", str(body.get("text") or typeset.plain(it.get("ru") or ""))).strip()[:80]
        if not text:
            return {"error": "Напиши, какой текст нарисовать."}
        en = " ".join(str(it.get("en") or "").split())[:80]
        how = re.sub(r"[\x00-\x1f]", " ", str(body.get("describe") or "")).strip()[:300]
        prompt = (f'Replace the sound effect lettering "{en}" with the Russian text "{text}". '
                  "Draw it in exactly the same lettering style as the original: same brush stroke, thickness, colors, outline, "
                  "shading, size, angle and perspective, integrated into the artwork. Keep everything else in the image unchanged.")
        if how:
            prompt += f" Style: {how}."
        title = "Qwen: перерисовать звук"

        def fn(progress, cancelled):
            import numpy as np
            from PIL import Image
            progress(0, 1, "Qwen рисует звук на русском…")
            _wait_dl("comfy", lambda k, n, t: progress(0, 1, t), cancelled)
            server = comfy.find_server(s.get("comfy_url", ""))
            if not server:
                progress(0, 1, "Запускаю ComfyUI…")
                server = comfy.start_server(DATA, s.get("comfy_dir", ""), cancelled=cancelled)
            work = pr.dir / "qwensfx"
            work.mkdir(parents=True, exist_ok=True)
            src = work / f"sfx_{it['n']}_{int(time.time())}.png"
            Image.fromarray(crop).save(src)
            st_ = qwen_opts(s)
            st_["prompt"] = prompt
            st_["resolution"] = int(min(1024, max(512, max(crop.shape[:2]))))

            def tick(sec, part=""):
                progress(0, 1, f"Qwen рисует звук на русском… {int(sec // 60)} мин {int(sec % 60)} с")
            out = comfy.clean_page(server, src, work, st_, None, tick=tick, cancelled=cancelled)
            res = np.asarray(Image.open(out).convert("RGB"))
            if res.shape[:2] != crop.shape[:2]:
                res = np.asarray(Image.fromarray(res).resize((crop.shape[1], crop.shape[0]), Image.LANCZOS))
            lid = pr.qwen_sfx_layer(i, ix, res, box, text)
            progress(1, 1, "Готово")
            return {"kind": "qwensfx", "page": i, "id": lid}
        return {"ok": start_job(title, fn, [i])}
    if path == "/api/wsset":
        # мастерская — 4-й шаг для тонкой доводки (включается в настройках)
        s = load_settings()
        s["workshop"] = bool(body.get("on"))
        save_settings(s)
        return {"workshop": s["workshop"]}
    if path == "/api/spellset":
        s = load_settings()
        s["spell"] = bool(body.get("on"))
        save_settings(s)
        return {"spell": s["spell"]}
    if path == "/api/disk":
        # место на диске: служебные файлы глав (перевод и готовые страницы не трогаются)
        pr = STATE["project"]
        cur = pr.key if pr else ""
        s = load_settings()
        freed = 0
        if body.get("clean") and JOB["running"]:
            return {"error": "Сейчас идёт работа — очистить можно, когда она закончится."}
        if body.get("clean") == "temp":
            freed = disk.clean_temp(ROOT)
        elif body.get("clean") == "chapter":
            key = str(body.get("key") or "")
            if key == cur:
                return {"error": "Эта глава сейчас открыта — сначала открой другую или выйди на начальный экран."}
            freed = disk.clean_chapter(ROOT, key)
        if "limit" in body:
            try:
                s["disk_limit"] = max(0.0, min(500.0, float(body.get("limit") or 0)))
            except (TypeError, ValueError):
                s["disk_limit"] = 0.0
            save_settings(s)
            freed += disk.enforce_limit(ROOT, s["disk_limit"], cur)
        d = disk.info(ROOT, cur)
        d.update(freed=freed, limit=s.get("disk_limit", 0))
        try:
            d["folder"] = disk.folder(ROOT, d)
        except Exception as e:
            print(f"Не получилось посчитать папку программы: {e}", flush=True)
        return d
    if path == "/api/dict":
        # свой словарь проверки: имена, сленг, звуки — их проверка не подчёркивает
        if body.get("add"):
            for w in re.split(r"[\s,;]+", str(body["add"])):
                if w:
                    spell.ignore(w)
        if body.get("remove"):
            spell.unignore(str(body["remove"]))
        return {"words": spell.words()}
    if path == "/api/spell":
        # ошибки в переводе: орфография, грамматика, запятые (с интернетом — LanguageTool, без — словарь)
        if body.get("ignore"):
            spell.ignore(str(body["ignore"]))
        texts = [str(t) for t in (body.get("texts") or [])][:2000]
        return {"res": spell.check(texts, online_ok=load_settings().get("spell_online", True))}
    if path == "/api/prewarm":
        s = load_settings()
        s["prewarm"] = bool(body.get("on"))
        save_settings(s)
        return {"prewarm": s["prewarm"]}
    if path == "/api/notify":
        s = load_settings()
        if "on" in body:
            s["notify"] = bool(body["on"])
            save_settings(s)
        if body.get("test"):
            ok = notify.toast("Transbik — проверка", "Так будет выглядеть уведомление, когда работа закончится.")
            return {"ok": ok, "notify": s.get("notify", True)}
        return {"notify": s.get("notify", True)}
    if path == "/api/cancel":
        JOB["cancel"] = True
        return {"ok": True}
    if path == "/api/opts" and pr is None:      # общие настройки чистки меняются и без открытой главы
        g = {k: bool(body[k]) for k in GLOBAL_OPTS if k in body}
        if g:
            s = load_settings()
            s["clean_opts"] = {**global_opts(s), **g}
            save_settings(s)
        return state()
    if pr is None:
        return {"error": "Сначала выбери папку с главой"}
    if path == "/api/pick_font":
        which = "sfx" if body.get("which") == "sfx" else "dialog"
        if body.get("reset"):
            pr.data["fonts"][which] = ""
        else:
            p = pick_font()
            if not p:
                return state()
            try:
                typeset._font(p, 40)
            except Exception:
                return {"error": "Не получилось открыть этот шрифт"}
            pr.data["fonts"][which] = p
        pr.save()
        return state()
    if path == "/api/fonts":
        st = load_settings()
        extra = list(st.get("extra_fonts") or [])
        used = [pr.data["fonts"].get("dialog", ""), pr.data["fonts"].get("sfx", ""), pr.font("dialog"), pr.font("sfx")]
        used += [it["font"] for p in pr.data["pages"] for it in p["items"] if it.get("font")]
        favs = set(st.get("fav_fonts") or [])
        lst = fontlib.scan(extra + used)
        for d in lst:
            d["fav"] = d["path"] in favs
        return {"fonts": lst, "dialog": pr.font("dialog"), "sfx": pr.font("sfx"),
                "dialog_default": not pr.data["fonts"].get("dialog"), "sfx_default": not pr.data["fonts"].get("sfx")}
    if path == "/api/font_fav":
        st = load_settings()
        favs = [f for f in (st.get("fav_fonts") or []) if f != body.get("path")]
        if body.get("on") and body.get("path"):
            favs.append(str(body["path"]))
        st["fav_fonts"] = favs
        save_settings(st)
        return {"ok": True}
    if path == "/api/font_add":
        fp = pick_font()
        if not fp:
            return {"path": ""}
        try:
            typeset._font(fp, 40)
        except Exception:
            return {"error": "Не получилось открыть этот шрифт"}
        st = load_settings()
        st["extra_fonts"] = [f for f in (st.get("extra_fonts") or []) if f != fp] + [fp]
        save_settings(st)
        return {"path": fp}
    if path == "/api/font_set":
        # общий шрифт комикса: для реплик или для звуков ("" — стандартный)
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        which = "sfx" if body.get("which") == "sfx" else "dialog"
        fp = str(body.get("path") or "")
        if fp:
            try:
                typeset._font(fp, 40)
            except Exception:
                return {"error": "Не получилось открыть этот шрифт"}
        pr.mark("font_set:" + which)
        pr.data["fonts"][which] = fp
        pr.save()
        return {"ok": True}
    if path == "/api/translate":
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        st = load_settings()
        cfg = {"url": st.get("tr_url") or translate.DEFAULT_URL, "key": st.get("tr_key") or "", "model": st.get("tr_model") or ""}
        only_missing = not body.get("all")
        pr.mark()
        start_job("Перевод моделью", lambda progress, cancelled: pr.translate_model(cfg, progress, cancelled, only_missing))
        return {"ok": True}
    if path == "/api/opts":
        g = {k: bool(body[k]) for k in GLOBAL_OPTS if k in body}
        if g:                                    # чистка — общая для всех глав
            s = load_settings()
            s["clean_opts"] = {**global_opts(s), **g}
            save_settings(s)
        for k in ("fast", "free_space", "psd_original", "lama", "no_sfx", "psd"):
            if k in body:
                pr.data["opts"][k] = bool(body[k])
        if "per_part" in body:
            pr.data["opts"]["per_part"] = max(1, min(50, int(body["per_part"] or 10)))
        pr.save()
        return state()
    if path == "/api/detect":
        def fn(progress, cancelled):
            _wait_dl("own", progress, cancelled)
            miss = models.missing_models(ROOT)
            if miss:
                def dl(k, n, rel, done, total):
                    mb = f"{done / 1e6:.0f} из {total / 1e6:.0f} МБ" if total > 0 else f"{done / 1e6:.0f} МБ"
                    progress(k, n, f"Скачиваю модель {rel}: {mb}")
                models.download_missing(ROOT, dl)
            _wait_cuda(progress, cancelled)
            pr.detect_all(progress, cancelled)
            return {"kind": "detect"}
        if body.get("fresh"):
            for p in pr.data["pages"]:
                p["detected"] = False
        return {"ok": start_job("Поиск текста", fn)}
    if path == "/api/history":
        return pr.history_list(10) if pr else {"undo": [], "redo": []}
    if path == "/api/history_go":
        # из списка «Последние действия»: вернуться на несколько шагов назад (back > 0) или вперёд
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        n = int(body.get("back", 0))
        r = {"ok": False}
        for _ in range(min(60, abs(n))):
            r2 = pr.step(back=n > 0)
            if not r2.get("ok"):
                break
            r = r2
        r["state"] = state()
        return r
    if path in ("/api/undo", "/api/redo"):
        # Ctrl+Z / Ctrl+Y: шаг назад или вперёд по правкам
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        r = pr.step(back=(path == "/api/undo"))
        r["state"] = state()
        return r
    if path == "/api/layer":
        # мастерская: картинки, маска, коррекция, группы, порядок слоёв
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        i = int(body["page"])
        op = body.get("op")
        res = {}
        try:
            if op == "add":
                s_ = load_settings()
                res = pr.img_add(i, str(body.get("data") or ""), str(body.get("name") or "картинка"),
                                 body.get("x"), body.get("y"), body.get("above"),
                                 auto_bg=bool(s_.get("ws_nobg", True)))
            elif op == "set":
                pr.img_set(i, str(body["id"]), body.get("patch") or {})
            elif op == "match":
                res = {"adj": pr.img_match(i, str(body["id"]))}
            elif op == "mask":
                pr.img_mask(i, str(body["id"]), body.get("mask") or {})
            elif op == "del":
                res = {"kind": pr.layer_del(i, str(body["key"]))}
            elif op == "move":
                pr.layer_move(i, str(body["key"]), str(body["target"]), str(body.get("where") or "above"))
            elif op == "group":
                res = {"id": pr.group_new(i, body.get("key"))}
            elif op == "gset":
                pr.group_set(i, str(body["id"]), body.get("patch") or {})
            elif op == "merge":
                res = {"id": pr.img_merge(i, str(body["id"]))}
            elif op == "new":
                res = {"id": pr.layer_new(i, body.get("above"))}
            elif op == "paste":
                res = {"id": pr.layer_paste(i, int(body["src"]), str(body["key"]))}
            elif op == "lset":
                pr.layer_set(i, str(body["key"]), body.get("patch") or {})
            elif op == "paint":
                pts = _pts(body)
                if not pts:
                    return {"error": "Пустой мазок"}
                o = {"t": "paint", "pts": pts, "r": round(max(0.5, min(400.0, float(body.get("r", 10)))), 1),
                     "c": _hexc(body.get("c")), "op": int(max(1, min(100, float(body.get("opac", 100)))))}
                o.update(_brush_opts(body))
                o.pop("str", None)
                if body.get("erase"):
                    o["erase"] = True
                res = {"id": pr.paint_add(i, body.get("id"), o)}
            elif op == "bucket":
                res = {"id": pr.bucket(i, body.get("id"), {"x": float(body["x"]), "y": float(body["y"]),
                                                           "tol": int(body.get("tol", 24)), "contig": bool(body.get("contig", True)),
                                                           "aa": bool(body.get("aa", True)), "all": bool(body.get("all", True)),
                                                           "c": _hexc(body.get("c")), "op": int(max(1, min(100, float(body.get("opac", 100)))))})}
            elif op == "grad":
                a_, b_ = body.get("a") or [0, 0], body.get("b") or [0, 0]
                o = {"t": "grad", "a": [round(float(a_[0]), 1), round(float(a_[1]), 1)], "b": [round(float(b_[0]), 1), round(float(b_[1]), 1)],
                     "c1": _hexc(body.get("c1")), "c2": _hexc(body.get("c2"), "#ffffff"),
                     "kind": body.get("kind") if body.get("kind") in ("radial", "angle", "reflected", "diamond") else "linear",
                     "op": int(max(1, min(100, float(body.get("opac", 100)))))}
                if body.get("fade"):
                    o["fade"] = True
                if body.get("rev"):
                    o["rev"] = True
                res = {"id": pr.paint_add(i, body.get("id"), o)}
            elif op == "sel":
                res = pr.sel_op(i, body.get("sel") or {})
            elif op == "fillpath":
                polys = [[[float(q[0]), float(q[1])] for q in (pl or [])[:20000] if len(q) >= 2] for pl in (body.get("polys") or [])[:50]]
                res = {"id": pr.fill_path(i, body.get("id"), polys, _hexc(body.get("c")), int(float(body.get("opac", 100))), bool(body.get("erase")))}
            elif op == "fillsel":
                how = body.get("how") if body.get("how") in ("color", "erase") else "lama"
                res = {"id": pr.fill_sel(i, body.get("id"), how, _hexc(body.get("c")))}
                res.update(pr.sel_info(i))
            else:
                return {"error": "Неизвестное действие со слоем"}
        except ValueError as e:
            return {"error": str(e)}
        except (OSError, SyntaxError) as e:
            return {"error": f"Не получилось открыть картинку: {e}"}
        return dict(res, ok=True, page=page_view(pr, i), hist=pr.history())
    if path == "/api/brush":
        # мазок кистью на готовой странице: вернуть оригинал или затереть остаток текста
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        i = int(body["page"])
        pts = [[round(float(x), 1), round(float(y), 1)] for x, y in (body.get("pts") or [])[:5000]]
        if not pts:
            return {"error": "Пустой мазок"}
        tool = body.get("tool")
        op = {"t": tool if tool in ("orig", "recl", "stamp", "smudge", "blur", "sharp", "dodge", "burn") else "erase",
              "r": max(1, min(300, int(round(float(body.get("r", 8)))))), "pts": pts}
        if body.get("tip"):          # мастерская: тип кисти, жёсткость, сила, нажим пера, зерно
            op["pts"] = [[round(float(p_[0]), 1), round(float(p_[1]), 1)] + ([round(max(0.0, min(1.0, float(p_[2]))), 2)] if len(p_) > 2 else [])
                         for p_ in (body.get("pts") or [])[:5000]]
            op.update(_brush_opts(body))
            if tool == "stamp":
                op["off"] = [round(float(v), 1) for v in (body.get("off") or [0, 0])[:2]]
            if tool in ("dodge", "burn") and body.get("rng") in ("shadows", "mid", "high"):
                op["rng"] = body["rng"]
            clip = pr._sel_clip(i)
            if clip:
                op["clipf"] = clip
        pr.mark()
        if not pr.brush_add(i, op):
            pr._undo and pr._undo.pop()
            return {"error": "Кисть работает на готовой странице. Сначала нажми «Старт», чтобы страница была перерисована."}
        return {"ok": True, "page": page_view(pr, i), "hist": pr.history()}
    if path == "/api/brush_object":
        # «По объекту»: обвели рамкой — нейросеть находит контур, кисть срабатывает по нему
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        if not sam.ready(ROOT):
            if DL["running"] and DL["key"] == "sam":
                return {"error": "Модель «По объекту» ещё качается — подожди, проценты внизу окна."}
            return {"error": "need_sam"}
        i = int(body["page"])
        box = [float(v) for v in (body.get("box") or [])[:4]]
        if len(box) != 4 or box[2] < 4 or box[3] < 4:
            return {"error": "Обведи объект рамкой побольше"}
        pr.mark()
        try:
            err = pr.brush_object(i, "orig" if body.get("tool") == "orig" else "erase", box)
        except Exception as e:
            traceback.print_exc()
            err = f"Нейросеть не справилась: {e}"
        if err:
            pr._undo and pr._undo.pop()
            return {"error": err}
        return {"ok": True, "page": page_view(pr, i), "hist": pr.history()}
    if path == "/api/brush_clear":
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        pr.mark()
        pr.brush_clear(int(body["page"]))
        return {"ok": True, "state": state()}
    if path == "/api/item":
        # набор текста складываем в один шаг отмены; остальные правки (сдвиг, размер, стили) — каждая отдельным шагом
        pr.mark(("item:%s:%s:ru" % (body.get("page"), body.get("index"))) if ("ru" in body or "en" in body) else None)
        it = pr.page(int(body["page"]))["items"][int(body["index"])]
        for k in ("en", "ru", "kind"):
            if k in body:
                it[k] = str(body[k]).strip() if k != "kind" else body[k]
        from core.project import dash_only
        if "en" in body and dash_only(it.get("en")):
            # прочерк вместо английского текста: фразу не трогаем и на перевод не отправляем
            it["kind"] = "skip"
            body = dict(body, kind="skip")       # чтобы обновилась картинка с номерами
        if "stroke" in body:  # ручная обводка: включена/выключена, ширина в пикселях, цвет
            v = body["stroke"]
            if not v:
                it.pop("stroke", None)   # вернуть автоматическое определение
            else:
                col = str(v.get("color") or "#ffffff")
                if not (len(col) == 7 and col[0] == "#" and all(c in "0123456789abcdefABCDEF" for c in col[1:])):
                    col = "#ffffff"
                it["stroke"] = {"on": bool(v.get("on")), "w": max(1, min(40, int(round(float(v.get("w") or 3))))),
                                "color": col.lower()}
        if "hide" in body:      # мастерская: спрятать фразу глазиком в слоях (на странице её не видно)
            if body["hide"]:
                it["hide"] = True
            else:
                it.pop("hide", None)
        if "bold" in body:      # жирность всей фразы: true / false, null — как определила программа
            if body["bold"] is None:
                it.pop("bold", None)
            else:
                it["bold"] = bool(body["bold"])
        if "font" in body:
            fp = str(body["font"] or "")
            if fp and os.path.isfile(fp):
                it["font"] = fp
            else:
                it.pop("font", None)
        if "align" in body:  # выравнивание строк, заданное вручную (пусто — как в оригинале)
            if body["align"] in ("left", "center", "right"):
                it["align"] = body["align"]
            else:
                it.pop("align", None)
        if "color" in body:  # цвет текста, заданный вручную (пусто — вернуть найденный автоматически)
            col = str(body["color"] or "")
            if len(col) == 7 and col[0] == "#" and all(c in "0123456789abcdefABCDEF" for c in col[1:]):
                it["color"] = col.lower()
            else:
                it.pop("color", None)
        if "fx" in body:  # тень, прозрачность букв и обводки, наложение, потёртость
            f = body["fx"] or {}
            fx = {}
            for k_, lo, hi in (("fill_a", 0, 100), ("stroke_a", 0, 100), ("wear", 0, 100)):
                if k_ in f:
                    v = int(max(lo, min(hi, float(f[k_]))))
                    if (k_ == "wear" and v > 0) or (k_ != "wear" and v < 100):
                        fx[k_] = v
            if f.get("wear_kind") in ("spots", "grain", "scratch") and fx.get("wear"):
                fx["wear_kind"] = f["wear_kind"]
            if f.get("blend") in ("multiply", "screen", "overlay", "softlight"):
                fx["blend"] = f["blend"]
            sh = f.get("shadow")
            if isinstance(sh, dict):          # выключенный эффект остаётся строкой в списке — с прежними настройками
                col = str(sh.get("color") or "#000000")
                fx["shadow"] = {"on": bool(sh.get("on")), "color": col if re.fullmatch(r"#[0-9a-fA-F]{6}", col) else "#000000",
                                "alpha": int(max(0, min(100, float(sh.get("alpha", 70))))),
                                "dx": int(max(-100, min(100, float(sh.get("dx", 8))))),
                                "dy": int(max(-100, min(100, float(sh.get("dy", 8))))),
                                "blur": int(max(0, min(100, float(sh.get("blur", 10)))))}
            hx = lambda c, d: c if isinstance(c, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", c) else d
            gl = f.get("glow")
            if isinstance(gl, dict):                      # сияние вокруг букв
                fx["glow"] = {"on": bool(gl.get("on")), "color": hx(gl.get("color"), "#ffee66"),
                              "alpha": int(max(0, min(100, float(gl.get("alpha", 90))))),
                              "size": int(max(1, min(150, float(gl.get("size", 25)))))}
            s2 = f.get("stroke2")
            if isinstance(s2, dict):                       # вторая обводка — снаружи первой
                fx["stroke2"] = {"on": bool(s2.get("on")), "color": hx(s2.get("color"), "#111111"),
                                 "w": int(max(1, min(80, float(s2.get("w", 6))))),
                                 "alpha": int(max(0, min(100, float(s2.get("alpha", 100)))))}
            ig = f.get("inglow")
            if isinstance(ig, dict):                       # свечение внутри букв, от краёв к середине
                fx["inglow"] = {"on": bool(ig.get("on")), "color": hx(ig.get("color"), "#fff3a0"),
                                "alpha": int(max(0, min(100, float(ig.get("alpha", 75))))),
                                "size": int(max(1, min(100, float(ig.get("size", 20)))))}
            bv = f.get("bevel")
            if isinstance(bv, dict):                       # объём (выдавленные буквы) или тиснение (свет на буквах)
                fx["bevel"] = {"on": bool(bv.get("on")), "mode": "emboss" if bv.get("mode") == "emboss" else "depth",
                               "color": hx(bv.get("color"), "#7a2a1a"),
                               "size": int(max(1, min(100, float(bv.get("size", 12))))),
                               "angle": int(round(float(bv.get("angle", 135)))) % 360,
                               "alpha": int(max(0, min(100, float(bv.get("alpha", 80)))))}
            od = f.get("order")
            if isinstance(od, list):                       # порядок эффектов в списке «Стили» (верхний поверх)
                keys = [k_ for k_ in od if k_ in typeset.FX_KEYS]
                keys = list(dict.fromkeys(keys))
                if keys:                                   # храним всегда: список в окне и картинка совпадают
                    fx["order"] = keys
            for gk in ("grad", "sgrad"):       # переход цвета букв и обводки — как «Наложение градиента» в фотошопе
                gr = f.get(gk)
                if not isinstance(gr, dict) or not (gr.get("on") or gr.get("stops")):
                    continue
                if gr.get("stops"):
                    stops = [[round(max(0.0, min(100.0, float(p_))), 1), hx(c_, "#000000")]
                             for p_, c_ in list(gr["stops"])[:12]]
                    if len(stops) < 2:
                        continue
                    fx[gk] = {"on": bool(gr.get("on")), "stops": sorted(stops, key=lambda s: s[0]),
                              "style": gr.get("style") if gr.get("style") in typeset.GRAD_STYLES else "linear",
                              "angle": int(round(float(gr.get("angle", 90)))) % 360,
                              "scale": int(max(10, min(300, float(gr.get("scale", 100))))),
                              "reverse": bool(gr.get("reverse")),
                              "opacity": int(max(0, min(100, float(gr.get("opacity", 100)))))}
                elif gk == "grad" and gr.get("on"):   # старая запись: два цвета
                    fx["grad"] = {"on": True, "c1": hx(gr.get("c1"), "#ffee00"), "c2": hx(gr.get("c2"), "#ff3300"),
                                  "angle": int(float(gr.get("angle", 90))) % 360,
                                  "target": gr.get("target") if gr.get("target") in ("fill", "stroke", "both") else "fill"}
            sw_ = f.get("shown")
            if isinstance(sw_, list):                      # эффекты, добавленные в список (и выключенные тоже)
                sw_ = list(dict.fromkeys(k_ for k_ in sw_ if k_ in typeset.FX_KEYS))
                if sw_:
                    fx["shown"] = sw_
            if fx:
                it["fx"] = fx
            else:
                it.pop("fx", None)
        if "adj" in body:  # ручная правка положения и размера текста
            a = body["adj"]
            if not a:
                it.pop("adj", None)
            else:
                it["adj"] = {"dx": round(float(a.get("dx", 0)), 1), "dy": round(float(a.get("dy", 0)), 1),
                             "scale": round(max(0.3, min(4.0, float(a.get("scale", 1)))), 3)}
                rot = float(a.get("rot", 0) or 0)      # ручной поворот в градусах, плюс — по часовой стрелке
                rot = round((rot + 180.0) % 360.0 - 180.0, 1)
                if abs(rot) >= 0.05:
                    it["adj"]["rot"] = rot
                ls = round(max(0.5, min(3.0, float(a.get("ls", 1) or 1))), 3)   # расстояние между строками
                if abs(ls - 1.0) > 0.005:
                    it["adj"]["ls"] = ls
                pp = a.get("persp")       # перспектива: сдвиги четырёх углов в пикселях страницы
                if isinstance(pp, list) and len(pp) == 4:
                    pp = [[round(max(-5000.0, min(5000.0, float(v))), 1) for v in pt[:2]] for pt in pp]
                    if any(abs(v) > 0.5 for pt in pp for v in pt):
                        it["adj"]["persp"] = pp
                if a.get("vert"):               # буквы столбиком
                    it["adj"]["vert"] = True
                for k in ("vs", "hs"):          # высота и ширина букв, как «масштаб по вертикали/горизонтали» в фотошопе
                    v = round(max(0.3, min(3.0, float(a.get(k, 1) or 1))), 3)
                    if abs(v - 1.0) > 0.005:
                        it["adj"][k] = v
                # мастерская: трекинг (тысячные доли кегля), кернинг выкл, смещение строки (px), наклон (°), регистр
                tr = int(round(max(-300.0, min(1500.0, float(a.get("track", 0) or 0)))))
                if tr:
                    it["adj"]["track"] = tr
                if a.get("kern") == "off":
                    it["adj"]["kern"] = "off"
                bs = round(max(-500.0, min(500.0, float(a.get("base", 0) or 0))), 1)
                if abs(bs) >= 0.1:
                    it["adj"]["base"] = bs
                sk = round(max(-45.0, min(45.0, float(a.get("skew", 0) or 0))), 1)
                if abs(sk) >= 0.1:
                    it["adj"]["skew"] = sk
                if a.get("caps") in ("all", "small"):
                    it["adj"]["caps"] = a["caps"]
                for f_ in ("flipx", "flipy"):         # отражение по горизонтали и вертикали
                    if a.get(f_):
                        it["adj"][f_] = True
                w_ = a.get("warp")                     # изгиб, как «Деформация текста» в фотошопе
                if isinstance(w_, dict) and w_.get("form") in typeset.WARP_FORMS:
                    it["adj"]["warp"] = {"form": w_["form"]} | {k_: int(max(-100, min(100, float(w_.get(k_, 0) or 0))))
                                                                for k_ in ("bend", "hd", "vd")}
                m_ = a.get("mesh")                     # сетка с ручками: сдвиги узлов в долях слоя
                if isinstance(m_, dict):
                    n_ = int(m_.get("n", 4))
                    pts_ = m_.get("pts") or []
                    if 2 <= n_ <= 8 and len(pts_) == (n_ + 1) ** 2:
                        pts_ = [[round(max(-2.0, min(2.0, float(p_[0]))), 4), round(max(-2.0, min(2.0, float(p_[1]))), 4)] for p_ in pts_]
                        it["adj"]["mesh"] = {"n": n_, "pts": pts_}
                        for k_ in ("bx", "by", "bw", "bh"):      # где сетку начали тянуть (для ручек в окне)
                            if isinstance(m_.get(k_), (int, float)):
                                it["adj"]["mesh"][k_] = round(float(m_[k_]), 1)
        pr.save()
        if "kind" in body or "en" in body:
            pr.refresh_numbered(int(body["page"]))
        res = {"ok": True, "stats": pr.stats()}
        if body.get("live"):
            # быстрая правка: перерисовать только эту фразу, без чистки и без записи файлов на каждое движение
            live = False
            if not JOB["running"]:
                try:
                    live = pr.live_update(int(body["page"]), int(body["index"]))
                except Exception:
                    traceback.print_exc()
            res["live"] = bool(live)
            res["page"] = page_view(pr, int(body["page"]))
        return res
    if path == "/api/save":
        # кнопка «Сохранить»: дописать на диск всё, что есть только в памяти, и доложить в «Готово» страницы без текста
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа — она сохраняет страницы сама."}
        pr.flush()
        pr.save()
        copied = pr.copy_plain()
        ready = sum(1 for p in pr.data["pages"] if (pr.out / f"{pr.out_name(p)}.png").is_file())
        return {"ok": True, "unsaved": pr.unsaved(), "copied": copied, "ready": ready, "total": len(pr.data["pages"]),
                "out": str(pr.out)}
    if path == "/api/warm":
        # окно открыло готовую страницу: заранее подготовить её к быстрой правке
        i = int(body.get("page", 0))
        if not JOB["running"] and 0 <= i < len(pr.data["pages"]):
            def warm():
                try:
                    # только уже готовую и не изменившуюся страницу: просмотр ничего не перерисовывает сам
                    if not JOB["running"] and not pr.needs_render(pr.page(i)):
                        pr.live_open(i)
                except Exception:
                    traceback.print_exc()
            threading.Thread(target=warm, daemon=True).start()
        return {"ok": True}
    if path == "/api/bbox":
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        pr.mark()
        it = pr.set_bbox(int(body["page"]), int(body["index"]), body["bbox"])
        return {"ok": True, "en": it["en"], "bbox": it["bbox"], "state": state()}
    if path == "/api/add_item":
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        if models.missing_models(ROOT):
            return {"error": "Сначала нажми «Найти текст» — нужно скачать модели"}
        pr.mark()
        it = pr.add_item(int(body["page"]), body["bbox"], body.get("kind", "dialog"))
        return {"ok": True, "n": it["n"], "en": it["en"], "state": state()}
    if path == "/api/remove_item":
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        i = int(body["page"])
        pr.mark()
        try:
            it = pr.remove_item(i, int(body["index"]))
        except IndexError:
            return {"error": "Фраза не найдена"}
        if it.get("copy"):
            try:
                pr.live_open(i)              # под копией ничего не стиралось — страницу можно перерисовать сразу
            except Exception:
                traceback.print_exc()
        return {"ok": True, "state": state()}
    if path == "/api/paste_item":
        # Ctrl+V: копия фразы со всем оформлением на открытую страницу
        if JOB["running"]:
            return {"error": "Подожди, пока закончится текущая работа"}
        pr.mark()
        try:
            it = pr.paste_item(int(body["src"]), int(body["index"]), int(body["page"]))
        except (ValueError, IndexError) as e:
            return {"error": str(e) or "Фраза не найдена"}
        try:
            pr.live_open(int(body["page"]))       # страница уже готова — сразу показать копию на ней
        except Exception:
            traceback.print_exc()
        return {"ok": True, "n": it["n"], "state": state()}
    if path == "/api/export":
        return pr.export_text(int(body.get("part", 0)), bool(body.get("only_missing")))
    if path == "/api/import":
        pr.mark()
        r = pr.import_text(body.get("text", ""))
        r["state"] = state()
        return r
    if path == "/api/undo_import":
        pr.mark()
        return {"restored": pr.undo_import(), "state": state()}
    if path == "/api/run":
        pages = body.get("pages")
        if pages is None:
            pages = [i for i, p in enumerate(pr.data["pages"]) if pr._active(p)]
            if body.get("only_new"):
                pages = [i for i in pages if pr.needs_render(pr.page(i))]
                if not pages:
                    return {"error": "Все страницы уже готовы и перевод не менялся. Чтобы переделать, нажми «Все заново»."}
        if not pages:
            return {"error": "Нет страниц с переводом. Сначала вставь ответ ChatGPT (шаг 3)."}
        s = load_settings()
        exported = None
        ef = DATA / "qwen_api.json"
        if ef.is_file():
            try:
                exported = json.loads(ef.read_text(encoding="utf-8"))
            except Exception:
                return {"error": "Файл qwen_api.json повреждён — удали его или экспортируй заново"}
        ctx = {"server": comfy.find_server(s.get("comfy_url", "")), "force": bool(body.get("force")),
               "exported": exported, "comfy": qwen_opts(s), "comfy_url": s.get("comfy_url", ""),
               "comfy_dir": s.get("comfy_dir", "")}

        use_lama = bool(pr.data["opts"].get("lama"))
        if not use_lama and not _comfy_ok(s) and lama.ready(ROOT):
            use_lama = True        # ComfyUI нет, а умная заливка скачана — чистим ею, а не останавливаемся
            print("ComfyUI не найден — текст поверх рисунка стираю умной заливкой LaMa", flush=True)
        if use_lama:
            ctx["cleaner"] = "lama"

        def fn(progress, cancelled):
            if use_lama:
                _wait_dl("lama", progress, cancelled)
            if use_lama and not lama.ready(ROOT):
                def dl(k, n, rel, done, total):
                    mb = f"{done / 1e6:.0f} из {total / 1e6:.0f} МБ" if total > 0 else f"{done / 1e6:.0f} МБ"
                    progress(0, 1, f"Скачиваю умную заливку LaMa: {mb}")
                models.download_extra(ROOT, "lama", dl)
            if use_lama:
                _wait_cuda(progress, cancelled)
            else:
                _wait_dl("comfy", progress, cancelled)      # свой ComfyUI ещё качается — дождаться
            r = pr.run([int(i) for i in pages], progress, cancelled, ctx)
            r["kind"] = "run"
            return r
        return {"ok": start_job("Чистка и вставка перевода", fn, [int(i) for i in pages]),
                "comfy": bool(use_lama or _comfy_ok(s))}
    if path == "/api/open_dir":
        which = body.get("which")
        target = {"out": pr.out, "numbered": pr.numbered_dir(), "src": pr.src, "root": ROOT}.get(which, ROOT)
        open_path(Path(target))
        return {"ok": True}
    return {"error": "Неизвестная команда"}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _send(self, code: int, data: bytes, ctype: str, cache: bool = False):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        # картинки, у которых в ссылке есть «версия» (t=…), окно может держать у себя: при любой правке
        # ссылка меняется. Так при листании страниц картинка не читается и не распаковывается заново.
        self.send_header("Cache-Control", "private, max-age=86400" if cache and code == 200 else "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _json(self, obj, code=200):
        self._send(code, json.dumps(obj, ensure_ascii=False).encode("utf-8"), "application/json; charset=utf-8")

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(u.query)
        if u.path in ("/", "/index.html"):
            # то, что окно помнит между запусками (гайды, инструменты мастерской, недавние цвета), хранится
            # в settings.json: у окна программы своя память может сбрасываться при закрытии
            ui = json.dumps(load_settings().get("ui") or {}, ensure_ascii=False).replace("</", "<\\/")
            html = (APP / "ui" / "index.html").read_bytes().replace(b"/*TB_UI*/{}", ui.encode("utf-8"), 1)
            return self._send(200, html, "text/html; charset=utf-8")
        if u.path == "/api/state":
            return self._json(state())
        if u.path.startswith("/uifont/"):
            # шрифт окна программы (Inter) — едет вместе с программой, одинаков на любом компьютере
            name = u.path.rsplit("/", 1)[-1]
            f = APP / "ui" / "fonts" / name
            if name.endswith(".ttf") and "/" not in name and "\\" not in name and f.is_file():
                return self._send(200, f.read_bytes(), "font/ttf")
            return self._send(404, b"", "text/plain")
        if u.path == "/icon":
            # своя иконка кнопки: файл <имя>.svg или <имя>.png в папке app/ui/icons
            name = "".join(c for c in q.get("name", [""])[0] if c.isalnum() or c == "_")[:40]
            for ext, ctype in ((".svg", "image/svg+xml"), (".png", "image/png")):
                f = APP / "ui" / "icons" / (name + ext)
                if name and f.is_file():
                    return self._send(200, f.read_bytes(), ctype)
            return self._send(404, b"", "text/plain")
        if u.path == "/wm_preview":
            # как будет выглядеть знак: на странице главы (на той, что открыта) или на сером листе
            pr = STATE["project"]
            src = None
            try:
                if pr and pr.data.get("pages"):
                    i = max(0, min(int(q.get("page", ["0"])[0]), len(pr.data["pages"]) - 1))
                    src = pr.src / pr.page(i)["file"]
                elif pr and pr.files():
                    src = pr.src / pr.files()[0]
                if src is None:
                    for r in load_settings().get("recent", []):
                        f = recent._first_image(r.get("path", ""))
                        if f:
                            src = Path(f)
                            break
                if q.get("zoom"):
                    data = watermark.preview_zoom(src, watermark.current())
                    if not data:
                        return self._send(404, b"", "text/plain")
                else:
                    data = watermark.preview(src, watermark.current())
            except Exception:
                traceback.print_exc()
                return self._send(404, b"", "text/plain")
            return self._send(200, data, "image/jpeg")
        if u.path == "/pthumb":
            # маленькая картинка страницы для списка слева: готовая, если есть, иначе оригинал
            pr = STATE["project"]
            try:
                i = int(q["page"][0])
                page = pr.page(i)
                f = pr.out / f"{pr.out_name(page)}.png"
                if not (q.get("kind", ["out"])[0] == "out" and f.is_file()):
                    f = pr.src / page["file"]
                st = f.stat()
                tdir = pr.dir / "thumbs"
                key = hashlib.md5(f"{f}|{st.st_size}|{st.st_mtime_ns}".encode("utf-8")).hexdigest()[:12]
                tf = tdir / f"{Path(page['file']).stem}_{key}.jpg"
                if not tf.is_file():
                    from PIL import Image
                    tdir.mkdir(exist_ok=True)
                    for old in tdir.glob(f"{Path(page['file']).stem}_*.jpg"):
                        old.unlink(missing_ok=True)
                    with Image.open(f) as im:
                        im = im.convert("RGB")
                        im.thumbnail((240, 720), Image.LANCZOS)
                        im.save(tf, "JPEG", quality=80)
                data = tf.read_bytes()
            except Exception:
                return self._send(404, b"", "text/plain")
            return self._send(200, data, "image/jpeg", cache="t" in q)
        if u.path == "/thumb":
            # картинка первой страницы недавней главы для стартового экрана
            data = recent.thumb(DATA / "recent", load_settings(), q.get("k", [""])[0][:16])
            if not data:
                return self._send(404, b"", "text/plain")
            return self._send(200, data, "image/jpeg")
        if u.path == "/fontprev":
            # образец текста выбранным шрифтом для окна «Шрифты»
            try:
                fp = q["path"][0]
                if not fontlib.known(fp, load_settings().get("extra_fonts")):
                    return self._send(404, b"", "text/plain")
                data = fontlib.preview(fp, q.get("text", [""])[0][:80], bool(q.get("big")))
            except Exception:
                return self._send(404, b"", "text/plain")
            return self._send(200, data, "image/png")
        if u.path == "/layerthumb":
            # маленькая картинка слоя для списка слоёв мастерской
            pr: Project | None = STATE["project"]
            try:
                from core import imglayers
                st = pr.stack(pr.page(int(q["page"][0])))
                e = next(x for x in st if x.get("i") == q["id"][0] or x.get("p") == q["id"][0])
                if "p" in e:            # слой кистей: маленькая картинка нарисованного
                    import io as _io
                    from PIL import Image as _Im
                    with pr._lock:
                        if not pr.live_open(int(q["page"][0])):
                            raise ValueError
                        img, _l, _t = pr._paint_render(e)
                    im = _Im.fromarray(img, "RGBA")
                    im.thumbnail((56, 56))
                    buf = _io.BytesIO()
                    im.save(buf, "PNG")
                    data = buf.getvalue()
                else:
                    data = imglayers.thumb_png(pr.dir, e)
                if not data:
                    raise ValueError
            except Exception:
                return self._send(404, b"", "text/plain")
            return self._send(200, data, "image/png", cache="t" in q)
        if u.path == "/under":
            # страница без слоя кистей: под ним — для живого ластика кисти
            pr: Project | None = STATE["project"]
            try:
                data = pr.under_jpeg(int(q["page"][0]), q["id"][0][:64])
            except Exception:
                data = None
            if not data:
                return self._send(404, b"", "text/plain")
            return self._send(200, data, "image/jpeg")
        if u.path == "/img":
            pr: Project | None = STATE["project"]
            try:
                page = pr.page(int(q["page"][0]))
                stem = Path(page["file"]).stem
                kind = q.get("kind", ["src"])[0]
                f = {"src": pr.src / page["file"], "num": pr.numbered_dir() / f"{stem}.jpg",
                     "out": pr.out / f"{pr.out_name(page)}.png", "clean": pr.dir / "clean" / f"{stem}.png"}[kind]
                mem = pr.live_jpeg(int(q["page"][0])) if kind == "out" else None
                vcache = "t" in q and kind in ("src", "out", "clean")
                if mem is not None:      # после быстрой правки картинка в памяти новее файла
                    return self._send(200, mem, "image/jpeg", cache=vcache)
                data = f.read_bytes()
            except Exception:
                return self._send(404, b"", "text/plain")
            ext = f.suffix.lower()
            ctype = {"png": "image/png", "jpg": "image/jpeg", "jpeg": "image/jpeg", "webp": "image/webp",
                     "bmp": "image/bmp"}.get(ext.strip("."), "application/octet-stream")
            return self._send(200, data, ctype, cache=vcache)
        self._send(404, b"", "text/plain")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0) or 0)
        try:
            body = json.loads(self.rfile.read(n).decode("utf-8")) if n else {}
        except Exception:
            body = {}
        host = (self.headers.get("Host") or "").split(":")[0]
        if host not in ("127.0.0.1", "localhost"):
            return self._json({"error": "forbidden"}, 403)
        try:
            self._json(api(urllib.parse.urlparse(self.path).path, body))
        except Exception as e:
            traceback.print_exc()
            self._json({"error": f"{type(e).__name__}: {e}"})


def _find_browser() -> str | None:
    """Edge или Chrome, если установлены (они умеют открывать страницу отдельным окном)."""
    roots = [os.environ.get(k, "") for k in ("PROGRAMFILES(X86)", "PROGRAMFILES", "LOCALAPPDATA")]
    rels = [r"Microsoft\Edge\Application\msedge.exe", r"Google\Chrome\Application\chrome.exe",
            r"BraveSoftware\Brave-Browser\Application\brave.exe", r"Yandex\YandexBrowser\Application\browser.exe",
            r"Vivaldi\Application\vivaldi.exe"]
    for rel in rels:
        for root in roots:
            if root and os.path.isfile(os.path.join(root, rel)):
                return os.path.join(root, rel)
    return None


def _console(show: bool, hide: bool = False) -> None:
    """Свернуть, спрятать или вернуть чёрное окно, из которого запущена программа."""
    if os.name != "nt":
        return
    try:
        import ctypes
        h = ctypes.windll.kernel32.GetConsoleWindow()
        if h:
            # 9 — вернуть, 0 — спрятать совсем, 7 — свернуть, не забирая фокус
            ctypes.windll.user32.ShowWindow(h, 9 if show else (0 if hide else 7))
    except Exception:
        pass


class _Tee:
    """Всё, что программа пишет в чёрное окно, дублируется в файл transbik.log — окно может быть спрятано."""

    def __init__(self, stream, log):
        self.stream, self.log = stream, log

    def write(self, text):
        for f in (self.stream, self.log):
            try:
                f.write(text)
                f.flush()
            except Exception:
                pass
        return len(text)

    def flush(self):
        for f in (self.stream, self.log):
            try:
                f.flush()
            except Exception:
                pass

    def __getattr__(self, name):
        return getattr(self.stream, name)


def _start_log() -> None:
    # журнал дописывается, чтобы перезапуск не стирал прошлую работу; когда он разрастается,
    # прошлое уходит в transbik.old.log
    path = LOGS / "transbik.log"
    try:
        LOGS.mkdir(parents=True, exist_ok=True)
        if path.is_file() and path.stat().st_size > 2_000_000:
            os.replace(path, LOGS / "transbik.old.log")
        log = open(path, "a", encoding="utf-8", errors="replace")
        log.write("\n")
    except Exception:
        return
    sys.stdout, sys.stderr = _Tee(sys.stdout, log), _Tee(sys.stderr, log)


def _has_webview2() -> bool:
    """Установлен ли в Windows компонент WebView2 (в Windows 11 он есть всегда)."""
    try:
        import winreg
    except Exception:
        return False
    guid = "{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
    for root, key in ((winreg.HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\" + guid),
                      (winreg.HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\" + guid),
                      (winreg.HKEY_CURRENT_USER, "Software\\Microsoft\\EdgeUpdate\\Clients\\" + guid)):
        try:
            with winreg.OpenKey(root, key) as k:
                pv = str(winreg.QueryValueEx(k, "pv")[0])
                if pv and pv != "0.0.0.0":
                    return True
        except OSError:
            continue
    return False


def _unpack_libs() -> Path | None:
    """Части собственного окна лежат архивами в app/window; при первом запуске распаковываем их в папку libs."""
    whls = sorted((APP / "window").glob("*.whl"))
    if not whls:
        return None
    # своя подпапка: в libs лежат и другие файлы программы (журнал ComfyUI, водяной знак, картинки глав),
    # их при распаковке трогать нельзя
    dst = ROOT / "libs" / "py"
    stamp = dst / ".ready"
    want = "\n".join(f"{w.name}:{w.stat().st_size}" for w in whls)
    try:
        if stamp.is_file() and stamp.read_text(encoding="utf-8") == want:
            return dst
    except Exception:
        pass
    import shutil
    import zipfile
    print("Готовлю окно программы (это делается один раз)…", flush=True)
    shutil.rmtree(dst, ignore_errors=True)
    dst.mkdir(parents=True, exist_ok=True)
    for k, w in enumerate(whls):
        _stage(f"Готовлю окно программы, это делается один раз: часть {k + 1} из {len(whls)}…")
        with zipfile.ZipFile(w) as z:
            z.extractall(dst)
    _stage("Открываю окно…")
    stamp.write_text(want, encoding="utf-8")
    return dst


def _close_splash() -> None:
    """Окно программы открылось — убрать заставку «Transbik — запуск» из Transbik.exe.
    Заставка и сама ищет окно программы, но если она этого не заметила (или зависла), она висела бы
    поверх всего. Сначала просим её закрыться, не послушалась — закрываем Transbik.exe (сама программа
    от этого не закрывается: она отдельный процесс)."""
    if os.name != "nt":
        return
    try:
        import ctypes
        from ctypes import wintypes
        user32, kernel32 = ctypes.windll.user32, ctypes.windll.kernel32
        user32.FindWindowW.restype = wintypes.HWND
        for _ in range(60):                       # заставка могла появиться не сразу — смотрим минуту
            h = user32.FindWindowW("TransbikSplash", None)
            if h:
                user32.PostMessageW(h, 0x0010, 0, 0)          # WM_CLOSE
                time.sleep(1.5)
                if user32.IsWindow(h):
                    pid = wintypes.DWORD()
                    user32.GetWindowThreadProcessId(h, ctypes.byref(pid))
                    if pid.value and pid.value != os.getpid():
                        hp = kernel32.OpenProcess(0x0001, False, pid.value)      # PROCESS_TERMINATE
                        if hp:
                            kernel32.TerminateProcess(hp, 0)
                            kernel32.CloseHandle(hp)
                            print("Заставка запуска не закрылась сама — убрал её.", flush=True)
                return
            time.sleep(1.0)
    except Exception:
        traceback.print_exc()


APP_ID = "ByLaserbik.Transbik"


def _style_titlebar(title_hint: str = "Transbik") -> None:
    """Полоса заголовка окна в цветах программы (Windows 11): фон как у верхней панели, тихий серый текст,
    тонкая рамка. Окно остаётся обычным окном Windows — прилипание к краям, разворот, тень работают как всегда."""
    if os.name != "nt":
        return
    try:
        import ctypes
        from ctypes import wintypes
        user32, dwm = ctypes.windll.user32, ctypes.windll.dwmapi
        pid, found = os.getpid(), []
        proto = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def cb(hwnd, _lp):
            p_ = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p_))
            if p_.value == pid and user32.IsWindowVisible(hwnd):
                buf = ctypes.create_unicode_buffer(512)
                user32.GetWindowTextW(hwnd, buf, 512)
                if title_hint in buf.value:
                    found.append(hwnd)
                    return False
            return True
        user32.EnumWindows(proto(cb), 0)
        if not found:
            return
        hwnd = wintypes.HWND(found[0])

        def put(attr: int, value: int) -> None:
            v = ctypes.c_uint(value)
            dwm.DwmSetWindowAttribute(hwnd, attr, ctypes.byref(v), ctypes.sizeof(v))

        rgb = lambda h: int(h[5:7] + h[3:5] + h[1:3], 16)      # #rrggbb → COLORREF (0x00bbggrr)  # noqa: E731
        put(20, 1)                       # тёмные кнопки окна (свернуть, развернуть, закрыть)
        put(35, rgb("#191b21"))          # фон полосы — как у верхней панели программы, они сливаются в одно
        put(36, rgb("#a4a9b6"))          # текст заголовка — приглушённый, как подписи в программе
        put(34, rgb("#2c2f3a"))          # рамка окна — та же линия, что под верхней панелью
    except Exception:
        traceback.print_exc()


# ---------- своя полоска окна (окно без серой полосы Windows) ----------
# Кнопки «свернуть / развернуть / закрыть», перетаскивание и края для изменения размера нарисованы в самой
# программе (index.html, #wbar). Перетаскивание и изменение размера делает сама Windows: программа только
# говорит ей «пользователь взялся за заголовок / за этот край» — поэтому окно двигается плавно, как обычное.
_HT = {"l": 10, "r": 11, "t": 12, "tl": 13, "tr": 14, "b": 15, "bl": 16, "br": 17}


def _win_frameless() -> bool:
    """Своя полоска вместо полосы Windows. В settings.json "window_frame": "windows" — вернуть обычную рамку."""
    return os.name == "nt" and load_settings().get("window_frame") != "windows"


def _fit_max_bounds(form) -> None:
    """Окно без рамки при развороте закрыло бы панель задач — ограничиваем разворот рабочей областью
    того экрана, на котором окно сейчас. Вызывается в потоке окна."""
    try:
        from System.Windows.Forms import Screen
        from System.Drawing import Rectangle
        sc = Screen.FromRectangle(form.Bounds)
        wa, b = sc.WorkingArea, sc.Bounds
        form.MaximizedBounds = Rectangle(wa.X - b.X, wa.Y - b.Y, wa.Width, wa.Height)
    except Exception:
        traceback.print_exc()


def _frameless_prepare(window) -> None:
    """Перед показом окна (в потоке окна): разворот без панели задач, следим за переездом на другой экран."""
    form = getattr(window, "native", None)
    if form is None:
        return
    _fit_max_bounds(form)
    try:
        form.LocationChanged += lambda *_a: _fit_max_bounds(form)
    except Exception:
        traceback.print_exc()


def _frameless_styles(hwnd: int) -> None:
    """Окну без рамки возвращаем «системное меню» и кнопку свернуть (невидимые): тогда щелчок по значку
    на панели задач сворачивает и разворачивает окно, как у обычных программ."""
    try:
        import ctypes
        user32 = ctypes.windll.user32
        get = getattr(user32, "GetWindowLongPtrW", user32.GetWindowLongW)
        put = getattr(user32, "SetWindowLongPtrW", user32.SetWindowLongW)
        get.restype = put.restype = ctypes.c_ssize_t
        get.argtypes = [ctypes.c_void_p, ctypes.c_int]
        put.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_ssize_t]
        st = get(hwnd, -16)                                     # GWL_STYLE
        put(hwnd, -16, st | 0x00080000 | 0x00020000)           # WS_SYSMENU | WS_MINIMIZEBOX
    except Exception:
        traceback.print_exc()


def _win_hwnd() -> int:
    win = NATIVE["win"]
    if NATIVE.get("hwnd"):
        return NATIVE["hwnd"]
    try:
        h = int(win.native.Handle.ToInt64())
        NATIVE["hwnd"] = h
        return h
    except Exception:
        return 0


def _win_is_max() -> bool:
    try:
        import ctypes
        return bool(ctypes.windll.user32.IsZoomed(_win_hwnd()))
    except Exception:
        return False


def _win_grab(ht: int) -> bool:
    """Передать Windows «пользователь держит заголовок (или край) мышкой» — дальше она двигает окно сама."""
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.windll.user32
    hwnd = _win_hwnd()
    if not hwnd or not (user32.GetAsyncKeyState(0x01) & 0x8000):     # кнопку мыши уже отпустили
        return False
    pt = wintypes.POINT()
    user32.GetCursorPos(ctypes.byref(pt))
    if ht == 2 and user32.IsZoomed(hwnd):
        # тянут развёрнутое окно — сначала вернуть обычный размер, окно «садится» под курсор
        rc = wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rc))
        fx = (pt.x - rc.left) / max(1, rc.right - rc.left)
        NATIVE["win"].restore()
        time.sleep(0.05)
        user32.GetWindowRect(hwnd, ctypes.byref(rc))
        w = rc.right - rc.left
        user32.SetWindowPos(hwnd, None, int(pt.x - w * fx), pt.y - 11, 0, 0, 0x0001 | 0x0004 | 0x0010)
        if not (user32.GetAsyncKeyState(0x01) & 0x8000):
            return True
    lp = ((pt.y & 0xFFFF) << 16) | (pt.x & 0xFFFF)
    user32.ReleaseCapture()
    user32.PostMessageW(wintypes.HWND(hwnd), 0x00A1, ht, lp)            # WM_NCLBUTTONDOWN
    return True


def win_op(op: str, body: dict) -> dict:
    """Кнопки своей полоски окна."""
    win = NATIVE["win"]
    if op == "ask_seen":                 # страница показала вопрос «Закрыть?» — значит, она живая
        NATIVE["ask_seen"] = True
        return {"ok": True}
    if op == "quit" and win is not None:  # ответ «Закрыть» на вопрос при закрытии
        NATIVE["force_close"] = True
        threading.Thread(target=win.destroy, daemon=True).start()
        return {"ok": True}
    if op == "info" or win is None or not NATIVE.get("frameless"):
        return {"native": bool(win is not None and NATIVE.get("frameless")), "max": _win_is_max() if win else False}
    try:
        if op == "min":
            win.minimize()
        elif op == "max":
            if _win_is_max():
                win.restore()
            else:
                try:
                    from System import Func, Type
                    win.native.Invoke(Func[Type](lambda: _fit_max_bounds(win.native)))
                except Exception:
                    traceback.print_exc()
                win.maximize()
        elif op == "close":
            import ctypes
            ctypes.windll.user32.PostMessageW(_win_hwnd(), 0x0010, 0, 0)    # WM_CLOSE — как крестик Windows
        elif op == "drag":
            _win_grab(2)                                                     # HTCAPTION
        elif op == "size":
            ht = _HT.get(str(body.get("edge") or ""))
            if ht and not _win_is_max():
                _win_grab(ht)
    except Exception:
        traceback.print_exc()
    time.sleep(0.03)
    return {"native": True, "max": _win_is_max()}


def _taskbar_progress_loop() -> None:
    """Ход работы на значке программы в панели задач Windows: значок заполняется зелёным, пока идёт «Старт»
    (поиск, перевод, вставка); красный — если работа остановилась с ошибкой. Видно и у свёрнутого окна."""
    if os.name != "nt":
        return
    try:
        import ctypes
        from ctypes import wintypes
        ole = ctypes.windll.ole32
        ole.CoInitialize(None)

        class GUID(ctypes.Structure):
            _fields_ = [("a", ctypes.c_uint32), ("b", ctypes.c_uint16), ("c", ctypes.c_uint16), ("d", ctypes.c_ubyte * 8)]

        def guid(s: str) -> GUID:
            g = GUID()
            ole.CLSIDFromString(ctypes.c_wchar_p(s), ctypes.byref(g))
            return g
        clsid, iid = guid("{56FDF344-FD6D-11d0-958A-006097C9A090}"), guid("{EA1AFB91-9E28-4B86-90E9-9E9F8A5EEFAF}")
        tb = ctypes.c_void_p()
        if ole.CoCreateInstance(ctypes.byref(clsid), None, 1 | 4, ctypes.byref(iid), ctypes.byref(tb)) != 0 or not tb:
            return
        vt = ctypes.cast(ctypes.cast(tb, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
        hr_init = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p)(vt[3])
        set_value = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, wintypes.HWND, ctypes.c_ulonglong, ctypes.c_ulonglong)(vt[9])
        set_state = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, wintypes.HWND, ctypes.c_int)(vt[10])
        hr_init(tb)
        last = None
        while NATIVE.get("win") is not None:
            hwnd = _win_hwnd()
            if hwnd:
                if JOB["running"]:
                    total, done = int(JOB.get("total") or 0), int(JOB.get("done") or 0)
                    cur = ("val", min(done, total), total) if total > 0 else ("busy",)
                elif JOB.get("error") and time.time() - (JOB.get("ended") or 0) < 6:
                    cur = ("err",)
                else:
                    cur = ("off",)
                if cur != last:
                    h = wintypes.HWND(hwnd)
                    if cur[0] == "val":
                        if not last or last[0] != "val":
                            set_state(tb, h, 2)                         # TBPF_NORMAL — зелёная полоса
                        set_value(tb, h, cur[1], cur[2])
                    elif cur[0] == "busy":
                        set_state(tb, h, 1)                             # TBPF_INDETERMINATE — бегущая полоса
                    elif cur[0] == "err":
                        set_state(tb, h, 2)
                        set_value(tb, h, 1, 1)
                        set_state(tb, h, 4)                             # TBPF_ERROR — красная
                    else:
                        set_state(tb, h, 0)                             # TBPF_NOPROGRESS
                    last = cur
            time.sleep(0.4)
    except Exception:
        traceback.print_exc()


def _taskbar_identity(title_hint: str = "Transbik") -> None:
    """Чтобы панель задач считала окно программой Transbik, а не Python: при закреплении
    на панель закрепляется Transbik.exe с его значком, а не pythonw.exe."""
    if os.name != "nt":
        return
    try:
        import ctypes
        from ctypes import wintypes

        user32, shell32 = ctypes.windll.user32, ctypes.windll.shell32
        exe = ROOT / "Transbik.exe"
        # окно этого процесса с «Transbik» в заголовке
        pid = os.getpid()
        found = []
        proto = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def cb(hwnd, _lp):
            p_ = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p_))
            if p_.value == pid and user32.IsWindowVisible(hwnd):
                buf = ctypes.create_unicode_buffer(512)
                user32.GetWindowTextW(hwnd, buf, 512)
                if title_hint in buf.value:
                    found.append(hwnd)
                    return False
            return True

        user32.EnumWindows(proto(cb), 0)
        if not found:
            return

        class GUID(ctypes.Structure):
            _fields_ = [("d1", ctypes.c_uint32), ("d2", ctypes.c_uint16), ("d3", ctypes.c_uint16), ("d4", ctypes.c_ubyte * 8)]

        def guid(s_):
            import uuid
            u = uuid.UUID(s_)
            g = GUID(u.fields[0], u.fields[1], u.fields[2], (ctypes.c_ubyte * 8)(*u.bytes[8:]))
            return g

        class PROPERTYKEY(ctypes.Structure):
            _fields_ = [("fmtid", GUID), ("pid", ctypes.c_uint32)]

        class PROPVARIANT(ctypes.Structure):
            _fields_ = [("vt", ctypes.c_ushort), ("r1", ctypes.c_ushort), ("r2", ctypes.c_ushort), ("r3", ctypes.c_ushort),
                        ("val", ctypes.c_void_p), ("pad", ctypes.c_void_p)]

        fmt = "{9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}"
        store = ctypes.c_void_p()
        iid = guid("{886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99}")       # IPropertyStore
        if shell32.SHGetPropertyStoreForWindow(wintypes.HWND(found[0]), ctypes.byref(iid), ctypes.byref(store)) != 0:
            return
        vtbl = ctypes.cast(ctypes.cast(store, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
        SetValue = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, ctypes.POINTER(PROPERTYKEY), ctypes.POINTER(PROPVARIANT))(vtbl[6])
        Commit = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p)(vtbl[7])
        Release = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vtbl[2])
        keep = []

        def put(pid_, text):
            b = ctypes.create_unicode_buffer(text)
            keep.append(b)
            pv = PROPVARIANT(31, 0, 0, 0, ctypes.cast(b, ctypes.c_void_p), None)    # VT_LPWSTR
            SetValue(store, ctypes.byref(PROPERTYKEY(guid(fmt), pid_)), ctypes.byref(pv))

        if exe.is_file():
            put(2, f'"{exe}"')                 # чем запускать с закреплённого значка
            put(3, f"{exe},0")                 # значок
            put(4, "Transbik")                 # подпись
        put(5, APP_ID)                         # к какой программе относится окно
        Commit(store)
        Release(store)
    except Exception:
        traceback.print_exc()


DROP = {"msg": "", "n": 0}         # что случилось после перетаскивания папки в окно — для подсказки в окне


_DROP_LOCK = threading.Lock()


def _on_drop(e: dict) -> None:
    files = ((e or {}).get("dataTransfer") or {}).get("files") or []
    paths = [f.get("pywebviewFullPath") for f in files if f.get("pywebviewFullPath")]
    # картинка, брошенная на страницу мастерской, становится слоем — это делает окно. Окно сообщает об этом
    # своим запросом почти одновременно с этим событием, поэтому решаем чуть погодя, в отдельном потоке
    threading.Thread(target=_drop_decide, args=(paths,), daemon=True).start()


def _drop_decide(paths: list) -> None:
    t0 = time.time()
    while time.time() - t0 < 0.6:
        if t0 - 2 < DROP.get("ws", 0):
            return
        time.sleep(0.05)
    if not paths:
        DROP["msg"] = "Не понял, что перетащили. Перетащи папку с главой из Проводника."
        DROP["n"] += 1
        return
    with _DROP_LOCK:
        # после F5 обработчик подключается ещё раз — одно перетаскивание может прийти дважды
        if DROP.get("last") == paths[0] and time.time() - DROP.get("t", 0) < 2:
            return
        DROP["last"], DROP["t"] = paths[0], time.time()
        res = api("/api/open", {"path": paths[0]})
        DROP["msg"] = res.get("error", "") if isinstance(res, dict) else ""
        DROP["n"] = DROP.get("n", 0) + 1


def _window_geometry(webview) -> dict:
    """Размер и место окна с прошлого раза. Если такого экрана больше нет — окно по центру."""
    g = load_settings().get("window") or {}
    out = {"w": 1440, "h": 900, "x": None, "y": None, "max": False}
    try:
        w, h = int(g.get("w", 0)), int(g.get("h", 0))
        if w >= 1000 and h >= 640:
            out["w"], out["h"] = w, h
        out["max"] = bool(g.get("max"))
        if g.get("x") is not None and g.get("y") is not None:
            x, y = int(g["x"]), int(g["y"])
            # заголовок окна должен попадать на один из экранов, иначе окно не достать
            for sc in webview.screens:
                if sc.x - 50 <= x + 100 <= sc.x + sc.width and sc.y <= y + 10 <= sc.y + sc.height - 40:
                    out["x"], out["y"] = x, y
                    break
    except Exception:
        pass
    return out


def _track_geometry(win, geo: dict) -> None:
    """Запоминает обычный размер и место окна и было ли оно развёрнуто; пишет в settings.json при закрытии."""
    cur = dict(geo)

    # события приходят каждое в своём потоке: «развернулось» может прийти позже «размер поменялся»,
    # поэтому размер и место проверяем чуть погодя
    def resized(w, h):
        time.sleep(0.25)
        if not cur["max"] and not getattr(win, "_tb_min", False) and w >= 1000 and h >= 640:
            cur["w"], cur["h"] = int(w), int(h)

    def moved(x, y):
        time.sleep(0.25)
        if not cur["max"] and not getattr(win, "_tb_min", False) and x > -20000 and y > -20000:
            cur["x"], cur["y"] = int(x), int(y)

    def maximized(*_a):
        win._tb_min = False
        cur["max"] = True

    def minimized(*_a):
        win._tb_min = True

    def restored(*_a):
        win._tb_min = False
        cur["max"] = False

    def closing(*_a):
        try:
            s = load_settings()
            s["window"] = {k: cur[k] for k in ("w", "h", "x", "y", "max")}
            save_settings(s)
        except Exception:
            traceback.print_exc()

    win.events.resized += resized
    win.events.moved += moved
    win.events.maximized += maximized
    win.events.minimized += minimized
    win.events.restored += restored
    win.events.closing += closing


def native_window(url: str) -> bool:
    """Настоящее окно программы (без браузера). Возвращает True, когда окно было показано и его закрыли;
    False — если открыть его не получилось и нужно запасное окно через браузер."""
    if os.name != "nt" or os.environ.get("TRANSBIK_NO_WINDOW") or os.environ.get("TRANSBIK_BROWSER"):
        return False
    shown = {"ok": False}
    try:
        if not _has_webview2():
            print("В Windows не найден компонент WebView2 — открываю окно через браузер.", flush=True)
            return False
        libs = _unpack_libs()
        if libs is None:
            return False
        if str(libs) not in sys.path:
            sys.path.insert(0, str(libs))
        _stage("Открываю окно…")
        import webview
        geo = _window_geometry(webview)
        frameless = _win_frameless()
        NATIVE["frameless"] = frameless
        win = webview.create_window("Transbik", url, width=geo["w"], height=geo["h"], x=geo["x"], y=geo["y"],
                                    maximized=geo["max"], min_size=(1000, 640), frameless=frameless, easy_drag=False,
                                    background_color="#1b1c20", text_select=True)
        if frameless:
            win.events.before_show += _frameless_prepare

        def on_shown(*_a):
            shown["ok"] = True
            try:
                print(f"Замер: окно открылось через {_ms_since_process_start()} мс от запуска", flush=True)
                try:
                    from PIL import features as _pf, __version__ as _pv
                    print(f"Замер: вёрстка — Pillow {_pv}, raqm {bool(_pf.check('raqm'))}, FreeType {_pf.version('freetype2')}", flush=True)
                except Exception as _e:
                    print(f"Замер: вёрстка — не удалось узнать ({_e})", flush=True)
            except Exception:
                pass
            _console(False, hide=True)
            threading.Timer(0.5, _taskbar_identity).start()
            _style_titlebar()
            threading.Timer(0.6, _style_titlebar).start()     # на случай, если окно ещё дорисовывается
            if frameless and _win_hwnd():
                _frameless_styles(_win_hwnd())
            threading.Thread(target=_taskbar_progress_loop, daemon=True).start()
            _stage("")
            threading.Thread(target=_close_splash, daemon=True).start()

        win.events.shown += on_shown

        def ask_close(*_a):
            # Идёт работа или скачивание — сначала спросить (как Photoshop с несохранённым). Окно-вопрос рисует
            # страница; ответ «Закрыть» приходит в /api/win (op «quit»). Если страница не ответила и крестик
            # нажали ещё раз — закрываем без вопроса: зависшая страница не должна мешать выйти.
            if NATIVE.get("force_close"):
                return None
            why = _busy_text()
            if not why:
                return None
            now = time.time()
            if now - NATIVE.get("ask_t", 0) < 15 and not NATIVE.get("ask_seen"):
                return None
            NATIVE["ask_t"], NATIVE["ask_seen"] = now, False

            def show():
                try:
                    win.evaluate_js(f"window.closeAsk&&closeAsk({json.dumps(why, ensure_ascii=False)})")
                except Exception:
                    traceback.print_exc()
            threading.Thread(target=show, daemon=True).start()
            return False

        win.events.closing += ask_close
        _track_geometry(win, geo)

        def on_loaded(*_a):
            # перетаскивание папки с главой (или картинки из неё) в окно
            try:
                from webview.dom import DOMEventHandler
                win.dom.document.events.drop += DOMEventHandler(_on_drop, prevent_default=True, stop_propagation=True)
            except Exception:
                traceback.print_exc()

        win.events.loaded += on_loaded
        NATIVE["win"], NATIVE["webview"] = win, webview

        def titles():
            # в заголовке окна — имя открытой папки
            last = None
            while True:
                pr = STATE["project"]
                t = (pr.src.name + " — Transbik") if pr else "Transbik"
                if t != last:
                    last = t
                    try:
                        win.set_title(t)
                    except Exception:
                        pass
                time.sleep(1.0)

        ico = APP / "ui" / "transbik.ico"
        # временные файлы окна — в папке программы, а не в папках Windows (закрыл окно — они удаляются)
        webview.start(titles, icon=str(ico) if ico.is_file() else None, storage_path=str(DATA / "webview"))
    except Exception:
        NATIVE["win"] = None
        NATIVE["hwnd"] = 0
        _console(True)
        traceback.print_exc()
        print("Собственное окно не открылось — открываю через браузер. Пришли Claude текст выше.", flush=True)
        return False
    if not shown["ok"]:
        _console(True)
    return shown["ok"]


def _progress(pr: Project | None) -> dict:
    """Короткие сведения о главе для стартового экрана: страниц, переведено, готово."""
    if pr is None:
        return {}
    try:
        st = pr.stats()
        ready = sum(1 for p_ in pr.data.get("pages", []) if (pr.out / f"{pr.out_name(p_)}.png").is_file())
        return {"pages": len(pr.files()), "tr": st["translated"], "total": st["total"], "ready": ready}
    except Exception:
        return {}


def _flush_project() -> None:
    pr = STATE["project"]
    if pr:
        try:
            pr.flush()
        except Exception:
            traceback.print_exc()
        try:
            s = load_settings()
            recent.remember(s, str(pr.src), _progress(pr), touch=False)
            save_settings(s)
        except Exception:
            traceback.print_exc()


def _busy_text() -> str:
    """Что сейчас делается и оборвётся, если закрыть программу (пусто — можно закрывать без вопроса)."""
    if JOB.get("running"):
        t = (JOB.get("title") or "").strip()
        return f"Сейчас идёт работа{(': «' + t + '»') if t else ''}. Если закрыть программу, она остановится — запустишь потом заново."
    if DL.get("running"):
        t = (DL.get("title") or "").strip()
        return (f"Сейчас идёт скачивание{(': «' + t + '»') if t else ''}. Если закрыть программу, оно прервётся; "
                "уже скачанное не пропадёт — в следующий раз загрузка продолжится с того же места.")
    return ""


def _shutdown_and_exit() -> None:
    """Окно закрыли — завершаем работу. Сначала перестаём отвечать: если Transbik сразу открыть снова, новая копия
    не примет эту за зависшую и не закроет её силой, пока она дописывает последние правки в PNG и PSD."""
    srv = NATIVE.get("srv")
    if srv is not None:
        def stop():
            try:
                srv.shutdown()
                srv.server_close()
            except Exception:
                pass
        t = threading.Thread(target=stop, daemon=True)
        t.start()
        t.join(3.0)
    JOB["cancel"] = True
    DL["cancel"] = True
    comfy.stop_server()
    _flush_project()
    print("Transbik закрыт.", flush=True)
    os._exit(0)


def _watch_window(proc, opened: float) -> None:
    """Ждём, пока закроют окно программы, и завершаем работу вместе с ним."""
    try:
        proc.wait()
    except Exception:
        return
    if time.time() - opened < 8:
        # Процесс завершился сразу: браузер передал окно уже запущенной копии, следить не за чем.
        _console(True)
        print("Окно программы открыто. Чтобы выйти из Transbik, закрой и это чёрное окно.", flush=True)
        return
    print("Окно программы закрыто — Transbik завершает работу.", flush=True)
    _shutdown_and_exit()


def open_window(url: str) -> None:
    """Собственное окно программы: без вкладок и адресной строки. Если не получилось — обычный браузер."""
    if os.environ.get("TRANSBIK_NO_WINDOW"):
        return
    if os.name == "nt":
        exe = _find_browser()
        if exe:
            try:
                # Отдельная папка профиля: окно не смешивается с обычным браузером (его вкладками, расширениями),
                # помнит свой размер и место, а его закрытие можно заметить и завершить программу.
                prof = DATA / "window"
                prof.mkdir(parents=True, exist_ok=True)
                proc = subprocess.Popen([exe, f"--app={url}", f"--user-data-dir={prof}", "--window-size=1440,900",
                                         "--no-first-run", "--no-default-browser-check", "--disable-background-mode",
                                         "--disable-extensions", "--disable-sync",
                                         "--disable-features=Translate,msEdgeSidebarV2,msHubApps"])
                _console(False)
                threading.Thread(target=_watch_window, args=(proc, time.time()), daemon=True).start()
                return
            except Exception:
                traceback.print_exc()
        try:
            os.startfile(url)  # браузер по умолчанию
            return
        except Exception:
            pass
    import webbrowser
    webbrowser.open(url)


def _make_shortcut() -> None:
    """Ярлык «Transbik» в папке программы: запускает её без чёрного окна (через pythonw)."""
    if os.name != "nt":
        return
    lnk = ROOT / "Transbik.lnk"
    pyw = Path(sys.executable).with_name("pythonw.exe")
    exe = ROOT / "Transbik.exe"            # запускалка с заставкой: если она есть, ярлык ведёт на неё
    if not pyw.is_file() and not exe.is_file():
        return
    want = f"{exe if exe.is_file() else pyw}|{APP}"
    mark = ROOT / "libs" / ".shortcut"
    try:
        if lnk.is_file() and mark.is_file() and mark.read_text(encoding="utf-8") == want:
            return
    except Exception:
        pass
    q = lambda v: str(v).replace("'", "''")
    script = ("$s=(New-Object -ComObject WScript.Shell).CreateShortcut('" + q(lnk) + "');"
              + ("$s.TargetPath='" + q(exe) + "';$s.Arguments='';" if exe.is_file() else
                 "$s.TargetPath='" + q(pyw) + "';$s.Arguments='\"" + q(APP / "transbik.py") + "\"';") +
              "$s.WorkingDirectory='" + q(ROOT) + "';"
              "$s.IconLocation='" + q(exe if exe.is_file() else APP / "ui" / "transbik.ico") + "';"
              "$s.Description='Transbik — перевод комиксов';$s.Save()")
    try:
        import base64
        subprocess.run(["powershell", "-NoProfile", "-EncodedCommand",
                        base64.b64encode(script.encode("utf-16-le")).decode("ascii")], capture_output=True,
                       stdin=subprocess.DEVNULL, timeout=60, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if lnk.is_file():
            mark.parent.mkdir(exist_ok=True)
            mark.write_text(want, encoding="utf-8")
            print("Создан ярлык Transbik в папке программы: он запускает её без чёрного окна.", flush=True)
    except Exception:
        traceback.print_exc()


def _close_old_copies() -> None:
    """Если Transbik уже работает (например, остался висеть после окна в браузере), старую копию
    закрываем: иначе окно может говорить со старой копией и её старым кодом."""
    if os.name != "nt":
        return
    try:
        urllib.request.urlopen(f"http://127.0.0.1:{PORT}/api/state", timeout=1.5).read(10)
    except Exception:
        return
    me = os.getpid()
    script = ("Get-CimInstance Win32_Process -Filter \"Name like 'python%' or Name = 'TransbikApp.exe'\" | "
              "Where-Object { $_.CommandLine -like '*transbik.py*' -and $_.ProcessId -ne " + str(me) + " } | "
              "ForEach-Object { Stop-Process -Id $_.ProcessId -Force; $_.ProcessId }")
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-Command", script], capture_output=True, text=True,
                           stdin=subprocess.DEVNULL, timeout=30, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        ids = r.stdout.split()
        if ids:
            print("Закрыта старая копия Transbik, которая ещё работала: " + ", ".join(ids), flush=True)
            time.sleep(1.0)
    except Exception:
        traceback.print_exc()


def _disk_limit_once() -> None:
    """При запуске: если служебные файлы больше заданного предела — убрать лишнее (старые главы)."""
    try:
        lim = float(load_settings().get("disk_limit") or 0)
        if lim > 0:
            freed = disk.enforce_limit(ROOT, lim)
            if freed:
                print(f"Место на диске: убрано {freed / 2**30:.1f} ГБ служебных файлов (предел {lim:g} ГБ)", flush=True)
    except Exception as e:
        print(f"Место на диске: не получилось проверить ({e})", flush=True)


def _move_into_folder() -> None:
    """Всё нужное для работы — в папке программы. Прежние версии держали настройки, «Проекты» и журналы прямо
    в папке программы, а модели и библиотеки NVIDIA брали у Lumina и LasSubbik. Один раз переносим и копируем
    всё к себе; дальше программа их больше не трогает."""
    import shutil
    DATA.mkdir(parents=True, exist_ok=True)
    LOGS.mkdir(parents=True, exist_ok=True)

    def move(src: Path, dst: Path) -> None:
        if not src.exists():
            return
        try:
            if not dst.exists():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.move(str(src), str(dst))
            elif src.is_dir():                     # обе папки есть — переносим то, чего в новой ещё нет
                for ch in list(src.iterdir()):
                    move(ch, dst / ch.name)
                try:
                    src.rmdir()
                except OSError:
                    pass
        except OSError as e:
            print(f"Не получилось перенести {src} в {dst}: {e}", flush=True)

    first = not (DATA / ".moved").is_file()
    if first:
        _stage("Переношу настройки и главы в папку data…")
    move(ROOT / "settings.json", DATA / "settings.json")
    move(ROOT / "Проекты", DATA / "Проекты")
    move(ROOT / "qwen_api.json", DATA / "qwen_api.json")
    move(ROOT / "Отчёты", DATA / "Отчёты")
    move(ROOT / "window", DATA / "window")
    move(ROOT / "libs" / "recent", DATA / "recent")
    move(ROOT / "libs" / "watermark.png", DATA / "watermark.png")
    move(ROOT / "libs" / "spell_cache.json", DATA / "spell_cache.json")
    move(ROOT / "transbik.old.log", LOGS / "transbik.old.log")
    move(ROOT / "transbik.log", LOGS / "transbik.before.log")
    move(ROOT / "transbik-gpu.log", LOGS / "transbik-gpu.log")
    move(ROOT / "libs" / "comfyui.log", LOGS / "comfyui.log")
    (ROOT / "libs" / "comfy_paths.yaml").unlink(missing_ok=True)      # теперь он в data
    shutil.rmtree(ROOT / "libs" / "warm", ignore_errors=True)       # служебная картинка, сделается заново
    _set_cache_reset()
    # настройки, которые указывали на старые места
    s = load_settings()
    wm = s.get("wm") if isinstance(s.get("wm"), dict) else None
    if wm and str(wm.get("image", "")).replace("\\", "/").endswith("libs/watermark.png"):
        wm["image"] = str(DATA / "watermark.png")
        save_settings(s)
    if first:
        # модели поиска и распознавания текста, LaMa, SAM: раньше брались у Lumina и LasSubbik — копируем к себе
        srcs = []
        if os.environ.get("APPDATA"):
            srcs.append(Path(os.environ["APPDATA"]) / "lumina" / "models")
        srcs.append(ROOT.parent / "LasSubbik" / "models")
        rels = list(models.FILES) + [r for e in models.EXTRA.values() for r in e["files"]]
        for rel in rels:
            dst = ROOT / "models" / rel
            if dst.is_file() and dst.stat().st_size > 1000:
                continue
            for d in srcs:
                f = d / rel
                if f.is_file() and f.stat().st_size > 1000:
                    _stage(f"Копирую модели в папку программы: {rel}…")
                    try:
                        dst.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copy2(f, str(dst) + ".part")
                        os.replace(str(dst) + ".part", dst)
                    except OSError as e:
                        print(f"Не получилось скопировать модель {f}: {e}", flush=True)
                    break
        cuda.adopt_shared(lambda t: _stage(t))
        (DATA / ".moved").write_text(time.strftime("%Y-%m-%d %H:%M:%S"), encoding="utf-8")


def _set_cache_reset() -> None:
    _SET_CACHE["key"] = None


def main() -> None:
    _start_log()
    if os.name == "nt":
        try:       # панель задач показывает окно как Transbik, а не как Python
            import ctypes
            ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID(APP_ID)
        except Exception:
            pass
    import platform
    print(f"{time.strftime('%d.%m.%Y %H:%M:%S')} Transbik запущен. Python {platform.python_version()}: {sys.executable}", flush=True)
    _stage("Проверяю, не открыт ли Transbik уже…")
    _close_old_copies()
    _move_into_folder()
    _stage("Запускаю программу…")
    if os.name == "nt":
        # в Windows иначе вторая копия молча садится на тот же порт, и окно говорит со старой копией
        ThreadingHTTPServer.allow_reuse_address = False
    port = PORT
    srv = None
    for p in range(PORT, PORT + 10):
        try:
            srv = ThreadingHTTPServer(("127.0.0.1", p), Handler)
            port = p
            break
        except OSError:
            continue
    if srv is None:
        print("Не получилось запустить Transbik: все порты заняты.")
        return
    # при запуске — стартовый экран с недавними главами; прошлая глава в нём первая
    s = load_settings()
    watermark.configure(s.get("wm"))
    _stage("Готовлю проверку ошибок…")
    spell.init(ROOT)
    cuda.init(ROOT)
    threading.Thread(target=_prewarm_loop, daemon=True).start()
    threading.Thread(target=_disk_limit_once, daemon=True).start()
    threading.Thread(target=notify.register, args=(str(APP / "ui" / "transbik.ico"),), daemon=True).start()
    if s.get("last") and os.path.isdir(s["last"]) and not s.get("recent"):
        recent.remember(s, s["last"])           # список появился в этой версии — переносим прошлую главу
        save_settings(s)
    url = f"http://127.0.0.1:{port}/"
    print("Transbik работает. Если окно не открылось само, открой в браузере адрес:", url)
    print("Программа закроется сама, когда закроешь её окно.", flush=True)
    NATIVE["srv"] = srv
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    threading.Thread(target=_make_shortcut, daemon=True).start()
    _stage("Открываю окно…")
    if native_window(url):
        print("Окно программы закрыто — Transbik завершает работу.", flush=True)
        _shutdown_and_exit()
    _stage("")
    open_window(url)          # запасной путь: окно через Edge или Chrome, в крайнем случае вкладка браузера
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    try:
        main()
    except Exception:
        traceback.print_exc()
        if os.name == "nt" and sys.executable.lower().endswith("pythonw.exe"):
            # запуск с ярлыка, чёрного окна нет — об ошибке сообщаем обычным окошком
            try:
                import ctypes
                ctypes.windll.user32.MessageBoxW(0, "Transbik не запустился.\nПодробности — в файле data\\logs\\transbik.log в папке программы.\nЗапусти Transbik.bat, чтобы увидеть ошибку, и пришли её Claude.", "Transbik", 0x10)
            except Exception:
                pass
        raise
