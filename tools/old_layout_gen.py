"""Эталонные случаи раскладки из старого typeset.py: нарисованные пузыри и рамки (тексты — мои, нейтральные).
Пишет cases.json и masks.bin (на маску: высота, ширина по 4 байта, затем биты строками)."""
import json, os, struct, sys, random
import numpy as np, cv2
from PIL import ImageFont
_tt = ImageFont.truetype
ImageFont.truetype = lambda font=None, size=10, index=0, encoding="", layout_engine=None: _tt(font, size, index, encoding, ImageFont.Layout.BASIC)
from core import typeset as T
OUT = sys.argv[1]; FONT_DIR = sys.argv[2]; FONTS = sys.argv[3].split(","); N = int(sys.argv[4]); OWN = len(sys.argv) > 5
rnd = random.Random(20261216)
TEXTS = ["ПРИВЕТ!", "ЧТО?", "Я НЕ ЗНАЮ, ЧТО ТЕБЕ СКАЗАТЬ.", "ЭТО БЫЛО НЕВЕРОЯТНО! ДАВАЙ ПОВТОРИМ КАК-НИБУДЬ ЕЩЁ РАЗ.",
         "Л-ЛАДНО... ТУК-ТУК, КТО ТАМ?", "ДОСТОПРИМЕЧАТЕЛЬНОСТИ ЗДЕСЬ ПРОСТО ВОСХИТИТЕЛЬНЫЕ", "НУ И ЛАДНО", "А Я ВОТ ДУМАЮ, ЧТО МЫ ЗРЯ СЮДА ПРИШЛИ",
         "ВА-А-АУ! ЭТО МОРЕ!", "ОНО ТАКОЕ СИНЕЕ!", "КАКАЯ КРАСОТА", "И ЧТО МЫ БУДЕМ ДЕЛАТЬ ДАЛЬШЕ, ЕСЛИ НИКТО НЕ ПРИДЁТ ДО САМОГО ВЕЧЕРА?",
         "Hello there, General!", "ПЕРЕУСЕРДСТВОВАЛИ", "НЕТ", "О", "ТЫ ЭТО ВИДЕЛ? ВОТ ЭТО ДА! НИКОГДА БЫ НЕ ПОДУМАЛ, ЧТО ТАКОЕ ВОЗМОЖНО.",
         "ХА-ХА-ХА", "Подожди минутку, я сейчас вернусь и всё объясню", "ЭЙ! ТЫ КУДА?", "~ЛЯ-ЛЯ-ЛЯ~", "1234 5678 90"]
masks = []; cases = []
def add_mask(m):
    masks.append(m.astype(bool)); return len(masks) - 1
