"""Кисти мастерской: форма мазка (тип кисти, жёсткость, нажим, зерно), рисование цветом на слое,
инструменты по чистой странице (штамп, палец, размытие, резкость, осветлить, затемнить, вернуть чистку),
заливка по цвету, градиент, выделение (лассо, волшебная палочка)."""
from __future__ import annotations

import hashlib
import math
from pathlib import Path

import cv2
import numpy as np
from PIL import Image

TIPS = ("hard", "soft", "air", "chalk", "grain", "dots", "splat", "flat", "spray", "pencil")
RETOUCH = ("recl", "stamp", "smudge", "blur", "sharp", "dodge", "burn")


def _hex(c: str) -> np.ndarray:
    c = str(c or "#000000").lstrip("#")
    try:
        return np.array([int(c[0:2], 16), int(c[2:4], 16), int(c[4:6], 16)], np.float32)
    except ValueError:
        return np.zeros(3, np.float32)


def _noise(h: int, w: int, seed: int, cell: float) -> np.ndarray:
    """Шум 0…1, одинаковый для одного мазка (мазок не «дрожит» при перерисовке)."""
    rng = np.random.default_rng(seed)
    gh, gw = max(2, int(h / cell) + 2), max(2, int(w / cell) + 2)
    n = rng.random((gh, gw)).astype(np.float32)
    return cv2.resize(n, (w, h), interpolation=cv2.INTER_CUBIC if cell > 1.5 else cv2.INTER_NEAREST)


_KCACHE: dict = {}


def _dab(r: float, hard: float, tip: str) -> np.ndarray:
    """Один отпечаток кисти (0…1), квадрат со стороной 2·R+1."""
    key = (round(r * 2) / 2, round(hard, 2), tip)
    k = _KCACHE.get(key)
    if k is not None:
        return k
    soft = 0.0 if hard >= 0.98 else max(0.5, r * (1.0 - hard) * 0.55)
    R = int(math.ceil(r + soft * 3)) + 1
    k = np.zeros((2 * R + 1, 2 * R + 1), np.float32)
    if tip == "flat":
        cv2.ellipse(k, (R, R), (max(1, int(round(r))), max(1, int(round(r * 0.28)))), -35, 0, 360, 1.0, -1, cv2.LINE_AA)
    else:
        cv2.circle(k, (R, R), max(1, int(round(r))), 1.0, -1, cv2.LINE_AA)
    if soft:
        kk = int(soft * 3) * 2 + 1
        k = cv2.GaussianBlur(k, (kk, kk), soft)
        k /= max(1e-6, float(k.max()))
    if len(_KCACHE) > 400:
        _KCACHE.clear()
    _KCACHE[key] = k
    return k


def _build_up(a, dense, org, r0, hard, tip, flow, pr_size, pr_alpha, rng):
    """Краска копится отпечаток за отпечатком, как в аэрографе фотошопа: за один проход ложится примерно
    «нажим», а там, где держишь кисть на месте (одинаковые точки подряд), слой густеет."""
    x0, y0 = org
    h, w = a.shape
    step = max(0.6, r0 * 0.12)
    f_move = 1.0 - (1.0 - min(0.999, flow)) ** (step / max(1.0, 2.0 * r0))
    f_hold = min(1.0, flow * 0.12)
    prev = None
    for (x, y, p) in dense:
        hold = prev is not None and abs(x - prev[0]) < 0.01 and abs(y - prev[1]) < 0.01
        prev = (x, y)
        f = f_hold if hold else f_move
        if pr_alpha:
            f *= max(0.1, p)
        r = r0 * (max(0.12, p) if pr_size else 1.0)
        if tip == "spray":       # распылитель: облачко мелких капель, на месте становится гуще
            n = max(3, int(r * (1.2 if hold else 0.5) * (0.3 + 0.7 * flow)))
            ang = rng.random(n) * 6.2832
            dist = np.sqrt(rng.random(n)) * r
            px = np.round(x - x0 + np.cos(ang) * dist).astype(int)
            py = np.round(y - y0 + np.sin(ang) * dist).astype(int)
            ok = (px >= 0) & (px < w) & (py >= 0) & (py < h)
            px, py = px[ok], py[ok]
            dot = max(0.0, r0 * 0.025)
            if dot < 0.75:
                a[py, px] = np.maximum(a[py, px], 0.55 + 0.45 * rng.random(len(px)).astype(np.float32))
            else:
                for i in range(len(px)):
                    cv2.circle(a, (int(px[i]), int(py[i])), int(round(dot)), 1.0, -1, cv2.LINE_AA)
            continue
        k = _dab(r, hard, tip)
        R = k.shape[0] // 2
        cx, cy = int(round(x - x0)), int(round(y - y0))
        ya, yb, xa, xb = cy - R, cy + R + 1, cx - R, cx + R + 1
        ka, kb, kc, kd = max(0, -ya), k.shape[0] - max(0, yb - h), max(0, -xa), k.shape[1] - max(0, xb - w)
        ya, yb, xa, xb = max(0, ya), min(h, yb), max(0, xa), min(w, xb)
        if ya >= yb or xa >= xb:
            continue
        reg = a[ya:yb, xa:xb]
        reg += k[ka:kb, kc:kd] * f * (1.0 - reg)
    return a


