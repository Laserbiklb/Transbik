"""Тестовые главы и папка программы для проверок — те же главы, что нарисованы в макете."""
import json, os, shutil, sys, time
from PIL import Image, ImageDraw, ImageFont

root = sys.argv[1] if len(sys.argv) > 1 else "/tmp/tbtest"
chapters = os.path.join(root, "Комиксы")
home = os.path.join(root, "home")

# Английский текст «Главы 12 · Дождь» — те же фразы и места рамок, что даёт Chapter::devTranslateDemo
# (вид: d — реплика в пузыре, s — звук поверх рисунка, k — не трогать)
RAIN = {1: [("d", "WAIT UP!"), ("d", "WE'RE GOING TO BE LATE AGAIN."), ("s", "SPLASH"), ("d", "LOOK AT THE SKY.")],
        2: [("d", "SO WHAT?"), ("d", "IT'S GOING TO POUR."), ("d", "CLOSED"), ("k", "©2026 STUDIO")],
        3: [("d", "HEY! WHERE ARE YOU GOING?!"), ("d", "IT'S ABOUT TO RAIN..."), ("s", "BOOM!"), ("d", "I KNOW. I'LL BE QUICK.")],
        4: [("d", "FINE, GO."), ("d", "BUT TAKE THE UMBRELLA, YOU IDIOT!"), ("s", "SLAM"), ("d", "...THANKS.")],
        5: [("d", "WHERE IS HE?"), ("d", "HE SAID FIVE MINUTES."), ("s", "DRIP"), ("d", "TYPICAL.")],
        6: [("d", "THE BUS IS LEAVING!"), ("s", "VROOM"), ("d", "NO, NO, NO!")],
        7: [("d", "GREAT. JUST GREAT."), ("d", "NEED A RIDE?"), ("d", "YOU AGAIN?"), ("s", "HONK")],
        8: [("d", "GET IN BEFORE YOU DROWN."), ("d", "FINE."), ("s", "THUD")],
        9: [("d", "YOU'RE SOAKED."), ("d", "I NOTICED."), ("d", "HERE, TAKE THIS."), ("s", "RUSTLE")],
        10: [("d", "WHERE TO?"), ("d", "HOME. PLEASE."), ("s", "SWISH")],
        11: [("d", "YOU'RE ALL WET."), ("d", "I TOLD YOU SO."), ("s", "PITTER-PATTER"), ("d", "GIVE ME A TOWEL."), ("d", "THANKS..."), ("d", "WHAT WOULD I DO WITHOUT YOU?")],
        12: [("d", "GET WET, PROBABLY."), ("d", "VERY FUNNY."), ("s", "YAWN"), ("d", "GOOD NIGHT."), ("d", "SEE YOU TOMORROW!")]}
AT = [(0.11, 0.07, 0.36, 0.085), (0.59, 0.2, 0.32, 0.07), (0.08, 0.53, 0.35, 0.12), (0.54, 0.52, 0.34, 0.085)]
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
if os.name == "nt":
    FONT = r"C:\Windows\Fonts\arialbd.ttf"      # проверки на ПК: DejaVu в Windows нет

def lines_for(text, font, width, d):
    words, out, cur = text.split(), [], ""
    for wd in words:
        t = (cur + " " + wd).strip()
        if cur and d.textlength(t, font=font) > width:
            out.append(cur); cur = wd
        else:
            cur = t
    return out + [cur]

