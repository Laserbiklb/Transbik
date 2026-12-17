# Поиск текста старым Transbik (тот же код, ONNX Runtime на процессоре) — эталон для Transbik 2
import sys, os, json, time
from pathlib import Path
os.environ["TRANSBIK_CPU"] = "1"
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from core import models, clean
from core.project import load_rgb
src = Path(sys.argv[1]); out = Path(sys.argv[2]); root = Path(sys.argv[3])
models.load(root)
res = []
for f in sorted(os.listdir(src)):
    img = load_rgb(src / f); H, W = img.shape[:2]
    t0 = time.perf_counter()
    raw = models.detect(img)
    t1 = time.perf_counter()
    boxes = models.reading_order([dict(b) for b in raw], W, H)
    items = []
    for b in boxes:
        x0, y0, x1, y1 = clean.expand(b, 2, W, H)
        rec = models.recognize(img[y0:y1, x0:x1])
        text = rec["text"]
        entry = {"bbox": [b["x"], b["y"], b["w"], b["h"]], "cls": b["cls"], "score": b["score"], "text": text,
                 "lines": rec["lines"], "orient": rec["orient"], "recScore": rec["score"]}
        if not text or not any(c.isalnum() for c in text):
            entry["dropped"] = True
        else:
            simple = clean.is_simple(img, b)
            words = text.split()
            entry["simple"] = bool(simple)
            entry["kind"] = "sfx" if ((rec["orient"] != "h") or (b["cls"] == "text_free" and not simple and len(words) <= 2 and len(text) <= 14)) else "dialog"
        items.append(entry)
    t2 = time.perf_counter()
    res.append({"file": f, "w": W, "h": H, "items": items, "detectMs": (t1 - t0) * 1000, "recMs": (t2 - t1) * 1000})
    print(f, len(items), f"{(t1-t0)*1000:.0f} + {(t2-t1)*1000:.0f} мс", flush=True)
out.write_text(json.dumps(res, ensure_ascii=False, indent=1), encoding="utf-8")
