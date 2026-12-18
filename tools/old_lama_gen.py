"""Эталон чистки умной заливкой LaMa для автотеста lamaLikeOldTransbik: старый Transbik (Project._plan_clean,
Project._lama_page, lama.fill, clean.paste_regions) на страницах Pepper&Carrot.

По каждой странице: какие фразы стёрты заливкой (простые пузыри), маска для LaMa (что стирать), выход LaMa
(только в рамке маски — PNG в tests/golden/lama/), итог вклейки (изменённые точки — <имя>_clean.png и их маска;
контрольная сумма чистой страницы) и рамки стёртого.
Так автотест сверяет по отдельности: маску — точка в точку, заливку — с допуском (сеть в другой сборке ONNX Runtime
считает чуть иначе), вклейку — точка в точку, на выходе LaMa старого Transbik.

Запуск: TRANSBIK_MODELS=папка_с_lama/lama_fp32.onnx PYTHONPATH=old/app python3 tools/old_lama_gen.py ПАПКА_СТРАНИЦ
(нужны OpenCV и onnxruntime). Выход: tests/golden/lama.json и tests/golden/lama/*.png"""
import base64, copy, hashlib, json, os, sys, tempfile, threading
from pathlib import Path
import numpy as np
from PIL import Image
from core import clean, lama
from core import project as P

root = Path(__file__).resolve().parent.parent
src = Path(sys.argv[1])
out_dir = root / "tests/golden/lama"
out_dir.mkdir(parents=True, exist_ok=True)
phr = json.load(open(root / "tests/golden/pc_phrases.json", encoding="utf-8"))["pages"]


def bits(m) -> str:
    return base64.b64encode(np.packbits(np.asarray(m).astype(np.uint8), axis=None).tobytes()).decode()


captured = {}
_fill = lama.fill


def spy(rootp, img, hole):
    captured["hole"] = hole.copy()
    res = _fill(rootp, img, hole)
    captured["out"] = res.copy()
    return res


lama.fill = spy
tmp = Path(tempfile.mkdtemp())
pr = object.__new__(P.Project)
pr.root = tmp
pr.dir = tmp / "proj"
pr.dir.mkdir()
pr._lock = threading.RLock()
pr.data = {"opts": {"fast": True}, "pages": []}

pages = {}
for name, src_items in sorted(phr.items()):
    orig = np.asarray(Image.open(src / "en" / name).convert("RGB"))
    items = copy.deepcopy(src_items)
    for it in items:
        it["ru"] = it["en"]
    page = {"items": items, "file": name, "sig": name}
    act = pr._active(page)
    out, hard = pr._plan_clean(page, orig, act, True)
    rec = {"fast": [it["n"] for it in act if it.get("cleaned") == "fast"],
           "ebox": {str(it["n"]): it["ebox"] for it in act if it.get("ebox")}}
    if hard:
        captured.clear()
        lamaout = pr._lama_page(page, orig, [b for _, b in hard], {"cleaner": "lama", "force": True})
        hole = captured["hole"]
        ys, xs = np.nonzero(hole)
        x0, y0, x1, y1 = int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1
        # вне маски выход LaMa — оригинал (заливка пишет только в маску): храним только точки маски
        part = lamaout[y0:y1, x0:x1].copy()
        part[~hole[y0:y1, x0:x1]] = 0
        Image.fromarray(part).save(out_dir / (Path(name).stem + ".png"), optimize=True)
        others = [dict(zip(("x", "y", "w", "h"), o["bbox"])) for o in page["items"]
                  if all(o is not h for h, _ in hard) and not o.get("copy")]
        pre = out.copy()
        eboxes = clean.paste_regions(orig, lamaout, [b for _, b in hard], out, others)
        # итог вклейки: точки, которые она поменяла (остальное — как после заливки простых пузырей)
        ch = (out != pre).any(axis=-1)
        if ch.any():
            cy, cx = np.nonzero(ch)
            p0, q0, p1, q1 = int(cx.min()), int(cy.min()), int(cx.max()) + 1, int(cy.max()) + 1
            part = out[q0:q1, p0:p1].copy()
            part[~ch[q0:q1, p0:p1]] = 0
            Image.fromarray(part).save(out_dir / (Path(name).stem + "_clean.png"), optimize=True)
            rec.update(pasteRect=[p0, q0, p1 - p0, q1 - q0], paste=bits(ch[q0:q1, p0:p1]))
        rec.update(hard=[it["n"] for it, _ in hard], grow=[bool(b.get("grow")) for _, b in hard],
                   holeRect=[x0, y0, x1 - x0, y1 - y0], hole=bits(hole[y0:y1, x0:x1]),
                   lamaSha=hashlib.sha256(np.ascontiguousarray(lamaout).tobytes()).hexdigest(),
                   eboxes=[[int(v) for v in e] for e in eboxes])
    rec["clean"] = hashlib.sha256(np.ascontiguousarray(out).tobytes()).hexdigest()
    pages[name] = rec
    print(name, "простых", len(rec["fast"]), "LaMa", len(rec.get("hard", [])), flush=True)

json.dump({"pages": pages}, open(root / "tests/golden/lama.json", "w", encoding="utf-8"), separators=(",", ":"))
