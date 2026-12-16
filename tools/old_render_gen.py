"""Эталон готового слоя фразы (render() старого Transbik, без ручных правок и эффектов)."""
import json, os, struct, sys, random, hashlib
import numpy as np, cv2
from PIL import ImageFont
_tt = ImageFont.truetype
ImageFont.truetype = lambda font=None, size=10, index=0, encoding="", layout_engine=None: _tt(font, size, index, encoding, ImageFont.Layout.BASIC)
from core import typeset as T
OUT, FONT_DIR, FONTS, N = sys.argv[1], sys.argv[2], sys.argv[3].split(","), int(sys.argv[4])
OWN = len(sys.argv) > 5
rnd = random.Random(99)
TEXTS = ["ПРИВЕТ!", "ЧТО?", "Я НЕ ЗНАЮ, ЧТО ТЕБЕ СКАЗАТЬ.", "ЭТО БЫЛО **НЕВЕРОЯТНО**! ДАВАЙ ПОВТОРИМ КАК-НИБУДЬ ЕЩЁ РАЗ.", "Л-ЛАДНО... ТУК-ТУК, КТО ТАМ?",
         "НУ И **ЛАДНО**", "А Я ВОТ ДУМАЮ, ЧТО МЫ ЗРЯ СЮДА ПРИШЛИ", "ВА-А-АУ! ЭТО МОРЕ!", "ОНО ТАКОЕ СИНЕЕ!", "КАКАЯ\nКРАСОТА", "Ах~", "ММ-М~~",
         "ТЫ ЭТО ВИДЕЛ? ВОТ ЭТО ДА!", "ХА-ХА-ХА", "Подожди минутку,\nя сейчас вернусь", "ЭЙ! **ТЫ** КУДА?", "Ёж и ёлка", "НЕТ"]
masks, cases = [], []
png_dir = OUT + ".png"
os.makedirs(OUT, exist_ok=True)
if not OWN: os.makedirs(png_dir, exist_ok=True)
for i in range(N):
    fn = rnd.choice(FONTS); path = os.path.join(FONT_DIR, fn)
    raw = rnd.choice(TEXTS); upper = rnd.random() < 0.7
    text, _missing = T.prepare_text(T.mark_styles(raw)[0], path, upper)
    cap = rnd.choice([9.0, 12.5, 16.0, 21.3, 28.0, 40.0]); spacing = rnd.choice([1.1, 1.2, 1.25, 1.33, 1.5])
    angle = rnd.choice([0.0, 0.0, 0.0, 0.4, 2.5, -3.0, -5.5, 8.0, -14.0, 31.5, 90.0, -90.0, 180.0])
    st = {"fill": rnd.choice(["#000000", "#2f0002", "#ffffff", "#ff3300"])}
    if rnd.random() < 0.5:
        st.update(stroke=rnd.choice(["#ffffff", "#000000", "#ffcc00"]), stroke_w=rnd.choice([1.0, 2.0, 3.8, 6.0]), stroke_manual=rnd.random() < 0.3)
    bold_all = rnd.random() < 0.1
    free = None; bubble = False; shared = False; mask_id = None
    if rnd.random() < 0.5:
        W, H = rnd.randint(140, 420), rnd.randint(100, 360)
        m = np.zeros((H, W), np.uint8); cx, cy = W // 2, H // 2; rx, ry = rnd.randint(W // 5, W // 2 - 6), rnd.randint(H // 5, H // 2 - 6)
        if rnd.random() < 0.6: cv2.ellipse(m, (cx, cy), (rx, ry), 0, 0, 360, 1, -1)
        else: cv2.rectangle(m, (cx - rx, cy - ry), (cx + rx, cy + ry), 1, -1)
        free = m; bubble = rnd.random() < 0.8; shared = rnd.random() < 0.1
        geom = {"angle": angle, "cx": cx + rnd.uniform(-rx / 4, rx / 4), "cy": cy + rnd.uniform(-ry / 4, ry / 4), "w": rnd.uniform(0.5, 1.2) * rx, "h": rnd.uniform(0.3, 0.9) * ry,
                "cap": cap, "spacing": spacing, "align": rnd.choice(["center", "center", "left", "right"]), "n_lines": rnd.randint(1, 3), "vertical": False, "flat_marks": rnd.random() < 0.3}
        masks.append(m.astype(bool)); mask_id = len(masks) - 1
    else:
        gw, gh = rnd.uniform(50, 400), rnd.uniform(20, 240)
        geom = {"angle": angle, "cx": gw / 2 + 30, "cy": gh / 2 + 30, "w": gw, "h": gh, "cap": cap, "spacing": spacing, "align": rnd.choice(["center", "center", "left", "right"]),
                "n_lines": rnd.randint(1, 3), "vertical": rnd.random() < 0.08, "flat_marks": rnd.random() < 0.3}
        if rnd.random() < 0.5: geom["max_w"] = gw * 1.5; geom["max_h"] = gh * 1.5
    origin = (rnd.randint(0, 900), rnd.randint(0, 1500))
    layer, left, top, info = T.render(text, path, dict(geom), st, origin, free, bubble, None, shared, None, bold_all)
    cases.append({"font": fn, "own": OWN, "text": text, "geom": geom, "style": st, "origin": list(origin), "mask": mask_id, "bubble": bubble, "shared": shared,
                  "bold_all": bold_all, "left": left, "top": top, "w": layer.width, "h": layer.height, "size": info["size"], "rows": info["rows"],
                  "stroke_w": info["stroke_w"], "sha1": hashlib.sha1(layer.tobytes()).hexdigest()})
    if not OWN: layer.save(os.path.join(png_dir, "%d.png" % i))
json.dump(cases, open(os.path.join(OUT, "cases.json"), "w", encoding="utf-8"), ensure_ascii=False)
with open(os.path.join(OUT, "masks.bin"), "wb") as f:
    f.write(struct.pack("<I", len(masks)))
    for m in masks:
        f.write(struct.pack("<II", m.shape[0], m.shape[1])); f.write(np.packbits(m, axis=1).tobytes())
print(len(cases), "масок", len(masks), "с наклоном", sum(1 for c in cases if abs(c["geom"]["angle"]) >= 0.5))
