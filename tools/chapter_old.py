"""Глава test2 в старом Transbik: готовые страницы, время и входы каждой фразы (для сверки с Transbik 2).
Страницы обрабатываются программой и пишутся в файлы, на экран не выводятся."""
import sys, json, os, threading, copy, time, struct, shutil
from pathlib import Path
import numpy as np
from PIL import Image, ImageFont
_tt = ImageFont.truetype
ImageFont.truetype = lambda font=None, size=10, index=0, encoding="", layout_engine=None: _tt(font, size, index, encoding, ImageFont.Layout.BASIC)
from core import project as P, typeset as T
OUT = Path(sys.argv[1]); FONTS = "/home/claude/fonts/"
shutil.rmtree(OUT, ignore_errors=True)
for d in ("old", "clean"): (OUT / d).mkdir(parents=True)
calls, masks = [], []
cur = {"page": -1}
_render = T.render
def render(text, path, geom, st, origin, free=None, bubble=False, adj=None, shared=False, centers=None, bold_all=False):
    t0 = time.perf_counter()
    layer, left, top, info = _render(text, path, geom, st, origin, free, bubble, adj, shared, centers, bold_all)
    dt = time.perf_counter() - t0
    a = np.asarray(layer)[:, :, 3] > 0
    box = None
    if a.any():
        ys, xs = np.nonzero(a); box = [int(left + xs.min()), int(top + ys.min()), int(xs.max() - xs.min() + 1), int(ys.max() - ys.min() + 1)]
    m = None; morigin = [int(origin[0]), int(origin[1])]; found = False
    if free is not None:
        masks.append(np.asarray(free).astype(bool)); m = len(masks) - 1
    elif bubble:
        fr, o = bubble_free(geom, origin)
        if fr is not None:
            masks.append(np.asarray(fr).astype(bool)); m = len(masks) - 1; morigin = [int(o[0]), int(o[1])]; found = True
    g = {k: (float(v) if isinstance(v, (np.floating, np.integer, float, int)) and not isinstance(v, bool) else v) for k, v in geom.items()
         if isinstance(v, (str, bool, int, float, np.floating, np.integer)) or v is None}
    calls.append({"page": cur["page"], "text": text, "font": os.path.basename(path), "geom": g,
                  "fill": st.get("fill"), "stroke": st.get("stroke"), "strokeW": float(st.get("stroke_w") or 0), "strokeManual": bool(st.get("stroke_manual")), "size0": max(4.0, float(geom["cap"])) / T.cap_ratio(path),
                  "grad": bool(st.get("grad")), "gradStops": list((st.get("grad") or {}).get("stops") or []) if isinstance(st.get("grad"), dict) else [], "gradDir": str((st.get("grad") or {}).get("dir") or "v") if isinstance(st.get("grad"), dict) else "v", "fx": bool(st.get("fx")), "origin": [int(origin[0]), int(origin[1])],
                  "mask": m, "maskOrigin": morigin, "maskFound": found, "kind": cur["it"].get("kind"), "n": cur["it"].get("n"), "bubble": bool(bubble), "shared": bool(shared), "boldAll": bool(bold_all), "adj": bool(adj),
                  "old": {"box": box, "size": int(info["size"]), "rows": info.get("rows") or [], "ms": dt * 1000}})
    return layer, left, top, info
T.render = render
import core.project as PM
from core import clean as C
PM.typeset.render = render
_ti = P.Project._typeset_item
def typeset_item(self, page, it, orig, cleaned, taken, pre=None, tkey=""):
    cur["it"], cur["cleaned"] = it, cleaned
    return _ti(self, page, it, orig, cleaned, taken, pre, tkey)
P.Project._typeset_item = typeset_item
def bubble_free(geom, origin):
    """Форма пузыря для фразы, у которой старая программа её не искала (пузырь чистил Qwen): тем же способом,
    что старая программа ищет её у пузырей с ровным фоном. Нужна только новой раскладке; старую не меняет."""
    it, cleaned = cur["it"], cur["cleaned"]
    H, W = cleaned.shape[:2]
    b = dict(zip(("x", "y", "w", "h"), it["bbox"]))
    pad = int(max(8, 0.12 * min(b["w"], b["h"]), 0.7 * max(b["w"], b["h"])))
    x0, y0, x1, y1 = C.bubble_window(cleaned, b, pad)
    g = dict(geom, cx=geom["cx"] + origin[0] - x0, cy=geom["cy"] + origin[1] - y0)
    fr = C.free_map(cleaned[y0:y1, x0:x1], g)
    return (fr, (x0, y0)) if fr is not None else (None, None)

pr = object.__new__(P.Project)
pr.root = Path("proj"); pr.src = Path("src"); pr.dir = Path("proj/root"); pr.key = "t"
pr._lock = threading.RLock(); pr._live = None; pr._timer = None
pr._undo, pr._redo, pr._ulast = [], [], None
pr.file = pr.dir / "project.json"
pr.data = json.loads(Path("/mnt/user-data/uploads/Transbik/data/Проекты/test2_926633/project.json").read_text(encoding="utf-8"))
pr.data["fonts"] = {"dialog": FONTS + "TwilyComic.ttf", "sfx": FONTS + "TwilySFX.ttf"}
have = set(os.listdir("src"))
pages = []
for i, page in enumerate(pr.data["pages"]):
    if page["file"] not in have: continue
    orig = P.load_rgb(Path("src") / page["file"]); cleaned = P.load_rgb(pr.dir / "clean" / page["file"])
    n = len(pages)
    cur["page"] = n
    t0 = time.perf_counter()
    pr.typeset_page(i, orig, cleaned, write=False)
    t1 = time.perf_counter()
    live = pr._live
    bg = live["bg"] if live.get("bg") is not None else cleaned
    canvas = Image.fromarray(np.asarray(bg)).convert("RGBA")
    for lay in live["layers"]:
        if lay is None: continue
        canvas.alpha_composite(Image.fromarray(lay["image"], "RGBA"), (int(lay["left"]), int(lay["top"])))
    t2 = time.perf_counter()
    canvas.convert("RGB").save(OUT / "old" / f"{n:02d}.png")
    Image.fromarray(np.asarray(bg)).save(OUT / "clean" / f"{n:02d}.png")
    pages.append({"file": page["file"], "w": int(orig.shape[1]), "h": int(orig.shape[0]), "typesetMs": (t1 - t0) * 1000, "composeMs": (t2 - t1) * 1000,
                  "phrases": sum(1 for c in calls if c["page"] == n)})
    print("страница", n, "фраз", pages[-1]["phrases"], "%.0f мс" % ((t1 - t0) * 1000), flush=True)
json.dump({"pages": pages, "calls": calls}, open(OUT / "chapter.json", "w", encoding="utf-8"), ensure_ascii=False)
with open(OUT / "masks.bin", "wb") as f:
    f.write(struct.pack("<I", len(masks)))
    for m in masks:
        f.write(struct.pack("<II", m.shape[0], m.shape[1])); f.write(np.packbits(m, axis=1).tobytes())
print("страниц", len(pages), "фраз", len(calls), "масок", len(masks), "всего %.1f с" % (sum(p["typesetMs"] for p in pages) / 1000))
