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
    cases.append(c)
json.dump({"opencv": cv2.__version__, "cases": cases}, open(os.path.join(root, "tests/golden/cvlike.json"), "w"), separators=(",", ":"))
print(len(cases), "случаев")
