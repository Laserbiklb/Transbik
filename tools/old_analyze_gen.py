"""Эталон разбора фраз для автотеста analyzeLikeOldTransbik: старый Transbik (Project._typeset_item до вёрстки,
Project._mark_bold_auto, old/app/core/analyze.py, clean.py) на страницах Pepper&Carrot.

Чистая страница собирается так же, как её соберёт автотест: простые пузыри — заливкой (clean.fast_fill, совпадает
с Transbik 2 точка в точку), текст поверх рисунка — из версии страницы без текста (она на 34 точки ниже). Фразы
в пузырях, которые заливкой не стёрлись, пропускаются: у Pepper&Carrot пузыри нарисованы вместе с текстом,
и в версии без текста пузыря нет.

По каждой фразе записывается то, что разбор передаёт вёрстке: кусок (x0, y0), geom, стиль (цвета, обводка,
переход цвета), свободное место пузыря, общий пузырь и центры, предупреждение; и что получила вёрстка
(geom и стиль после поправок, жирная ли фраза).

Запуск: PYTHONPATH=old/app python3 tools/old_analyze_gen.py ПАПКА_СТРАНИЦ  (нужен OpenCV). Выход: tests/golden/analyze.json"""
import base64, copy, hashlib, json, os, sys
import numpy as np
from PIL import Image
from core import clean, typeset
from core import project as P

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = sys.argv[1]
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
SHIFT = 34          # версия без текста ниже на 34 точки
phr = json.load(open(os.path.join(root, "tests/golden/pc_phrases.json"), encoding="utf-8"))["pages"]


def bits(m) -> str:
    return base64.b64encode(np.packbits(np.asarray(m).astype(np.uint8), axis=None).tobytes()).decode()


def plain(v):
    if isinstance(v, (np.floating, np.integer)):
        return v.item()
    if isinstance(v, dict):
        return {k: plain(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [plain(x) for x in v]
    if isinstance(v, np.ndarray):
        return plain(v.tolist())
    return v


def clean_page(orig, gfx, items):
    """Чистая страница: заливка простых пузырей, текст поверх рисунка — из версии без текста."""
    H, W = orig.shape[:2]
    out = orig.copy()
    for it in items:
        b = dict(zip(("x", "y", "w", "h"), it["bbox"]))
        b["cls"] = it["cls"]
        b["others"] = [dict(zip(("x", "y", "w", "h"), o["bbox"])) for o in items if o is not it]
        b["trust"] = False
        it.pop("ebox", None)
        it.pop("cleaned", None)
        if it["simple"]:
            keep = out.copy()
            ok = bool(clean.fast_fill(orig, out, b))
            if ok and clean.fast_missed(orig, out, b):
                out[:] = keep
                ok = False
            if ok:
                it["cleaned"] = "fast"
                if b.get("ebox") and b["ebox"] != it["bbox"]:
                    it["ebox"] = b["ebox"]
                continue
        if it["cls"] == "text_free":
            pad = int(max(8, 0.45 * max(b["w"], b["h"])))
            x0, y0, x1, y1 = clean.expand(b, pad, W, H)
            out[y0:y1, x0:x1] = gfx[y0 + SHIFT:y1 + SHIFT, x0:x1]
            it["cleaned"] = "qwen"
    return out


calls = {}


def fake_render(text, path, geom, st, origin, free=None, bubble=False, adj=None, shared=False, centers=None, bold_all=False):
    calls["last"] = {"text": text, "geom": plain({k: v for k, v in geom.items()}), "st": plain(st), "origin": plain(origin),
                     "bubble": bool(bubble), "shared": bool(shared), "boldAll": bool(bold_all)}
    from PIL import Image as I
    return I.new("RGBA", (1, 1)), int(origin[0]), int(origin[1]), {"size": 10, "shrink": 1.0, "stroke_w": 0, "rows": []}


typeset.render = fake_render
pr = object.__new__(P.Project)
pr.data = {"fonts": {"dialog": FONT, "sfx": FONT}, "opts": {"fast": True}, "pages": []}

out_pages = {}
for name, src_items in sorted(phr.items()):
    orig = np.asarray(Image.open(os.path.join(src, "en", name)).convert("RGB"))
    gfx = np.asarray(Image.open(os.path.join(src, "gfx", name)).convert("RGB"))
    items = copy.deepcopy(src_items)
    for it in items:
        it["ru"] = it["en"]          # для n_chars: длина перевода как у оригинала
    cleaned = clean_page(orig, gfx, items)
    page = {"items": items, "file": name, "sig": name}
    H, W = orig.shape[:2]
    pr._mark_bold_auto(page, orig, cleaned)
    taken = np.zeros((H, W), bool)
    res = []
    for it in pr._active(page):
        r = {"n": it["n"], "cleaned": it.get("cleaned"), "ebox": it.get("ebox"), "boldAuto": bool(it.get("bold_auto"))}
        if it.get("cleaned") is None:
            r["skipped"] = True          # пузырь, который заливкой не стёрся, — его здесь не проверить
            res.append(r)
            continue
        pre = {}
        calls.pop("last", None)
        pr._typeset_item(page, it, orig, cleaned, taken, pre, "")
        x0, y0, geom, st, free, shared, centers = pre[it["n"]]["v"]
        r.update(x0=int(x0), y0=int(y0), geom=plain(geom), st=plain(st), shared=bool(shared), centers=plain(centers),
                 warn=pre[it["n"]]["warn"], render=calls.get("last"))
        if free is not None:
            r["free"] = {"w": int(free.shape[1]), "h": int(free.shape[0]), "bits": bits(free)}
        # «уже занято» другими фразами — вёрстка отмечает место перевода; здесь перевод не рисуется,
        # поэтому отмечаем рамку оригинала (так же сделает автотест)
        P.Project._taken_mark(taken, it["bbox"])
        res.append(r)
    out_pages[name] = {"clean": hashlib.sha256(np.ascontiguousarray(cleaned).tobytes()).hexdigest(), "items": res}
    print(name, len(res), "фраз", sum(1 for r in res if not r.get("skipped")), "разобрано", flush=True)

json.dump({"opencv": __import__("cv2").__version__, "font": os.path.basename(FONT), "shift": SHIFT, "pages": out_pages},
          open(os.path.join(root, "tests/golden/analyze.json"), "w", encoding="utf-8"), separators=(",", ":"))
