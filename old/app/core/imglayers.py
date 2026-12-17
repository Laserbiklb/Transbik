"""Картинки и группы в слоях мастерской: вставка, фон, маска, коррекция, обтравка, сборка в нужном порядке."""
from __future__ import annotations

import base64
import hashlib
import io
import json
import math
import re
import time
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageOps

MAX_SIDE = 4096          # картинку больше этого уменьшаем при вставке — иначе страница собирается медленно
BLENDS = ("normal", "multiply", "screen", "overlay", "softlight")


def new_id() -> str:
    return hashlib.md5(f"{time.time_ns()}".encode()).hexdigest()[:10]


def folder(project_dir: Path) -> Path:
    d = Path(project_dir) / "imgs"
    d.mkdir(parents=True, exist_ok=True)
    return d


def save_upload(project_dir: Path, data_b64: str) -> tuple[str, tuple[int, int]]:
    """Сохранить присланную картинку (base64, можно с «data:…,» впереди) как PNG. → (id, (ширина, высота))."""
    if "," in data_b64[:100]:
        data_b64 = data_b64.split(",", 1)[1]
    raw = base64.b64decode(data_b64)
    img = Image.open(io.BytesIO(raw))
    img = ImageOps.exif_transpose(img).convert("RGBA")
    if max(img.size) > MAX_SIDE:
        k = MAX_SIDE / max(img.size)
        img = img.resize((max(1, int(img.width * k)), max(1, int(img.height * k))), Image.LANCZOS)
    iid = new_id()
    img.save(folder(project_dir) / f"{iid}.png", compress_level=3)
    return iid, img.size


def save_array(project_dir: Path, rgba: np.ndarray) -> str:
    iid = new_id()
    Image.fromarray(rgba, "RGBA").save(folder(project_dir) / f"{iid}.png", compress_level=3)
    return iid


_SRC: dict = {}


def load(project_dir: Path, iid: str) -> np.ndarray | None:
    f = folder(project_dir) / f"{iid}.png"
    try:
        mt = f.stat().st_mtime
    except OSError:
        return None
    key = (str(f), mt)
    if key not in _SRC:
        if len(_SRC) > 24:
            _SRC.clear()
        _SRC[key] = np.asarray(Image.open(f).convert("RGBA")).copy()
    return _SRC[key]


# ------------------------------------------------------------------ фон
_NOBG: dict = {}


