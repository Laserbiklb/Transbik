"""Эталон рисования строки текста (ImageDraw.text старого Transbik): отпечаток готовой картинки RGBA."""
import json, os, sys, hashlib, random
from PIL import Image, ImageDraw, ImageFont
OUT, FONT_DIR, FONTS, N = sys.argv[1], sys.argv[2], sys.argv[3].split(","), int(sys.argv[4])
OWN = len(sys.argv) > 5
rnd = random.Random(7)
TEXTS = ["ПРИВЕТ!", "Съешь ещё булок", "AVATAR To.", "ВА-А-АУ! ЭТО МОРЕ!", "Я", "Л-ЛАДНО...", "Что? Где? Когда?", "Ёж, ёлка и №5", "W", "ОНО ТАКОЕ СИНЕЕ!"]
cases = []
os.makedirs(os.path.dirname(OUT), exist_ok=True)
png_dir = OUT + ".png"
if not OWN: os.makedirs(png_dir, exist_ok=True)
for i in range(N):
    fn = rnd.choice(FONTS); size = rnd.choice([7, 12, 15, 19, 24, 30, 41, 67])
    font = ImageFont.truetype(os.path.join(FONT_DIR, fn), size, layout_engine=ImageFont.Layout.BASIC)
    text = rnd.choice(TEXTS); anchor = rnd.choice(["ls", "ms", "rs"])
    W, H = 640, 160
    x = rnd.choice([40.0, 320.0, 600.0, 123.25, 320.5, 77.75]); y = rnd.choice([100.0, 90.5, 110.25, 99.75])
    if anchor == "ms": x = rnd.choice([320.0, 300.5, 333.25])
    if anchor == "rs": x = rnd.choice([600.0, 580.5, 612.75])
    if anchor == "ls": x = rnd.choice([40.0, 20.5, 33.25])
    stroke = rnd.choice([0, 0, 1, 2, 3, 5, 8])
    fill = rnd.choice(["#000000", "#ffffff", "#2f0002", "#ff3300", "#3366cc"])
    stroke_fill = rnd.choice(["#ffffff", "#000000", "#ffcc00"])
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0)); d = ImageDraw.Draw(layer)
    # как в render(): сначала проход обводки (буквы вместе с обводкой одним цветом), потом заливка
    if stroke:
        d.text((x, y), text, font=font, fill=stroke_fill, anchor=anchor, stroke_width=stroke, stroke_fill=stroke_fill)
    d.text((x, y), text, font=font, fill=fill, anchor=anchor)
    cases.append({"font": fn, "own": OWN, "size": size, "text": text, "anchor": anchor, "x": x, "y": y, "stroke": stroke, "fill": fill, "stroke_fill": stroke_fill,
                  "w": W, "h": H, "sha1": hashlib.sha1(layer.tobytes()).hexdigest(), "ink": int(sum(layer.getchannel("A").tobytes()))})
    if not OWN: layer.save(os.path.join(png_dir, "%d.png" % i))
json.dump(cases, open(OUT, "w", encoding="utf-8"), ensure_ascii=False)
print(len(cases))
