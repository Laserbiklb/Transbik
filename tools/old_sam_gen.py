"""Эталон «По объекту» для автотеста samLikeOldTransbik: старый Transbik (core/sam.py, segment) на страницах
Pepper&Carrot — рамки вокруг фраз (рамка фразы с запасом 6 точек, по две на страницу: надпись поверх рисунка
и в пузыре, если есть). По каждой рамке — где маска (рамка внутри страницы) и сама маска битами.
Запуск: TRANSBIK_MODELS=папка_моделей PYTHONPATH=old/app python3 tools/old_sam_gen.py ПАПКА_СТРАНИЦ
(в папке моделей — sam2/onnx/…; нужны OpenCV и onnxruntime). Выход: tests/golden/sam.json"""
import base64, json, sys
from pathlib import Path
import numpy as np
from PIL import Image
from core import sam

root = Path(__file__).resolve().parent.parent
src = Path(sys.argv[1])
phr = json.load(open(root / "tests/golden/pc_phrases.json", encoding="utf-8"))["pages"]
cases = []
for name, items in sorted(phr.items()):
    img = np.asarray(Image.open(src / "en" / name).convert("RGB"))
    picked = []
    for cls in ("text_free", "text_bubble"):
        for it in items:
            if it["cls"] == cls:
                picked.append(it)
                break
    for it in picked:
        x, y, w, h = it["bbox"]
        box = [x - 6, y - 6, w + 12, h + 12]
        m = sam.segment(root, img, box)
        rec = {"page": name, "n": it["n"], "box": box}
        if m is not None:
            ys, xs = np.nonzero(m)
            x0, y0, x1, y1 = int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1
            rec.update(rect=[x0, y0, x1 - x0, y1 - y0],
                       bits=base64.b64encode(np.packbits(m[y0:y1, x0:x1].astype(np.uint8), axis=None).tobytes()).decode())
        cases.append(rec)
        print(name, it["n"], "точек" if m is not None else "", int(m.sum()) if m is not None else "нет объекта", flush=True)
json.dump({"cases": cases}, open(root / "tests/golden/sam.json", "w", encoding="utf-8"), separators=(",", ":"))