def page(path, n, w=1280, h=1820, rain=False):
    im = Image.new("RGB", (w, h), (250, 248, 242)); d = ImageDraw.Draw(im)
    d.rectangle([60, 60, w - 60, 760], outline=(20, 20, 20), width=10)
    d.rectangle([60, 800, 620, h - 60], outline=(20, 20, 20), width=10)
    d.rectangle([660, 800, w - 60, h - 60], outline=(20, 20, 20), width=10)
    d.rectangle([70, 500, w - 70, 750], fill=(200, 214, 228)); d.ellipse([900, 140, 1060, 300], fill=(240, 205, 110))
    d.polygon([(300, 750), (520, 320), (760, 750)], fill=(104, 124, 148))
    if not rain:
        d.ellipse([130, 120, 620, 330], fill=(255, 255, 255), outline=(20, 20, 20), width=8)
        d.text((340, 215), f"PAGE {n}", fill=(20, 20, 20)); im.save(path); return
    for k, (kind, text) in enumerate(RAIN.get(n, [])):
        fx, fy, fw, fh = AT[k % 4]
        x, y, bw, bh = int(fx * w), int(fy * h), int(fw * w), int(fh * h)
        if k >= 4:                      # пятая и шестая фразы — под четвёртой, ниже на ту же высоту
            y += (k - 3) * int(0.16 * h)
        if kind == "s":                 # звук — крупные красные буквы с тёмной обводкой поверх рисунка
            f = ImageFont.truetype(FONT, 64)
            d.text((x + bw // 2, y + bh // 2), text, font=f, fill=(214, 58, 48), anchor="mm", stroke_width=4, stroke_fill=(30, 20, 20))
            continue
        if kind == "k":                 # надпись — мелко, без пузыря
            d.text((x + bw // 2, y + bh // 2), text, font=ImageFont.truetype(FONT, 22), fill=(60, 60, 60), anchor="mm")
            continue
        mx, my = int(bw * 0.12), int(bh * 0.5)
        d.ellipse([x - mx, y - my, x + bw + mx, y + bh + my], fill=(255, 255, 255), outline=(20, 20, 20), width=7)
        size = 34
        while True:
            f = ImageFont.truetype(FONT, size)
            ls = lines_for(text, f, bw * 0.92, d)
            if len(ls) * size * 1.2 <= bh or size <= 16:
                break
            size -= 2
        top = y + bh / 2 - len(ls) * size * 1.2 / 2
        for i, line in enumerate(ls):
            d.text((x + bw / 2, top + (i + 0.5) * size * 1.2), line, font=f, fill=(20, 20, 20), anchor="mm")
    im.save(path)

now = time.time() * 1000; H = 3600e3; D = 24 * H
rows = [("Глава 12 · Дождь", 12, now - 1 * H, dict(found=True, phrases=48, translated=48, textPages=12, insertedPages=9)),
        ("Глава 11 · Зонт", 14, now - D, dict(found=True, phrases=50, translated=50, textPages=14, insertedPages=14)),
        ("Глава 10 · Остановка", 9, now - 13 * D, dict(found=True, phrases=40, translated=12)),
        ("Chapter 4", 22, now - 15 * D, dict(found=True, phrases=64)),
        ("Глава 9 · Крыша", 11, now - 18 * D, dict()),
        ("Манга · том 2, гл. 3", 12, now - 21 * D, dict())]
recent = []
for i, (name, n, opened, extra) in enumerate(rows):
    folder = os.path.join(chapters, name)
    missing = name == "Глава 9 · Крыша"
    if not missing:
        os.makedirs(folder, exist_ok=True)
        for k in range(1, n + 1):
            p = os.path.join(folder, f"{k}.png")
            if not os.path.exists(p) or name == "Глава 12 · Дождь": page(p, k, rain=name == "Глава 12 · Дождь")
    first = os.path.join(folder, "1.png")
    e = dict(id=f"test-{i}", path=folder, name=name, firstPage=first, pages=n, opened=opened,
             firstPageMtime=int(os.path.getmtime(first) * 1000) if not missing else 0,
             phrases=0, translated=0, textPages=0, insertedPages=0, found=False)
    e.update(extra); recent.append(e)
for extra in ["Глава 13", "Видео", "Том 2/Глава 1"]:
    os.makedirs(os.path.join(chapters, extra), exist_ok=True)
for k in range(1, 19):
    p = os.path.join(chapters, "Глава 13", f"{k}.png")
    if not os.path.exists(p): page(p, k)
for h, items in (("home", recent), ("home-empty", [])):
    os.makedirs(os.path.join(root, h, "data"), exist_ok=True)
    # проекты глав — с чистого листа: фразы и перевод прошлой проверки не мешают следующей
    shutil.rmtree(os.path.join(root, h, "data", "Проекты"), ignore_errors=True)
    # проверенные тексты — тоже заново (иначе снимок зависел бы от прошлых проверок)
    for f in ("spell.json",):
        try: os.remove(os.path.join(root, h, "data", "cache", f))
        except FileNotFoundError: pass
    json.dump(items, open(os.path.join(root, h, "data", "recent.json"), "w", encoding="utf-8"), ensure_ascii=False)
    json.dump({"picker/folder": chapters}, open(os.path.join(root, h, "data", "settings.json"), "w", encoding="utf-8"), ensure_ascii=False)
print(root)
