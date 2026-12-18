"""Эталон чистки простых пузырей для автотеста cleanLikeOldTransbik: старый Transbik (old/app/core/clean.py,
Project._plan_clean) на страницах Pepper&Carrot (tools/get_peppercarrot.py) с рамками фраз из
tests/golden/pc_phrases.json. По каждой фразе: простой ли пузырь (_plan), получилась ли заливка, отменена ли она
(fast_missed), рамка стёртого текста, цвет фона и маска закрашенных точек (в рамке «куска» заливки).

Запуск: PYTHONPATH=old/app python3 tools/old_clean_gen.py ПАПКА_СТРАНИЦ   (нужен OpenCV — tools/cloud_setup.sh)
Выход: tests/golden/clean.json"""
import base64, json, os, sys
import numpy as np
from PIL import Image
from core import clean

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = sys.argv[1]
phr = json.load(open(os.path.join(root, "tests/golden/pc_phrases.json"), encoding="utf-8"))["pages"]


def bits(m: np.ndarray) -> str:
    return base64.b64encode(np.packbits(m.astype(np.uint8), axis=None).tobytes()).decode()


out_pages = {}
for name, items in sorted(phr.items()):
    orig = np.asarray(Image.open(os.path.join(src, "en", name)).convert("RGB"))
    H, W = orig.shape[:2]
    out = orig.copy()
    res = []
    for it in items:
        if it["kind"] == "skip":
            continue
        b = dict(zip(("x", "y", "w", "h"), it["bbox"]))
        b["cls"] = it["cls"]
        b["others"] = [dict(zip(("x", "y", "w", "h"), o["bbox"])) for o in items if o is not it]
        plan = clean._plan(orig, dict(b))
        r = {"n": it["n"], "plan": plan is not None}
        if plan is not None:
            bg, core, x0, y0, dist, keep_art, enclosed = plan
            r.update(bg=[float(v) for v in bg], rect=[int(x0), int(y0), int(core.shape[1]), int(core.shape[0])],
                     core=bits(core > 0))
        if it["simple"]:
            keep = out.copy()
            ok = bool(clean.fast_fill(orig, out, b))
            changed = np.any(out != keep, axis=2)
            missed = bool(ok and clean.fast_missed(orig, out, b))
            r.update(fill=ok, missed=missed, ebox=b.get("ebox"))
            if ok:
                ys, xs = np.nonzero(changed)
                if len(xs):
                    x0, y0, x1, y1 = int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1
                    r.update(fillRect=[x0, y0, x1 - x0, y1 - y0], fillMask=bits(changed[y0:y1, x0:x1]),
                             fillColor=[int(v) for v in out[ys[0], xs[0]]])
            if missed:
                out[:] = keep
        res.append(r)
    out_pages[name] = res
    print(name, len(res), "фраз", sum(1 for r in res if r.get("fill")), "залито", sum(1 for r in res if r.get("missed")), "отменено", flush=True)

json.dump({"opencv": __import__("cv2").__version__, "pages": out_pages},
          open(os.path.join(root, "tests/golden/clean.json"), "w", encoding="utf-8"), separators=(",", ":"))