def bubble_mask(kind, W, H):
    m = np.zeros((H, W), np.uint8)
    cx, cy = W // 2 + rnd.randint(-W // 10, W // 10), H // 2 + rnd.randint(-H // 10, H // 10)
    rx, ry = rnd.randint(W // 6, W // 2 - 6), rnd.randint(H // 6, H // 2 - 6)
    if kind == "ellipse": cv2.ellipse(m, (cx, cy), (rx, ry), rnd.randint(-15, 15), 0, 360, 1, -1)
    elif kind == "rect": cv2.rectangle(m, (cx - rx, cy - ry), (cx + rx, cy + ry), 1, -1)
    elif kind == "tail":
        cv2.ellipse(m, (cx, cy), (rx, ry), 0, 0, 360, 1, -1)
        pts = np.array([[cx - rx // 4, cy + ry - 4], [cx + rx // 6, cy + ry - 4], [cx + rnd.randint(-rx, rx), min(H - 2, cy + ry + H // 5)]], np.int32)
        cv2.fillPoly(m, [pts], 1)
    elif kind == "double":
        cv2.ellipse(m, (cx - rx // 2, cy - ry // 3), (rx * 2 // 3, ry * 2 // 3), 0, 0, 360, 1, -1)
        cv2.ellipse(m, (cx + rx // 2, cy + ry // 3), (rx * 2 // 3, ry * 2 // 3), 0, 0, 360, 1, -1)
    else:  # неровный
        pts = []
        for k in range(14):
            a = 2 * np.pi * k / 14; r = rnd.uniform(0.6, 1.0)
            pts.append([int(cx + rx * r * np.cos(a)), int(cy + ry * r * np.sin(a))])
        cv2.fillPoly(m, [np.array(pts, np.int32)], 1)
    return m, cx, cy, rx, ry
def enc_out(out):
    if out is None: return None
    o = {k: v for k, v in out.items() if k != "font"}
    o["size"] = out["font"].size
    if o.get("center") is not None: o["center"] = [float(o["center"][0]), float(o["center"][1])]
    return json.loads(json.dumps(o, default=float))
dts = []
for i in range(N):
    fname = rnd.choice(FONTS); path = os.path.join(FONT_DIR, fname)
    text = rnd.choice(TEXTS)
    if rnd.random() < 0.5: text = text + " " + rnd.choice(TEXTS)
    cap = rnd.choice([9.0, 12.5, 16.0, 21.3, 28.0, 40.0])
    spacing = rnd.choice([1.1, 1.2, 1.25, 1.33, 1.5, 1.7])
    stroke = rnd.choice([0.0, 0.0, 2.0, 3.8]); manual = rnd.random() < 0.3
    mode = rnd.choice(["shape", "shape", "shape", "box", "fixed"])
    if mode == "shape":
        W, H = rnd.randint(120, 420), rnd.randint(90, 360)
        kind = rnd.choice(["ellipse", "rect", "tail", "double", "rough", "ellipse"])
        m, cx, cy, rx, ry = bubble_mask(kind, W, H)
        bubble = rnd.random() < 0.75
        align = rnd.choice(["center", "center", "center", "left", "right"])
        gw, gh = rnd.uniform(0.5, 1.3) * rx, rnd.uniform(0.3, 1.0) * ry
        geom = {"angle": 0.0, "cx": cx + rnd.uniform(-rx / 3, rx / 3), "cy": cy + rnd.uniform(-ry / 3, ry / 3), "w": gw, "h": gh,
                "cap": cap, "spacing": spacing, "align": align, "n_lines": rnd.randint(1, 4), "vertical": False}
        shared = rnd.random() < 0.15
        centers = None
        if bubble and align == "center" and rnd.random() < 0.15:
            centers = [[cx - rx / 3.0, cy - ry / 4.0], [cx + rx / 3.0, cy + ry / 4.0]]
        out = T._layout_shape_real(text, path, geom, m, bubble, shared, stroke, manual, centers)
        cases.append({"kind": "shape", "font": fname, "text": text, "geom": geom, "mask": add_mask(m), "bubble": bubble, "shared": shared,
                      "stroke": stroke, "manual": manual, "centers": centers, "out": enc_out(out)})
        if len(dts) < 40:
            pad = np.zeros((H + 2, W + 2), np.uint8); pad[1:-1, 1:-1] = m
            dt = cv2.distanceTransform(pad, cv2.DIST_L2, 5)[1:-1, 1:-1]
            fy, fx = np.unravel_index(int(dt.argmax()), dt.shape)
            dts.append({"mask": len(masks) - 1, "max": float(dt.max()), "fy": int(fy), "fx": int(fx), "sum": float(dt.astype(np.float64).sum()),
                        "probe": [[int(y), int(x), float(dt[y, x])] for y, x in [(H // 2, W // 2), (H // 3, W // 3), (2 * H // 3, W // 2)]]})
    else:
        vertical = rnd.random() < 0.12
        gw, gh = rnd.uniform(40, 420), rnd.uniform(18, 260)
        geom = {"angle": 0.0, "cx": gw / 2 + 20, "cy": gh / 2 + 20, "w": gw, "h": gh, "cap": cap, "spacing": spacing, "align": "center",
                "n_lines": rnd.randint(1, 4), "vertical": vertical}
        if rnd.random() < 0.6:
            geom["max_w"] = gw * rnd.uniform(1.0, 1.8); geom["max_h"] = gh * rnd.uniform(1.0, 1.8)
        if mode == "box":
            scale = rnd.choice([1.0, 1.0, 0.8, 1.3])
            out = T._layout_real(text, path, geom, scale, stroke, manual)
            cases.append({"kind": "box", "font": fname, "text": text, "geom": geom, "scale": scale, "stroke": stroke, "manual": manual, "out": enc_out(out)})
        else:
            words = text.split(); k = rnd.randint(1, max(1, min(4, len(words))))
            step = max(1, len(words) // k)
            lines = [" ".join(words[j:j + step]) for j in range(0, len(words), step)]
            free = None; lay = {"center": None}
            if rnd.random() < 0.5:
                W, H = rnd.randint(140, 420), rnd.randint(100, 360)
                m, cx, cy, rx, ry = bubble_mask(rnd.choice(["ellipse", "rect", "rough"]), W, H)
                free = m; lay = {"center": [float(cx + rnd.uniform(-5, 5)), float(cy + rnd.uniform(-5, 5))]}
                geom["cx"], geom["cy"] = float(cx), float(cy)
            out = T.layout_fixed(lines, path, geom, {"center": tuple(lay["center"]) if lay["center"] else None}, free, stroke, manual)
            cases.append({"kind": "fixed", "font": fname, "lines": lines, "geom": geom, "center": lay["center"], "mask": add_mask(free) if free is not None else None,
                          "stroke": stroke, "manual": manual, "out": enc_out(out)})
# отдельные кирпичики
bricks = {"hyphen": {w: T.hyphen_points(w) for w in ["достопримечательности", "переусердствовали", "привет", "объяснить", "майка", "подъезд", "район", "я", "восхитительные", "Hello", "собака", "вернусь", "сестра", "чувство"]},
          "pieces": {t: [list(p) for p in T.make_pieces(t, True)] for t in TEXTS[:8]},
          "pieces_plain": {t: [list(p) for p in T._pieces(t)] for t in TEXTS[:10]}}
for c in cases:
    if OWN: c["own"] = True
os.makedirs(OUT, exist_ok=True)
json.dump({"cases": cases, "dt": dts, "bricks": bricks}, open(os.path.join(OUT, "cases.json"), "w", encoding="utf-8"), ensure_ascii=False)
with open(os.path.join(OUT, "masks.bin"), "wb") as f:
    f.write(struct.pack("<I", len(masks)))
    for m in masks:
        f.write(struct.pack("<II", m.shape[0], m.shape[1])); f.write(np.packbits(m, axis=1).tobytes())
from collections import Counter
print(len(cases), Counter(c["kind"] for c in cases), "без результата:", sum(1 for c in cases if c["out"] is None),
      "с переносами:", sum(1 for c in cases if c["out"] and c["out"].get("hyph")), "масок:", len(masks), os.path.getsize(os.path.join(OUT, "masks.bin")) // 1024, "КБ")
