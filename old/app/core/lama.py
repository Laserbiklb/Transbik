"""Умная заливка LaMa: нейросеть дорисовывает рисунок на месте стёртого (по образцу LasSubbik).

Быстрее Qwen и не требует ComfyUI: подходит для простых мест на рисунке и как запасной способ чистки.
Считает на видеокарте NVIDIA через CUDA (если скачано дополнение), иначе на видеокарте через DirectML,
иначе на процессоре (пара секунд на кусок).
"""
from __future__ import annotations

import math
import threading
from pathlib import Path

import cv2
import numpy as np

from . import cuda, models

NET = 512                # сеть принимает картинку только такого размера
REL = "lama/lama_fp32.onnx"
_sess = None
_dev = ""
_lock = threading.Lock()


def ready(root: Path) -> bool:
    return models.extra_ready(root, "lama")


def device() -> str:
    """На чём считает: cuda, gpu (DirectML), cpu или пусто — ещё не загружена."""
    return _dev


def _session(root: Path):
    global _sess, _dev
    if _sess is None:
        path = models.find_model(REL, root)
        if path is None:
            raise RuntimeError("Модель LaMa не скачана")
        s = cuda.session(path)
        if s is not None:
            _sess, _dev = s, "cuda"
        else:
            gpu = models.gpu_available()
            try:
                _sess, _dev = models._session(path, gpu), ("gpu" if gpu else "cpu")
            except Exception:
                _sess, _dev = models._session(path, False), "cpu"
        print(f"Умная заливка LaMa: считаю на {'видеокарте' if _dev != 'cpu' else 'процессоре'}"
              f"{' (CUDA)' if _dev == 'cuda' else ''}", flush=True)
    return _sess


def unload() -> None:
    global _sess, _dev
    with _lock:
        _sess, _dev = None, ""


def _run(root: Path, rgb: np.ndarray, hole: np.ndarray) -> np.ndarray:
    global _sess, _dev
    with _lock:
        s = _session(root)
        names = [i.name for i in s.get_inputs()]
        if "mask" in names[0].lower():          # порядок входов: картинка, маска
            names = names[::-1]
        # под маской сеть ничего видеть не должна: иначе она «дорисовывает» те же буквы обратно
        image = (rgb.astype(np.float32) / 255.0 * (~hole)[..., None]).transpose(2, 0, 1)[None]
        mask = hole.astype(np.float32)[None, None]
        try:
            res = s.run(None, {names[0]: image, names[1]: mask})[0][0]
        except Exception as e:
            if _dev == "cpu":
                raise
            print(f"LaMa: видеокарта не справилась ({e}), считаю на процессоре", flush=True)
            if _dev == "cuda":
                cuda._fail(str(e))
            _sess, _dev = models._session(models.find_model(REL, root), False), "cpu"
            res = _sess.run(None, {names[0]: image, names[1]: mask})[0][0]
    res = res.transpose(1, 2, 0)
    if float(res.max()) <= 1.5:            # некоторые сборки модели отдают 0…1, а не 0…255
        res = res * 255.0
    return np.clip(np.rint(res), 0, 255).astype(np.uint8)


def _blur(a: np.ndarray, r: int) -> np.ndarray:
    return cv2.GaussianBlur(a, (0, 0), max(1.0, r / 3.0))


def fill(root: Path, img: np.ndarray, hole: np.ndarray) -> np.ndarray:
    """Дорисовать картинку img (RGB) там, где hole истинно. Возвращает новую картинку того же размера.
    Длинную область делим на куски; сеть видит фон вокруг дыры и подгоняет оттенок к краям."""
    out = img.copy()
    hole = hole.astype(bool)
    if not hole.any():
        return out
    H, W = hole.shape
    n, lab, stats, _ = cv2.connectedComponentsWithStats(cv2.dilate(hole.astype(np.uint8), np.ones((15, 15), np.uint8)))
    for k in range(1, n):
        x, y, w, h = stats[k][:4]
        part = hole & (lab == k)
        if not part.any():
            continue
        _fill_rect(root, out, part, (x, y, x + w, y + h))
    return out


