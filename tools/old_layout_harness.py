"""Прогон старой вёрстки на главе test2: записывает входы и выходы раскладки (эталон для Transbik 2).
Страницы обрабатываются программой, на экран не выводятся."""
import sys, json, os, threading, copy
from pathlib import Path
import numpy as np
from PIL import ImageFont
ENGINE = sys.argv[1] if len(sys.argv) > 1 else "basic"
_tt = ImageFont.truetype
def truetype(font=None, size=10, index=0, encoding="", layout_engine=None):
    return _tt(font, size, index, encoding, ImageFont.Layout.BASIC if ENGINE == "basic" else ImageFont.Layout.RAQM)
ImageFont.truetype = truetype
from core import project as P, typeset as T
FONTS = "/home/claude/fonts/"
cases = []
masks = []
def rec(kind, fn):
    def wrap(*a, **k):
        out = fn(*a, **k)
        a = list(a)
        def enc(v):
            if isinstance(v, np.ndarray):
                masks.append(v.astype(bool)); return {"mask": len(masks) - 1, "shape": list(v.shape)}
            if isinstance(v, dict):
                return {kk: (vv if not isinstance(vv, (np.floating, np.integer)) else float(vv)) for kk, vv in v.items() if kk != "font"}
            if isinstance(v, (np.floating, np.integer)): return float(v)
            if isinstance(v, tuple): return [enc(x) for x in v]
            if isinstance(v, list): return [enc(x) for x in v]
            return v
        o = None
        if out is not None:
            o = {k2: enc(v2) for k2, v2 in out.items() if k2 != "font"}
            o["size"] = out["font"].size
        args = [enc(x) for x in a]
        if kind == "fixed":
            args[3] = {"center": enc(a[3].get("center"))}
        args[1] = os.path.basename(a[1])
        cases.append({"kind": kind, "args": args, "out": o})
        return out
    return wrap
T._layout_shape_real = rec("shape", T._layout_shape_real)
T._layout_real = rec("box", T._layout_real)
T.layout_fixed = rec("fixed", T.layout_fixed)

pr = object.__new__(P.Project)
pr.root = Path("proj"); pr.src = Path("src"); pr.dir = Path("proj/root"); pr.key = "t"
pr._lock = threading.RLock(); pr._live = None; pr._timer = None
pr._undo, pr._redo, pr._ulast = [], [], None
pr.file = pr.dir / "project.json"
pr.data = json.loads(pr.file.read_text(encoding="utf-8"))
stored = copy.deepcopy(pr.data)
pr.data["fonts"] = {"dialog": FONTS + "TwilyComic.ttf", "sfx": FONTS + "TwilySFX.ttf"}
have = set(os.listdir("src"))
same = diff = 0; diffs = []
for i, page in enumerate(pr.data["pages"]):
    if page["file"] not in have: continue
    orig = P.load_rgb(Path("src") / page["file"]); cleaned = P.load_rgb(pr.dir / "clean" / page["file"])
    n0 = len(cases)
    try:
        pr.typeset_page(i, orig, cleaned, write=False)
    except Exception as e:
        import traceback; print("страница", i, "ошибка:", repr(e)); traceback.print_exc(limit=3); break
    for it, old in zip(page["items"], stored["pages"][i]["items"]):
        a, b = (it.get("info") or {}).get("size"), (old.get("info") or {}).get("size")
        if a is None or b is None: continue
        if a == b: same += 1
        else: diff += 1; diffs.append((i, it["n"], b, a))
    print("страница", i, "раскладок:", len(cases) - n0)
print(ENGINE, ": размер шрифта как в проекте Дмитрия:", same, "иначе:", diff, diffs[:12])
if ENGINE == "basic":
    import struct
    out_cases = []
    for c in cases:
        a = c["args"]; o = c["out"]
        if o and o.get("center") is not None: o["center"] = [float(o["center"][0]), float(o["center"][1])]
        if c["kind"] == "shape":
            out_cases.append({"kind": "shape", "font": a[1], "text": a[0], "geom": a[2], "mask": a[3]["mask"], "bubble": bool(a[4]), "shared": bool(a[5]),
                              "stroke": float(a[6]), "manual": bool(a[7]), "centers": a[8], "out": o})
        elif c["kind"] == "box":
            out_cases.append({"kind": "box", "font": a[1], "text": a[0], "geom": a[2], "scale": float(a[3]), "stroke": float(a[4]), "manual": bool(a[5]), "out": o})
        else:
            out_cases.append({"kind": "fixed", "font": a[1], "lines": a[0], "geom": a[2], "center": a[3]["center"], "mask": a[4]["mask"] if isinstance(a[4], dict) else None,
                              "stroke": float(a[5]), "manual": bool(a[6]), "out": o})
    os.makedirs("golden_real", exist_ok=True)
    json.dump({"cases": out_cases, "dt": [], "bricks": {}}, open("golden_real/cases.json", "w", encoding="utf-8"), ensure_ascii=False)
    with open("golden_real/masks.bin", "wb") as f:
        f.write(struct.pack("<I", len(masks)))
        for m in masks:
            f.write(struct.pack("<II", m.shape[0], m.shape[1])); f.write(np.packbits(m, axis=1).tobytes())
    np.savez_compressed("golden_masks.npz", **{"m%d" % k: np.packbits(m, axis=None) for k, m in enumerate(masks)})
    json.dump(cases, open("golden_cases.json", "w", encoding="utf-8"), ensure_ascii=False)
    print("записано случаев:", len(cases), "масок:", len(masks))
