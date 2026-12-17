"""Тестовые главы и папка программы для проверок — те же главы, что нарисованы в макете."""
import json, os, shutil, sys, time
from PIL import Image, ImageDraw

root = sys.argv[1] if len(sys.argv) > 1 else "/tmp/tbtest"
chapters = os.path.join(root, "Комиксы")
home = os.path.join(root, "home")

def page(path, n, w=1280, h=1820):
    im = Image.new("RGB", (w, h), (250, 248, 242)); d = ImageDraw.Draw(im)
    d.rectangle([60, 60, w - 60, 760], outline=(20, 20, 20), width=10)
    d.rectangle([60, 800, 620, h - 60], outline=(20, 20, 20), width=10)
    d.rectangle([660, 800, w - 60, h - 60], outline=(20, 20, 20), width=10)
    d.rectangle([70, 500, w - 70, 750], fill=(200, 214, 228)); d.ellipse([900, 140, 1060, 300], fill=(240, 205, 110))
    d.polygon([(300, 750), (520, 320), (760, 750)], fill=(104, 124, 148))
    d.ellipse([130, 120, 620, 330], fill=(255, 255, 255), outline=(20, 20, 20), width=8)
    d.text((340, 215), f"PAGE {n}", fill=(20, 20, 20)); im.save(path)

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
            if not os.path.exists(p): page(p, k)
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