def remove_bg(rgba: np.ndarray) -> tuple[np.ndarray, str]:
    """Убрать одноцветный фон вокруг рисунка (белый, чёрный, любой ровный). → (картинка, что вышло).

    Работает по краям: если края почти одного цвета, всё этого цвета, что соединено с краем, становится прозрачным.
    Пятна того же цвета внутри рисунка (белки глаз, блики) остаются."""
    h, w = rgba.shape[:2]
    a = rgba[..., 3]
    if (a < 250).mean() > 0.01:
        return rgba, "has_alpha"
    rgb = rgba[..., :3].astype(np.int16)
    border = np.concatenate([rgb[0], rgb[-1], rgb[:, 0], rgb[:, -1]])
    bg = np.median(border, axis=0)
    near = np.abs(border - bg).max(axis=1) < 28
    if near.mean() < 0.6:
        return rgba, "busy"
    dist = np.abs(rgb - bg).max(axis=2).astype(np.float32)
    tol = 34.0
    cand = (dist < tol).astype(np.uint8)
    n, lab = cv2.connectedComponents(cand, connectivity=4)
    edge = np.unique(np.concatenate([lab[0], lab[-1], lab[:, 0], lab[:, -1]]))
    edge = edge[edge != 0]
    bgm = np.isin(lab, edge)
    if bgm.mean() > 0.97 or bgm.mean() < 0.01:
        return rgba, "nothing"
    # мягкий край: на границе прозрачность зависит от того, насколько точка похожа на фон
    ring = cv2.dilate(bgm.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(bool) & ~bgm
    alpha = np.where(bgm, 0.0, 255.0).astype(np.float32)
    alpha[ring] = np.clip((dist[ring] - tol * 0.5) / (tol * 1.5), 0.25, 1.0) * 255.0
    out = rgba.copy()
    out[..., 3] = np.minimum(out[..., 3], alpha.astype(np.uint8))
    return out, "ok"


def nobg(project_dir: Path, iid: str) -> tuple[np.ndarray | None, str]:
    src = load(project_dir, iid)
    if src is None:
        return None, "missing"
    key = (iid, src.shape, int(src[::37, ::37].sum()))
    if key not in _NOBG:
        if len(_NOBG) > 24:
            _NOBG.clear()
        _NOBG[key] = remove_bg(src)
    return _NOBG[key]


# ------------------------------------------------------------------ маска и коррекция
def mask_of(h: int, w: int, ops: list) -> np.ndarray:
    """Маска слоя по мазкам (в точках самой картинки): 255 — видно, 0 — спрятано."""
    m = np.full((h, w), 255, np.uint8)
    for op in ops or []:
        if "fill" in op:
            m[:] = 255 if op["fill"] else 0
            continue
        v = 255 if op.get("v", 0) else 0
        r = max(1, int(round(float(op.get("r", 10)))))
        pts = [(int(round(x)), int(round(y))) for x, y in op.get("p", [])]
        if not pts:
            continue
        if len(pts) == 1:
            cv2.circle(m, pts[0], r, v, -1, cv2.LINE_AA)
        else:
            cv2.polylines(m, [np.array(pts, np.int32)], False, v, 2 * r, cv2.LINE_AA)
            cv2.circle(m, pts[0], r, v, -1, cv2.LINE_AA)
            cv2.circle(m, pts[-1], r, v, -1, cv2.LINE_AA)
    return m


def correct(rgba: np.ndarray, adj: dict) -> np.ndarray:
    """Яркость, контраст (−100…100), тон (−180…180°), насыщенность (−100…100) — как «Коррекция» в фотошопе."""
    b = float(adj.get("bright", 0) or 0)
    c = float(adj.get("contrast", 0) or 0)
    hue = float(adj.get("hue", 0) or 0)
    s = float(adj.get("sat", 0) or 0)
    if not (b or c or hue or s):
        return rgba
    rgb = rgba[..., :3].astype(np.float32)
    if hue or s:
        hsv = cv2.cvtColor(rgba[..., :3].copy(), cv2.COLOR_RGB2HSV).astype(np.float32)
        if hue:
            hsv[..., 0] = (hsv[..., 0] + hue / 2.0) % 180.0
        if s:
            hsv[..., 1] = np.clip(hsv[..., 1] * (1.0 + s / 100.0), 0, 255)
        rgb = cv2.cvtColor(np.clip(hsv, 0, 255).astype(np.uint8), cv2.COLOR_HSV2RGB).astype(np.float32)
    if c:
        k = (100.0 + c) / 100.0 if c < 0 else 100.0 / max(1.0, 100.0 - c)
        rgb = (rgb - 128.0) * k + 128.0
    if b:
        rgb = rgb + b * 1.5
    out = rgba.copy()
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    return out


def match_page(rgba: np.ndarray, region: np.ndarray) -> dict:
    """«Подогнать под цвета страницы»: яркость, контраст и насыщенность картинки — как у места, где она стоит."""
    a = rgba[..., 3] > 128
    if a.sum() < 20 or region.size == 0:
        return {}
    img = rgba[..., :3][a].astype(np.float32)
    reg = region.reshape(-1, 3).astype(np.float32)
    li, lr = img.mean(axis=1), reg.mean(axis=1)
    bright = (lr.mean() - li.mean()) / 1.5 * 0.6            # не до конца: рисунок должен остаться заметным
    k = (lr.std() + 1.0) / (li.std() + 1.0)
    k = max(0.5, min(1.6, 1.0 + (k - 1.0) * 0.6))
    contrast = (k - 1.0) * 100.0 if k < 1 else 100.0 - 100.0 / k
    si = (img.max(axis=1) - img.min(axis=1)).mean()
    sr = (reg.max(axis=1) - reg.min(axis=1)).mean()
    sat = max(-80.0, min(60.0, ((sr + 1.0) / (si + 1.0) - 1.0) * 100.0 * 0.6))
    return {"bright": int(round(max(-100, min(100, bright)))), "contrast": int(round(max(-100, min(100, contrast)))),
            "hue": 0, "sat": int(round(sat))}


# ------------------------------------------------------------------ один слой картинки на странице
def render(project_dir: Path, L: dict) -> tuple[np.ndarray, int, int] | None:
    """Картинка слоя в том виде, как она ляжет на страницу: без фона, маска, коррекция, отражение, размер, поворот,
    стили. → (RGBA, left, top) или None."""
    from . import typeset
    if L.get("nobg"):
        src, _ = nobg(project_dir, L["i"])
    else:
        src = load(project_dir, L["i"])
    if src is None:
        return None
    img = src
    mk = L.get("mask")
    if isinstance(mk, dict) and mk.get("on", True) and mk.get("ops"):
        m = mask_of(img.shape[0], img.shape[1], mk["ops"])
        img = img.copy()
        img[..., 3] = (img[..., 3].astype(np.uint16) * m // 255).astype(np.uint8)
    adj = L.get("adj") or {}
    if adj and adj.get("on", True):
        img = correct(img, adj)
    if L.get("flipx"):
        img = img[:, ::-1]
    if L.get("flipy"):
        img = img[::-1]
    w, h = max(1, int(round(float(L.get("w", img.shape[1]))))), max(1, int(round(float(L.get("h", img.shape[0])))))
    if (w, h) != (img.shape[1], img.shape[0]):
        im = Image.fromarray(np.ascontiguousarray(img), "RGBA")
        img = np.asarray(im.resize((w, h), Image.LANCZOS if w < im.width else Image.BICUBIC))
    left, top = float(L.get("x", 0)), float(L.get("y", 0))
    rot = float(L.get("rot", 0) or 0)
    if abs(rot) >= 0.05:
        im = Image.fromarray(np.ascontiguousarray(img), "RGBA").rotate(-rot, resample=Image.BICUBIC, expand=True)
        cx, cy = left + w / 2.0, top + h / 2.0
        img = np.asarray(im)
        left, top = cx - im.width / 2.0, cy - im.height / 2.0
    fx = L.get("fx") or {}
    if fx:
        before = img.shape
        im = typeset._behind(Image.fromarray(np.ascontiguousarray(img), "RGBA"), dict(fx, order=fx.get("order") or ["stroke2"]),
                             max(8.0, min(w, h) * 0.25))
        img = np.asarray(im)
        left -= (img.shape[1] - before[1]) / 2.0
        top -= (img.shape[0] - before[0]) / 2.0
    return np.ascontiguousarray(img), int(round(left)), int(round(top))


def thumb_png(project_dir: Path, L: dict, size: int = 56) -> bytes | None:
    src = load(project_dir, L["i"])
    if src is None:
        return None
    if L.get("nobg"):
        src = nobg(project_dir, L["i"])[0]
    im = Image.fromarray(src, "RGBA")
    im.thumbnail((size, size))
    buf = io.BytesIO()
    im.save(buf, "PNG")
    return buf.getvalue()


def clean_name(name: str) -> str:
    name = re.sub(r"[\x00-\x1f]", "", str(name or "")).strip()
    return name[:60] or "картинка"


def sig(L: dict) -> str:
    return json.dumps(L, sort_keys=True, ensure_ascii=False)