class _M32:
    """Тот же генератор случайных чисел, что у живого мазка в окне (mulberry32): капли распылителя и брызг
    ложатся там же, где их показало окно, пока ты вёл кистью."""

    def __init__(self, seed: int) -> None:
        self.a = int(seed) & 0xFFFFFFFF

    def _one(self) -> float:
        M = 0xFFFFFFFF
        self.a = (self.a + 0x6D2B79F5) & M
        a = self.a
        t = ((a ^ (a >> 15)) * (a | 1)) & M
        t = ((t + (((t ^ (t >> 7)) * (t | 61)) & M)) & M) ^ t
        return ((t ^ (t >> 14)) & M) / 4294967296.0

    def random(self, n=None):
        if n is None:
            return self._one()
        return np.array([self._one() for _ in range(int(n))], np.float64)


def stroke_alpha(shape, op: dict) -> tuple[np.ndarray | None, tuple]:
    """Мазок → (сила 0…1 в куске страницы, (y0, y1, x0, x1)). Точки: [x, y] или [x, y, нажим 0…1]."""
    H, W = shape[:2]
    pts = [p for p in (op.get("pts") or [])[:6000] if len(p) >= 2]
    if not pts:
        return None, (0, 0, 0, 0)
    r0 = max(0.5, min(400.0, float(op.get("r", 10))))
    pr_size = bool(op.get("prs"))
    pr_alpha = bool(op.get("pra"))
    tip = op.get("tip") if op.get("tip") in TIPS else "hard"
    hard = max(0.0, min(1.0, float(op.get("hard", 80)) / 100.0))
    if tip == "soft":
        hard = min(hard, 0.15)
    elif tip == "air":
        hard = 0.0
    xs = [float(p[0]) for p in pts]
    ys = [float(p[1]) for p in pts]
    pad = int(r0 * 1.6) + 4
    x0, x1 = max(0, int(min(xs)) - pad), min(W, int(max(xs)) + pad + 1)
    y0, y1 = max(0, int(min(ys)) - pad), min(H, int(max(ys)) + pad + 1)
    if x1 <= x0 or y1 <= y0:
        return None, (0, 0, 0, 0)
    h, w = y1 - y0, x1 - x0
    seed = int(hashlib.md5(str(pts[:4]).encode()).hexdigest()[:8], 16)
    a = np.zeros((h, w), np.float32)
    # точки вдоль мазка — с шагом в долю радиуса, нажим между точками плавно меняется
    dense = []
    for k in range(len(pts)):
        p = pts[k]
        pp = float(p[2]) if len(p) > 2 else 1.0
        if k == 0:
            dense.append((float(p[0]), float(p[1]), pp))
            continue
        q = pts[k - 1]
        qp = float(q[2]) if len(q) > 2 else 1.0
        d = math.hypot(float(p[0]) - float(q[0]), float(p[1]) - float(q[1]))
        step = max(0.6, r0 * (0.12 if tip in ("hard", "soft", "air", "flat") else 0.35))
        n = max(1, int(d / step))
        for j in range(1, n + 1):
            t = j / n
            dense.append((float(q[0]) + (float(p[0]) - float(q[0])) * t, float(q[1]) + (float(p[1]) - float(q[1])) * t, qp + (pp - qp) * t))
    rng = _M32(op["seed"]) if isinstance(op.get("seed"), int) else np.random.default_rng(seed)
    flow = max(0.01, min(1.0, float(op.get("flow", 100)) / 100.0))
    if tip == "pencil":           # карандаш: жёсткий край без сглаживания, пиксель в пиксель
        for (x, y, p) in dense:
            r = r0 * (max(0.12, p) if pr_size else 1.0)
            cx, cy = int(round(x - x0)), int(round(y - y0))
            if r < 1.0:
                if 0 <= cy < h and 0 <= cx < w:
                    a[cy, cx] = 1.0
            else:
                cv2.circle(a, (cx, cy), int(round(r)), 1.0, -1, cv2.LINE_8)
        if flow < 1.0:
            a *= flow
    elif tip == "spray" or (op.get("ab") or flow < 1.0) and tip in ("hard", "soft", "air", "flat", "chalk", "grain") or tip == "air":
        a = _build_up(a, dense, (x0, y0), r0, hard, tip, flow * (0.35 if tip == "air" else 1.0), pr_size, pr_alpha, rng)
        if tip == "chalk":
            n = _noise(h, w, seed, max(1.0, r0 / 5.0)) * 0.6 + _noise(h, w, seed + 1, 1.0) * 0.4
            a *= np.clip((n - 0.25) * 2.2, 0, 1)
        elif tip == "grain":
            a *= (_noise(h, w, seed, 1.0) > 0.45).astype(np.float32) * 0.85 + 0.15
        pr_alpha = False          # нажим уже учтён в каждом отпечатке
    elif tip in ("splat", "dots"):
        if tip == "splat":       # брызги: случайные капли вокруг мазка
            for (x, y, p) in dense[::2]:
                r = r0 * (max(0.15, p) if pr_size else 1.0)
                for _ in range(3):
                    ang, dist = rng.random() * 6.283, (rng.random() ** 0.6) * r
                    rr = max(0.6, r * (0.05 + rng.random() * 0.18))
                    cv2.circle(a, (int(round(x + math.cos(ang) * dist - x0)), int(round(y + math.sin(ang) * dist - y0))),
                               int(round(rr)), 1.0, -1, cv2.LINE_AA)
        else:                    # растр: мазок обычной формы, внутри — сетка точек (как скринтон)
            for (x, y, p) in dense:
                r = r0 * (max(0.15, p) if pr_size else 1.0)
                cv2.circle(a, (int(round(x - x0)), int(round(y - y0))), max(1, int(round(r))), 1.0, -1, cv2.LINE_AA)
            cell = max(3, int(round(r0 * 0.35)))
            yy, xx = np.mgrid[y0:y1, x0:x1]
            cx = (xx % cell) - cell / 2.0
            cy = ((yy + (xx // cell % 2) * cell / 2.0) % cell) - cell / 2.0
            dots = np.clip(cell * 0.32 - np.hypot(cx, cy) + 0.5, 0, 1).astype(np.float32)
            a *= dots
    else:
        for (x, y, p) in dense:
            r = r0 * (max(0.12, p) if pr_size else 1.0)
            if tip == "flat":    # плоская кисть под наклоном 35°: эллипс
                cv2.ellipse(a, (int(round(x - x0)), int(round(y - y0))), (max(1, int(round(r))), max(1, int(round(r * 0.28)))),
                            -35, 0, 360, 1.0, -1, cv2.LINE_AA)
            else:
                cv2.circle(a, (int(round(x - x0)), int(round(y - y0))), max(1, int(round(r))), 1.0, -1, cv2.LINE_AA)
        if hard < 0.98:           # мягкий край: чем мягче, тем шире размытие
            s = max(0.5, r0 * (1.0 - hard) * 0.55)
            k = int(s * 3) * 2 + 1
            a = cv2.GaussianBlur(a, (k, k), s)
            if tip != "air":
                a = np.clip(a * (1.0 + (1.0 - hard)), 0, 1)
        if tip == "air":
            a *= 0.35             # аэрограф: слабый слой за проход
        if tip == "chalk":        # мел: рваные края и пропуски по фактуре
            n = _noise(h, w, seed, max(1.0, r0 / 5.0)) * 0.6 + _noise(h, w, seed + 1, 1.0) * 0.4
            a *= np.clip((n - 0.25) * 2.2, 0, 1)
        elif tip == "grain":      # зерно: мелкие точки по всему мазку
            a *= (_noise(h, w, seed, 1.0) > 0.45).astype(np.float32) * 0.85 + 0.15
    if op.get("grain") and tip not in ("grain",):
        a *= 0.55 + 0.45 * _noise(h, w, seed + 7, 1.2)
    if pr_alpha and dense:
        pm = float(np.mean([d[2] for d in dense]))
        a *= max(0.1, min(1.0, pm))
    return np.clip(a, 0, 1), (y0, y1, x0, x1)


def clip_to(a: np.ndarray, box, sel: np.ndarray | None) -> np.ndarray:
    if sel is None:
        return a
    y0, y1, x0, x1 = box
    return a * (sel[y0:y1, x0:x1].astype(np.float32) / 255.0)


# ------------------------------------------------------------------ по чистой странице
def retouch(bg: np.ndarray, orig: np.ndarray, cleaned: np.ndarray | None, op: dict, sel=None) -> None:
    """Инструменты по чистой странице (bg меняется на месте)."""
    t = op.get("t")
    a, box = stroke_alpha(bg.shape, op)
    if a is None:
        return
    a = clip_to(a, box, sel)
    if not a.any():
        return
    y0, y1, x0, x1 = box
    cur = bg[y0:y1, x0:x1].astype(np.float32)
    k = max(0.02, min(1.0, float(op.get("str", 50)) / 100.0))
    A = a[..., None]
    if t == "recl":                      # вернуть то, что сделала автоматическая чистка
        if cleaned is None:
            return
        new = cleaned[y0:y1, x0:x1].astype(np.float32)
        out = cur * (1 - A) + new * A
    elif t == "stamp":                   # штамп: копия из места-источника со сдвигом
        dx, dy = (float(v) for v in (op.get("off") or [0, 0])[:2])
        src = cv2.warpAffine(bg, np.float32([[1, 0, -x0 - dx], [0, 1, -y0 - dy]]), (x1 - x0, y1 - y0),
                             flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT)
        out = cur * (1 - A) + src.astype(np.float32) * A
    elif t in ("blur", "sharp"):
        s = 0.6 + k * 4.0
        kk = int(s * 3) * 2 + 1
        bl = cv2.GaussianBlur(cur, (kk, kk), s)
        new = bl if t == "blur" else np.clip(cur + (cur - bl) * (0.6 + k * 1.6), 0, 255)
        out = cur * (1 - A) + new * A
    elif t in ("dodge", "burn"):        # как в фотошопе: диапазон (тени, средние тона, света) и экспонир
        e = 0.08 + k * 0.6
        lum = (cur[..., 0] * 0.299 + cur[..., 1] * 0.587 + cur[..., 2] * 0.114)[..., None] / 255.0
        rng = op.get("rng", "mid")
        w = (1.0 - lum) ** 2 if rng == "shadows" else (lum ** 2 if rng == "high" else 1.0 - (2.0 * lum - 1.0) ** 2)
        new = cur + (255.0 - cur) * e * w if t == "dodge" else cur * (1.0 - e * w)
        out = cur * (1 - A) + new * A
    elif t == "smudge":                  # палец: тянем цвет вдоль мазка
        pts = [(float(p[0]), float(p[1])) for p in (op.get("pts") or [])[:4000]]
        r = max(1, int(round(float(op.get("r", 10)))))
        work = bg.astype(np.float32)
        H, W = bg.shape[:2]
        carry = None
        prev = None
        for (x, y) in pts:
            if prev is not None and math.hypot(x - prev[0], y - prev[1]) < max(1.0, r * 0.15):
                continue
            prev = (x, y)
            cx, cy = int(round(x)), int(round(y))
            px0, py0, px1, py1 = cx - r, cy - r, cx + r + 1, cy + r + 1
            if px0 < 0 or py0 < 0 or px1 > W or py1 > H:
                continue
            here = work[py0:py1, px0:px1]
            wa = a[py0 - y0:py1 - y0, px0 - x0:px1 - x0][..., None]
            if carry is None:
                carry = here.copy()
                continue
            mixed = here * (1 - wa * k) + carry * (wa * k)
            work[py0:py1, px0:px1] = mixed
            carry = carry * (1 - k * 0.35) + here * (k * 0.35)
        bg[:] = np.clip(work, 0, 255).astype(np.uint8)
        return
    else:
        return
    bg[y0:y1, x0:x1] = np.clip(out, 0, 255).astype(np.uint8)


# ------------------------------------------------------------------ слой кистей (RGBA на всю страницу)
def paint(layer: np.ndarray, op: dict, sel=None, mask_of=None) -> None:
    """Операция слоя кистей. layer — RGBA uint8 на всю страницу, меняется на месте (считаем только в нужном куске)."""
    t = op.get("t")
    H, W = layer.shape[:2]
    opac = max(0.0, min(1.0, float(op.get("op", 100)) / 100.0))
    if t == "paint":
        a, box = stroke_alpha(layer.shape, op)
        if a is None:
            return
        a = clip_to(a, box, sel) * opac
        y0, y1, x0, x1 = box
        L = layer[y0:y1, x0:x1].astype(np.float32) / 255.0
        if op.get("erase"):
            L[..., 3] *= (1.0 - a)
        else:
            _over(L, _hex(op.get("c")) / 255.0, a)
        layer[y0:y1, x0:x1] = to_rgba8(L)
        return
    if t == "fillm":                     # заливка готовой областью (маска сохранена файлом)
        m = mask_of(op.get("maskf")) if mask_of else None
        if m is None:
            return
        a = (m.astype(np.float32) / 255.0) * opac
    elif t == "grad":
        a = np.full((H, W), opac, np.float32)
        m = mask_of(op.get("maskf")) if (mask_of and op.get("maskf")) else None
        if m is not None:
            a *= m.astype(np.float32) / 255.0
    else:
        return
    if sel is not None:
        a *= sel.astype(np.float32) / 255.0
    ys, xs = np.nonzero(a > 0.001)
    if not len(ys):
        return
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    a = a[y0:y1, x0:x1]
    L = layer[y0:y1, x0:x1].astype(np.float32) / 255.0
    if t == "fillm":
        if op.get("erase"):              # Delete по выделению: стереть краску
            L[..., 3] *= (1.0 - a)
        else:
            _over(L, _hex(op.get("c")) / 255.0, a)
    else:
        ax, ay = (float(v) for v in op["a"][:2])
        bx, by = (float(v) for v in op["b"][:2])
        yy, xx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        dx, dy = bx - ax, by - ay
        ll = max(1.0, math.hypot(dx, dy))
        kind = op.get("kind")
        if kind == "radial":
            tt = np.hypot(xx - ax, yy - ay) / ll
        elif kind == "angle":            # угловой: по кругу от направления линии
            tt = ((np.arctan2(yy - ay, xx - ax) - math.atan2(dy, dx)) % (2 * math.pi)) / (2 * math.pi)
        elif kind == "reflected":        # зеркальный: в обе стороны от начала
            tt = np.abs((xx - ax) * dx + (yy - ay) * dy) / (ll * ll)
        elif kind == "diamond":          # ромбовидный
            ux, uy = dx / ll, dy / ll
            tt = (np.abs((xx - ax) * ux + (yy - ay) * uy) + np.abs(-(xx - ax) * uy + (yy - ay) * ux)) / ll
        else:
            tt = ((xx - ax) * dx + (yy - ay) * dy) / (ll * ll)
        tt = np.clip(tt, 0, 1)
        if op.get("rev"):
            tt = 1.0 - tt
        tt = tt[..., None]
        c1, c2 = _hex(op.get("c1")) / 255.0, _hex(op.get("c2")) / 255.0
        rgb = c1 * (1 - tt) + c2 * tt
        if op.get("fade"):               # во второй цвет — прозрачность (как «основной → прозрачный»)
            a = a * (1.0 - tt[..., 0])
        _over_rgb(L, rgb, a)
    layer[y0:y1, x0:x1] = to_rgba8(L)


def _over(L: np.ndarray, col: np.ndarray, a: np.ndarray) -> None:
    ab = L[..., 3]
    out_a = a + ab * (1 - a)
    nz = out_a > 1e-6
    for c in range(3):
        L[..., c] = np.where(nz, (col[c] * a + L[..., c] * ab * (1 - a)) / np.maximum(out_a, 1e-6), L[..., c])
    L[..., 3] = out_a


def _over_rgb(L: np.ndarray, rgb: np.ndarray, a: np.ndarray) -> None:
    ab = L[..., 3]
    out_a = a + ab * (1 - a)
    d = np.maximum(out_a, 1e-6)
    for c in range(3):
        L[..., c] = np.where(out_a > 1e-6, (rgb[..., c] * a + L[..., c] * ab * (1 - a)) / d, L[..., c])
    L[..., 3] = out_a


def to_rgba8(layer: np.ndarray) -> np.ndarray:
    return np.clip(layer * 255.0 + 0.5, 0, 255).astype(np.uint8)


# ------------------------------------------------------------------ заливка по цвету и волшебная палочка
def region(img: np.ndarray, x: int, y: int, tol: int, contig: bool = True, aa: bool = True) -> np.ndarray:
    """Область похожего цвета от точки (x, y) → маска 0…255 (как заливка и волшебная палочка в фотошопе)."""
    H, W = img.shape[:2]
    x, y = max(0, min(W - 1, int(x))), max(0, min(H - 1, int(y)))
    rgb = img[..., :3].astype(np.int16)
    seed = rgb[y, x]
    tol = max(0, min(255, int(tol)))
    dist = np.abs(rgb - seed).max(axis=2)
    m = (dist <= tol).astype(np.uint8)
    if contig:
        n, lab = cv2.connectedComponents(m, connectivity=4)
        m = (lab == lab[y, x]).astype(np.uint8)
    m = m * 255
    if aa:                               # сглаживание: мягкий край в один-два пикселя
        edge = cv2.dilate(m, np.ones((3, 3), np.uint8))
        soft = np.clip(255.0 - (dist.astype(np.float32) - tol) * 255.0 / max(8.0, tol * 0.5 + 8), 0, 255)
        m = np.where((edge > 0) & (m == 0), soft, m).astype(np.uint8)
    return m


def lasso(shape, polys: list) -> np.ndarray:
    H, W = shape[:2]
    m = np.zeros((H, W), np.uint8)
    pp = [np.array([[int(round(float(x))), int(round(float(y)))] for x, y in p[:6000]], np.int32) for p in polys if len(p) >= 3]
    if pp:
        cv2.fillPoly(m, pp, 255, cv2.LINE_AA)
    return m


def grow(m: np.ndarray, px: int) -> np.ndarray:
    if not px:
        return m
    k = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * abs(px) + 1, 2 * abs(px) + 1))
    return cv2.dilate(m, k) if px > 0 else cv2.erode(m, k)


def outline(m: np.ndarray, max_pts: int = 6000) -> list:
    """Контуры выделения для «бегущих муравьёв» в окне."""
    cs, _ = cv2.findContours((m > 127).astype(np.uint8), cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
    out, total = [], 0
    for c in sorted(cs, key=cv2.contourArea, reverse=True):
        if len(c) < 3:
            continue
        eps = 0.6 if len(c) < 400 else 1.2
        c = cv2.approxPolyDP(c, eps, True)
        pts = [[int(p[0][0]), int(p[0][1])] for p in c]
        total += len(pts)
        if total > max_pts:
            break
        out.append(pts)
    return out


def save_mask(folder: Path, m: np.ndarray) -> str:
    h = hashlib.md5(m.tobytes() + str(m.shape).encode()).hexdigest()[:16]
    folder.mkdir(parents=True, exist_ok=True)
    f = folder / f"{h}.png"
    if not f.is_file():
        Image.fromarray(m, "L").save(f, compress_level=3)
    return h


_MC: dict = {}


def load_mask(folder: Path, h: str) -> np.ndarray | None:
    if not h or not all(c in "0123456789abcdef" for c in h):
        return None
    if h not in _MC:
        f = folder / f"{h}.png"
        if not f.is_file():
            return None
        if len(_MC) > 30:
            _MC.clear()
        _MC[h] = np.asarray(Image.open(f).convert("L")).copy()
    return _MC[h]
