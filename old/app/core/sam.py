"""Чистка «по объекту»: нейросеть SAM 2.1 (tiny) по рамке находит точный контур надписи или предмета.

Пользователь обводит место рамкой — SAM находит, где внутри неё сам объект, и маска ложится по форме.
Смотрит не всю страницу (у длинной страницы-ленты она сплющилась бы), а кусок вокруг рамки.
"""
from __future__ import annotations

import threading
from pathlib import Path

import cv2
import numpy as np

from . import cuda, models

SIDE = 1024
MEAN = np.array([0.485, 0.456, 0.406], np.float32)
STD = np.array([0.229, 0.224, 0.225], np.float32)
ENC = "sam2/onnx/vision_encoder.onnx"
DEC = "sam2/onnx/prompt_encoder_mask_decoder.onnx"
_s = None
_dev = ""
_lock = threading.Lock()


def ready(root: Path) -> bool:
    return models.extra_ready(root, "sam")


def device() -> str:
    return _dev


def _open(path: Path):
    s = cuda.session(path)
    if s is not None:
        return s, "cuda"
    gpu = models.gpu_available()
    try:
        return models._session(path, gpu), ("gpu" if gpu else "cpu")
    except Exception:
        return models._session(path, False), "cpu"


def _sessions(root: Path):
    global _s, _dev
    if _s is None:
        enc, dec = models.find_model(ENC, root), models.find_model(DEC, root)
        if enc is None or dec is None:
            raise RuntimeError("Модель SAM не скачана")
        e, dev = _open(enc)
        d, _ = _open(dec)
        _s, _dev = (e, d), dev
    return _s


def unload() -> None:
    global _s, _dev
    with _lock:
        _s, _dev = None, ""


def _run(root: Path, image: np.ndarray, box: np.ndarray) -> tuple[np.ndarray, float]:
    global _s, _dev
    pixels = ((image.astype(np.float32) / 255.0 - MEAN) / STD).transpose(2, 0, 1)[None]
    no_points = np.zeros((1, 1, 0, 2), np.float32)
    no_labels = np.zeros((1, 1, 0), np.int64)
    for attempt in (0, 1):
        enc, dec = _sessions(root)
        try:
            e0, e1, e2 = enc.run(None, {enc.get_inputs()[0].name: np.ascontiguousarray(pixels)})
            iou, masks, score = dec.run(None, {"input_points": no_points, "input_labels": no_labels,
                                               "input_boxes": box.reshape(1, 1, 4).astype(np.float32),
                                               "image_embeddings.0": e0, "image_embeddings.1": e1,
                                               "image_embeddings.2": e2})
            iou, masks = np.asarray(iou), np.asarray(masks)
            best = masks[0, 0, int(np.argmax(iou[0, 0]))].astype(np.float32)
            return best, float(np.asarray(score).ravel()[0])
        except Exception as e:
            if attempt or _dev == "cpu":
                raise
            print(f"SAM: видеокарта не справилась ({e}), считаю на процессоре", flush=True)
            if _dev == "cuda":
                cuda._fail(str(e))
            enc_p, dec_p = models.find_model(ENC, root), models.find_model(DEC, root)
            _s, _dev = (models._session(enc_p, False), models._session(dec_p, False)), "cpu"
    raise RuntimeError("SAM не сработала")


def segment(root: Path, img: np.ndarray, box: list[float]) -> np.ndarray | None:
    """Маска объекта в рамке box = [x, y, w, h] (пиксели страницы). None — объекта не нашлось."""
    H, W = img.shape[:2]
    x, y, w, h = [float(v) for v in box]
    x0, y0, x1, y1 = max(0.0, x), max(0.0, y), min(float(W), x + w), min(float(H), y + h)
    if x1 - x0 < 4 or y1 - y0 < 4:
        return None
    # кусок вокруг рамки, квадратный: сеть видит объект и немного фона
    side = max(x1 - x0, y1 - y0) * 1.5 + 32
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    cx0 = int(max(0, min(W - min(W, side), cx - side / 2)))
    cy0 = int(max(0, min(H - min(H, side), cy - side / 2)))
    cx1, cy1 = int(min(W, cx0 + side)), int(min(H, cy0 + side))
    crop = img[cy0:cy1, cx0:cx1]
    ch, cw = crop.shape[:2]
    image = cv2.resize(crop, (SIDE, SIDE), interpolation=cv2.INTER_LINEAR)
    sx, sy = SIDE / cw, SIDE / ch
    prompt = np.array([(x0 - cx0) * sx, (y0 - cy0) * sy, (x1 - cx0) * sx, (y1 - cy0) * sy], np.float32)
    with _lock:
        m, score = _run(root, image, prompt)
    big = cv2.resize(m, (cw, ch), interpolation=cv2.INTER_LINEAR) > 0
    full = np.zeros((H, W), bool)
    full[cy0:cy1, cx0:cx1] = big
    # только внутри рамки (с маленьким запасом): соседние предметы не трогаем
    keep = np.zeros((H, W), bool)
    g = 3
    keep[int(max(0, y0 - g)):int(min(H, y1 + g)), int(max(0, x0 - g)):int(min(W, x1 + g))] = True
    full &= keep
    if full.sum() < 16:
        return None
    return full


def outline(mask: np.ndarray, max_points: int = 120) -> list[list[float]]:
    """Контур маски точками [[x, y], …] — для хранения в правке страницы (мало места, переживает перезапуск)."""
    found, _h = cv2.findContours(mask.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    polys = []
    for c in sorted(found, key=cv2.contourArea, reverse=True)[:12]:
        if cv2.contourArea(c) < 9:
            continue
        eps = 0.0015 * cv2.arcLength(c, True)
        p = cv2.approxPolyDP(c, eps, True)
        while len(p) > max_points:
            eps *= 1.4
            p = cv2.approxPolyDP(c, eps, True)
        if len(p) >= 3:
            polys.append([[float(a), float(b)] for a, b in p.reshape(-1, 2)])
    return polys
