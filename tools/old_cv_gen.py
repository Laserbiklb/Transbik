"""Эталон для автотеста cvLikeOpenCv: операции OpenCV 4 (cv2), которые разбор и чистка старого Transbik делают
над масками, — на случайных масках. src/engine/CvLike повторяет их и должен совпасть точка в точку.
Запуск: python3 tools/old_cv_gen.py   (нужен OpenCV — tools/cloud_setup.sh). Выход: tests/golden/cvlike.json"""
import base64, json, os
import cv2
import numpy as np

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
rng = np.random.default_rng(20261218)


def enc(a):
    return base64.b64encode(np.ascontiguousarray(a).tobytes()).decode()


cases = []
for k in range(24):
    h, w = int(rng.integers(5, 48)), int(rng.integers(5, 48))
    # пятна разного размера: как буквы и пузыри
    m = np.zeros((h, w), np.uint8)
    for _ in range(int(rng.integers(1, 12))):
        cy, cx, r = int(rng.integers(0, h)), int(rng.integers(0, w)), int(rng.integers(1, 12))
        cv2.circle(m, (cx, cy), r, 1, -1)
    m ^= (rng.random((h, w)) < 0.04).astype(np.uint8)
    c = {"w": w, "h": h, "m": enc(m)}
    for conn in (4, 8):
        n, lab, st, _ = cv2.connectedComponentsWithStats(m, connectivity=conn)
        c[f"cc{conn}"] = enc(lab.astype(np.int32))
        c[f"st{conn}"] = st.tolist()
    for ms in (3, 5):
        c[f"dt{ms}"] = enc(cv2.distanceTransform(m, cv2.DIST_L2, ms).astype(np.float32))
    c["dilE13"] = enc(cv2.dilate(m, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (13, 13))))
    c["dilE5"] = enc(cv2.dilate(m, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (5, 5))))
    c["dil3"] = enc(cv2.dilate(m, np.ones((3, 3), np.uint8)))
    c["ero3"] = enc(cv2.erode(m, np.ones((3, 3), np.uint8)))
    c["open2"] = enc(cv2.morphologyEx(m, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8)))
    c["close3"] = enc(cv2.morphologyEx(m, cv2.MORPH_CLOSE, np.ones((3, 3), np.uint8)))
    # уменьшение «по площади» и «ближайшим», поворот маски (как в analyze.estimate_angle и _rotate_mask)
    dw, dh = max(2, int(w * 0.43)), max(2, int(h * 0.57))
    c["area"] = {"w": dw, "h": dh, "v": enc(cv2.resize(m * 255, (dw, dh), interpolation=cv2.INTER_AREA))}
    c["area2"] = {"w": max(1, w // 2), "h": max(1, h // 2), "v": enc(cv2.resize(m * 255, (max(1, w // 2), max(1, h // 2)), interpolation=cv2.INTER_AREA))}
    c["nearest"] = {"w": dw, "h": dh, "v": enc(cv2.resize(m, (dw, dh), interpolation=cv2.INTER_NEAREST))}
    ang = float(rng.integers(-40, 41))
    d = int(np.ceil(np.hypot(h, w))) + 4
    M = cv2.getRotationMatrix2D((d / 2.0, d / 2.0), ang, 1.0)
    canvas = np.zeros((d, d), np.uint8)
    canvas[(d - h) // 2:(d - h) // 2 + h, (d - w) // 2:(d - w) // 2 + w] = m
    c["rot"] = {"angle": ang, "d": d, "M": M.tolist(), "v": enc(cv2.warpAffine(canvas, M, (d, d), flags=cv2.INTER_NEAREST))}
    cases.append(c)
# порог Оцу и серое
grays = []
for k in range(8):
    img = rng.integers(0, 256, (int(rng.integers(6, 40)), int(rng.integers(6, 40)), 3), dtype=np.uint8)
    img[:, : img.shape[1] // 2] //= 3
    g = cv2.cvtColor(img, cv2.COLOR_RGB2GRAY)
    t, _ = cv2.threshold(g, 0, 1, cv2.THRESH_BINARY + cv2.THRESH_OTSU)
    grays.append({"w": img.shape[1], "h": img.shape[0], "rgb": enc(img), "gray": enc(g), "otsu": float(t)})
# k-средних: несколько вызовов подряд после одного сида (как в старом разборе: состояние переходит от вызова к вызову)
km = []
cv2.setRNGSeed(7)
for k in range(10):
    n = int(rng.integers(30, 400))
    px = np.concatenate([rng.normal(rng.integers(0, 255, 3), rng.integers(3, 40), (n // 3 + 1, 3)) for _ in range(3)]).astype(np.float32)[:n]
    K, att, it = (3, 4, 25) if k % 2 == 0 else (2, 3, 20)
    crit = (cv2.TERM_CRITERIA_EPS + cv2.TERM_CRITERIA_MAX_ITER, it, 1.0)
    comp, labels, centers = cv2.kmeans(px, K, None, crit, att, cv2.KMEANS_PP_CENTERS)
    km.append({"px": enc(px), "K": K, "attempts": att, "iters": it, "labels": enc(labels.ravel().astype(np.int32)),
               "centers": enc(centers.astype(np.float32)), "compactness": float(comp)})
json.dump({"opencv": cv2.__version__, "cases": cases, "grays": grays, "kmeans": km}, open(os.path.join(root, "tests/golden/cvlike.json"), "w"), separators=(",", ":"))
print(len(cases), "случаев")
