"""Эталон кусков для Qwen и общих листов для автотеста qwenPlanLikeOld: clean.qwen_res, qwen_crops, pack_sheets
старого Transbik на случайных рамках и размерах (зерно 7) и Image.resize(…, LANCZOS) из Pillow.
Запуск: PYTHONPATH=old/app python3 tools/old_qwen_gen.py (нужны OpenCV и Pillow).
Выход: tests/golden/qwenplan.json и tests/golden/qwenplan_src.png"""
import hashlib, json, random
from pathlib import Path
import numpy as np
from PIL import Image
from core import clean

root = Path(__file__).resolve().parent.parent
rnd = random.Random(7)
out = {"res": [], "crops": [], "sheets": [], "lanczos": []}
for _ in range(200):
    w, h, full = rnd.randint(10, 3000), rnd.randint(10, 3000), rnd.choice([1280, 1536])
    out["res"].append([w, h, full, clean.qwen_res(w, h, full)])
for _ in range(300):
    W, H, full = rnd.randint(600, 2600), rnd.randint(800, 4000), rnd.choice([1280, 1536])
    boxes = []
    for _ in range(rnd.randint(1, 7)):
        bw, bh = rnd.randint(20, 500), rnd.randint(15, 300)
        boxes.append({"x": rnd.randint(0, W - bw), "y": rnd.randint(0, H - bh), "w": bw, "h": bh})
    c = clean.qwen_crops(boxes, W, H, full)
    out["crops"].append({"W": W, "H": H, "full": full, "boxes": [[b["x"], b["y"], b["w"], b["h"]] for b in boxes],
                         "out": None if c is None else [list(map(int, r)) for r in c]})
for _ in range(200):
    full = rnd.choice([1280, 1536])
    sizes = []
    for _ in range(rnd.randint(1, 12)):
        w, h = rnd.randint(150, 1400), rnd.randint(150, 1400)
        sizes.append([w, h, clean.qwen_res(w, h, full)])
    sh = clean.pack_sheets([tuple(s) for s in sizes], full)
    out["sheets"].append({"full": full, "sizes": sizes,
                          "out": [{"W": s["W"], "H": s["H"], "r": s["r"], "items": [list(map(int, it)) for it in s["items"]]} for s in sh]})
# Lanczos: картинка с переходом цвета, полосками и шумом
rng = np.random.default_rng(3)
y, x = np.mgrid[0:173, 0:241]
img = np.stack([(x * 255 // 240), (y * 255 // 172), ((x * 3 + y * 2) % 50 < 25) * 200 + 20], -1)
img = np.clip(img + rng.integers(-20, 21, img.shape), 0, 255).astype(np.uint8)
Image.fromarray(img).save(root / "tests/golden/qwenplan_src.png")
for w, h in [(512, 368), (120, 86), (241, 400), (60, 173), (777, 555), (100, 100), (241, 173)]:
    r = np.asarray(Image.fromarray(img).resize((w, h), Image.LANCZOS))
    out["lanczos"].append([w, h, hashlib.sha256(np.ascontiguousarray(r).tobytes()).hexdigest()])
json.dump(out, open(root / "tests/golden/qwenplan.json", "w"), separators=(",", ":"))
print("кусков:", sum(1 for c in out["crops"] if c["out"]), "целиком:", sum(1 for c in out["crops"] if not c["out"]),
      "листов:", sum(len(s["out"]) for s in out["sheets"]))