def _fill_rect(root: Path, frame: np.ndarray, todo: np.ndarray, rect) -> None:
    x0, y0, x1, y1 = rect
    fh, fw = frame.shape[:2]
    rw, rh = x1 - x0, y1 - y0
    wide = rw >= rh
    long_ = rw if wide else rh
    count = min(4, max(1, math.ceil(long_ / 400)))     # длинную полосу делим на части
    lap = min(48, long_ // (count * 3)) if count > 1 else 0
    total = np.zeros((rh, rw, 3), np.float32)
    weights = np.zeros((rh, rw), np.float32)
    src = frame.copy()
    for i in range(count):
        a, b = long_ * i // count, long_ * (i + 1) // count
        a, b = max(0, a - lap // 2), min(long_, b + (lap + 1) // 2)
        tx0, tx1, ty0, ty1 = (x0 + a, x0 + b, y0, y1) if wide else (x0, x1, y0 + a, y0 + b)
        if not todo[ty0:ty1, tx0:tx1].any():
            continue
        side = max(tx1 - tx0, ty1 - ty0)
        ctx = int(max(side * 1.6, side + 96))                 # сеть должна видеть рисунок вокруг дыры
        cw, ch = min(fw, ctx), min(fh, ctx)
        cx0 = int(np.clip((tx0 + tx1 - cw) // 2, 0, fw - cw))
        cy0 = int(np.clip((ty0 + ty1 - ch) // 2, 0, fh - ch))
        crop = src[cy0:cy0 + ch, cx0:cx0 + cw]
        small = cv2.resize(crop, (NET, NET), interpolation=cv2.INTER_AREA if max(cw, ch) > NET else cv2.INTER_CUBIC)
        small_hole = cv2.resize(todo[cy0:cy0 + ch, cx0:cx0 + cw].astype(np.uint8) * 255, (NET, NET),
                                interpolation=cv2.INTER_LINEAR) > 8
        small_hole = cv2.dilate(small_hole.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(bool)
        filled = _run(root, small, small_hole).astype(np.float32)
        # сеть слегка сдвигает оттенок — смотрим ошибку вокруг дыры и плавно протягиваем поправку внутрь
        known = (~small_hole).astype(np.float32)
        weight = np.maximum(_blur(known, 48), 1e-4)
        for c in range(3):
            filled[..., c] += _blur((small[..., c].astype(np.float32) - filled[..., c]) * known, 48) / weight
        result = cv2.resize(np.clip(np.rint(filled), 0, 255).astype(np.uint8), (cw, ch), interpolation=cv2.INTER_CUBIC)
        part = result[ty0 - cy0:ty1 - cy0, tx0 - cx0:tx1 - cx0].astype(np.float32)
        ramp = np.ones(b - a, np.float32)
        if lap and a > 0:
            ramp[:lap] = (np.arange(lap, dtype=np.float32) + 0.5) / lap
        if lap and b < long_:
            ramp[-lap:] = np.minimum(ramp[-lap:], (np.arange(lap, dtype=np.float32)[::-1] + 0.5) / lap)
        w2 = np.broadcast_to(ramp[None, :] if wide else ramp[:, None], part.shape[:2])
        total[ty0 - y0:ty1 - y0, tx0 - x0:tx1 - x0] += part * w2[..., None]
        weights[ty0 - y0:ty1 - y0, tx0 - x0:tx1 - x0] += w2
    region = todo[y0:y1, x0:x1] & (weights > 0)
    sub = frame[y0:y1, x0:x1]
    sub[region] = np.clip(np.rint(total[region] / weights[region][:, None]), 0, 255).astype(np.uint8)
    # Ровный фон вокруг (пузырь, плашка): сеть даёт почти тот же цвет, но с еле заметными «призраками» букв.
    # Точки, близкие к цвету фона, делаем ровно цветом фона.
    hole_r = todo[y0:y1, x0:x1]
    ring = cv2.dilate(hole_r.astype(np.uint8), np.ones((9, 9), np.uint8)).astype(bool) & ~hole_r
    if ring.sum() > 30:
        px = sub[ring].astype(np.float32)
        med = np.median(px, axis=0)
        if float(np.sqrt(((px - med) ** 2).sum(axis=1)).mean()) < 8:
            near = np.sqrt(((sub.astype(np.float32) - med) ** 2).sum(axis=-1)) < 24
            sub[region & near] = med.astype(np.uint8)
