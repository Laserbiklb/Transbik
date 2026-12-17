"""Сверка с макетом по картинкам: compare.py экран_макета снимок_программы.png итог.png
Экран макета — картинка docs/mockup/png/<Экран>.png или исходник <Экран>.dc.html (нужен support.js рядом).
Слева макет, справа программа, в одном размере 1440×900."""
import os, sys
from PIL import Image, ImageDraw

mock, shot, out = sys.argv[1:4]
tmp = out + ".mock.png"
if mock.lower().endswith(".png"):
    import shutil; shutil.copy(mock, tmp)
else:
    from playwright.sync_api import sync_playwright  # только для исходника .dc.html
    with sync_playwright() as p:
        b = p.chromium.launch(); pg = b.new_page(viewport={"width": 1440, "height": 900})
        pg.goto("file://" + os.path.abspath(mock)); pg.wait_for_timeout(400); pg.screenshot(path=tmp); b.close()
a = Image.open(tmp).convert("RGB"); c = Image.open(shot).convert("RGB")
W = Image.new("RGB", (a.width + c.width + 12, max(a.height, c.height) + 26), (90, 90, 90))
d = ImageDraw.Draw(W); d.text((8, 6), "MAKET", fill=(255, 255, 255)); d.text((a.width + 20, 6), "PROGRAMMA", fill=(255, 255, 255))
W.paste(a, (0, 26)); W.paste(c, (a.width + 12, 26)); W.save(out); os.remove(tmp)
