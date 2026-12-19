"""Замер скорости старого Transbik на главе: поиск текста, «Старт» с умной заливкой LaMa (чистка, вставка, запись
PNG и PSD в «Готово») — для сравнения с Transbik 2 на тех же страницах (действие --dev-action speed=ПАПКА).
Перевод у каждой фразы — «Перевод фразы N» (у обеих программ одинаковый).

Запуск: TRANSBIK_MODELS=/opt/models PYTHONPATH=old/app python3 tools/old_start_speed.py ПАПКА_СТРАНИЦ
(нужны OpenCV и onnxruntime; страницы копируются во временную папку, оригинал не трогается)."""
import json, os, shutil, sys, tempfile, time
from pathlib import Path

os.environ["TRANSBIK_CPU"] = "1"
from core import models, project as P

src = Path(sys.argv[1])
work = Path(tempfile.mkdtemp(prefix="oldspeed_"))
chapter = work / src.name
shutil.copytree(src, chapter)
root = work / "root"
root.mkdir()
models.load(root)
pr = P.Project(root, str(chapter))
font = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
pr.data["fonts"] = {"dialog": font, "sfx": font}
pr.data.setdefault("opts", {})["lama"] = True
never = lambda: False
t0 = time.perf_counter()
pr.detect_all(lambda *a: None, never)
t1 = time.perf_counter()
ns = [it["n"] for p in pr.data["pages"] for it in p["items"] if it["kind"] != "skip"]
pr.import_text("\n".join(f"{n}. Перевод фразы {n}" for n in ns))
pages = list(range(len(pr.data["pages"])))
t2 = time.perf_counter()
r = pr.run(pages, lambda *a: None, never, {"cleaner": "lama", "force": True, "exported": None, "comfy": {}, "comfy_url": "", "comfy_dir": ""})
t3 = time.perf_counter()
out = {"pages": len(pages), "phrases": len(ns), "findS": round(t1 - t0, 2), "startS": round(t3 - t2, 2),
       "files": sorted(os.listdir(pr.out)) if pr.out.is_dir() else [], "errors": (r or {}).get("errors")}
print(json.dumps(out, ensure_ascii=False))
shutil.rmtree(work, ignore_errors=True)
