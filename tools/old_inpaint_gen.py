"""Эталон затирания по соседним точкам (cv2.inpaint, метод Telea — так «Стереть» работает без LaMa в старом
Transbik) для автотеста inpaintLikeOpenCv: картинка с переходом цвета, полосками и шумом и три маски
(мазок, пятно у края, маска во всю ширину). Запуск: python3 tools/old_inpaint_gen.py (нужен OpenCV).
Выход: tests/golden/inpaint/src.png, mask*.png и out*_r*.png."""
from pathlib import Path
import cv2
import numpy as np

out = Path(__file__).resolve().parent.parent / "tests/golden/inpaint"
out.mkdir(parents=True, exist_ok=True)
H, W = 150, 200
rng = np.random.default_rng(7)
y, x = np.mgrid[0:H, 0:W]
img = np.zeros((H, W, 3), np.uint8)
img[..., 0] = (x * 255 / W).astype(np.uint8)
img[..., 1] = (y * 255 / H).astype(np.uint8)
img[..., 2] = ((x + y) % 40 < 20) * 180 + 30           # косые полоски
img = np.clip(img.astype(int) + rng.integers(-12, 13, img.shape), 0, 255).astype(np.uint8)
cv2.imwrite(str(out / "src.png"), cv2.cvtColor(img, cv2.COLOR_RGB2BGR))
masks = []
m = np.zeros((H, W), np.uint8)
cv2.line(m, (20, 30), (170, 110), 1, 12)                # мазок кисти
masks.append(m)
m = np.zeros((H, W), np.uint8)
cv2.circle(m, (5, 140), 25, 1, -1)                      # пятно в углу, у края
cv2.rectangle(m, (120, 0), (150, 20), 1, -1)
masks.append(m)
m = np.zeros((H, W), np.uint8)
m[70:80, :] = 1                                         # полоса во всю ширину
masks.append(m)
for k, m in enumerate(masks):
    cv2.imwrite(str(out / f"mask{k}.png"), m * 255)
    for r in (3, 5):
        res = cv2.inpaint(img, m, r, cv2.INPAINT_TELEA)
        cv2.imwrite(str(out / f"out{k}_r{r}.png"), cv2.cvtColor(res, cv2.COLOR_RGB2BGR))
print("готово:", out)
