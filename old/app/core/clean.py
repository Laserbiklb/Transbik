"""Чистка текста: простая заливка для ровных пузырей и вставка результата Qwen только там, где был текст."""
from __future__ import annotations

import cv2
import numpy as np

from . import analyze


def expand(b: dict, pad: int, W: int, H: int) -> tuple[int, int, int, int]:
    x0 = max(0, b["x"] - pad)
    y0 = max(0, b["y"] - pad)
    x1 = min(W, b["x"] + b["w"] + pad)
    y1 = min(H, b["y"] + b["h"] + pad)
    return x0, y0, x1, y1


def cell_mask(shape: tuple[int, int], x0: int, y0: int, b: dict, others: list[dict]) -> np.ndarray:
    """«Своя территория» блока внутри куска картинки: точки, которые ближе к его рамке, чем к рамке
    любого другого блока текста. Так в сдвоенном пузыре каждому тексту достаётся своя половина."""
    h, w = shape

    def dist_to(r: dict) -> np.ndarray | None:
        m = np.ones((h, w), np.uint8)
        ax0, ay0 = max(0, r["x"] - x0), max(0, r["y"] - y0)
        ax1, ay1 = min(w, r["x"] + r["w"] - x0), min(h, r["y"] + r["h"] - y0)
        # рамка может лежать за пределами куска — тогда считаем расстояние до её ближайшего края грубо
        if ax1 <= ax0 or ay1 <= ay0:
            xx = np.arange(w, dtype=np.float32)[None, :]          # строка и столбец вместо двух полных сеток
            yy = np.arange(h, dtype=np.float32)[:, None]
            dx = np.maximum(np.maximum(r["x"] - x0 - xx, xx - (r["x"] + r["w"] - x0)), 0)
            dy = np.maximum(np.maximum(r["y"] - y0 - yy, yy - (r["y"] + r["h"] - y0)), 0)
            return np.sqrt(dx * dx + dy * dy)
        m[ay0:ay1, ax0:ax1] = 0
        return cv2.distanceTransform(m, cv2.DIST_L2, 3)

    own = dist_to(b)
    cell = np.ones((h, w), bool)
    for o in others or []:
        # далёкие блоки на делёж не влияют
        if o["x"] > x0 + w + 2 * w or o["x"] + o["w"] < x0 - 2 * w or o["y"] > y0 + h + 2 * h or o["y"] + o["h"] < y0 - 2 * h:
            continue
        cell &= own <= dist_to(o)
    return cell


_BW_CACHE: dict = {"arr": None, "res": {}}


def bubble_window(cleaned: np.ndarray, b: dict, pad: int) -> tuple[int, int, int, int]:
    """То же, что _bubble_window, но один и тот же пузырь на той же картинке второй раз не считается.
    Помним только последнюю картинку, чтобы не держать в памяти старые страницы."""
    if _BW_CACHE["arr"] is not cleaned:
        _BW_CACHE["arr"], _BW_CACHE["res"] = cleaned, {}
    key = (b["x"], b["y"], b["w"], b["h"], int(pad))
    res = _BW_CACHE["res"].get(key)
    if res is None:
        res = _bubble_window(cleaned, b, pad)
        _BW_CACHE["res"][key] = res
    return res


def _runs_at(fr: np.ndarray, x: int):
    """Для каждой строки маски: границы непрерывного свободного участка, в который попадает столбец x.
    → (есть ли участок, левый край, правый край). То же, что пройти строку по точкам влево и вправо от x,
    только сразу для всех строк."""
    H, W = fr.shape[:2]
    ok = fr[:, x].astype(bool)
    left = fr[:, :x + 1][:, ::-1]
    kl = np.where(left.all(axis=1), x + 1, np.argmin(left, axis=1))
    right = fr[:, x:]
    kr = np.where(right.all(axis=1), W - x, np.argmin(right, axis=1))
    return ok, x - kl + 1, x + kr - 1


def _bubble_window(cleaned: np.ndarray, b: dict, pad: int) -> tuple[int, int, int, int]:
    """Кусок страницы, в который пузырь попадает целиком (а не только место вокруг текста).

    От середины блока заливаем фон пузыря; если заливка упёрлась в край окна — увеличиваем окно.
    Если пузырь не замкнут (текст на открытом фоне) — остаётся обычный запас вокруг блока.
    """
    H, W = cleaned.shape[:2]
    base = expand(b, pad, W, H)
    cx, cy = b["x"] + b["w"] // 2, b["y"] + b["h"] // 2
    bg = None
    for mult in (3.0, 6.0, 10.0):          # пузырь бывает намного больше самого текста — окно растёт по шагам
        big = int(mult * max(b["w"], b["h"])) + pad
        x0, y0, x1, y1 = expand(b, big, W, H)
        crop = np.ascontiguousarray(cleaned[y0:y1, x0:x1, :3])
        bx0, by0 = max(0, b["x"] - x0), max(0, b["y"] - y0)
        if bg is None:
            inner = crop[by0:by0 + b["h"], bx0:bx0 + b["w"]].reshape(-1, 3).astype(np.float32)
            if inner.size == 0:
                return base
            bg = np.median(inner, axis=0)
        d = crop.astype(np.float32)
        d -= bg
        d *= d
        ok = (d.sum(axis=-1) < 1600).astype(np.uint8)          # то же, что расстояние цвета < 40, без корня
        ok[by0:by0 + b["h"], bx0:bx0 + b["w"]] = 1      # сам текст (и его следы) — тоже место пузыря
        ok = cv2.morphologyEx(ok, cv2.MORPH_CLOSE, np.ones((3, 3), np.uint8))
        n, lab = cv2.connectedComponents(ok, connectivity=4)
        k = lab[min(lab.shape[0] - 1, cy - y0), min(lab.shape[1] - 1, cx - x0)]
        if k == 0:
            return base
        ys, xs = np.nonzero(lab == k)
        rx0, ry0, rx1, ry1 = int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1
        h, w = lab.shape
        if (rx1 - rx0) * (ry1 - ry0) > 0.45 * W * H:
            return base                     # это не пузырь, а открытый фон страницы
        # упёрлись в край окна (не в край страницы) — пробуем окно побольше
        if (rx0 == 0 and x0 > 0) or (ry0 == 0 and y0 > 0) or (rx1 == w and x1 < W) or (ry1 == h and y1 < H):
            continue
        m = 8
        return (min(base[0], max(0, x0 + rx0 - m)), min(base[1], max(0, y0 + ry0 - m)),
                max(base[2], min(W, x0 + rx1 + m)), max(base[3], min(H, y0 + ry1 + m)))
    return base                             # пузырь не замкнут


def _best_rect(fr: np.ndarray, px: int, py: int, avoid: list[tuple[int, int]]):
    """Самый большой прямоугольник внутри свободного места, в котором лежит точка (px, py)
    и не лежит ни одна из точек avoid. Возвращает (x0, y0, x1, y1) или None."""
    h, w = fr.shape
    if not (0 <= px < w and 0 <= py < h) or not fr[py, px]:
        return None
    col = fr[:, px]
    t = py
    while t > 0 and col[t - 1]:
        t -= 1
    bt = py
    while bt < h - 1 and col[bt + 1]:
        bt += 1
    L = np.zeros(h, np.int32)
    R = np.zeros(h, np.int32)
    _, L[t:bt + 1], R[t:bt + 1] = _runs_at(fr[t:bt + 1], px)
    up = np.arange(py, t - 1, -1)          # верхняя граница: от точки вверх
    dn = np.arange(py, bt + 1)             # нижняя граница: от точки вниз
    Lu, Ru = np.maximum.accumulate(L[up]), np.minimum.accumulate(R[up])
    Ld, Rd = np.maximum.accumulate(L[dn]), np.minimum.accumulate(R[dn])
    LL = np.maximum(Lu[:, None], Ld[None, :])
    RR = np.minimum(Ru[:, None], Rd[None, :])
    area = (RR - LL + 1).astype(np.float64) * (dn[None, :] - up[:, None] + 1)
    for qx, qy in avoid:
        inside = (up[:, None] <= qy) & (qy <= dn[None, :]) & (LL <= qx) & (qx <= RR)
        area[inside] = -1
    i, j = np.unravel_index(int(area.argmax()), area.shape)
    if area[i, j] <= 0:
        return None
    return int(LL[i, j]), int(up[i]), int(RR[i, j]) + 1, int(dn[j]) + 1


def split_shared(free: np.ndarray, x0: int, y0: int, b: dict, others: list[dict]):
    """Делит общий пузырь (два слитых овала, две наложенные рамки) между блоками текста.

    Для каждого блока находим «его» часть — самый большой прямоугольник внутри пузыря, в котором стоит
    этот блок и не стоит другой. Остальное место достаётся тому, чья часть ближе.
    Возвращает (маска своей части, [возможные центры для текста]) или None, если разделить не вышло.
    """
    fr_full = free > 0
    H, W = fr_full.shape
    k = max(1.0, max(H, W) / 220.0)                     # считаем на уменьшенной копии — так быстрее
    sw, sh = max(8, int(round(W / k))), max(8, int(round(H / k)))
    fr = cv2.resize(fr_full.astype(np.uint8), (sw, sh), interpolation=cv2.INTER_NEAREST) > 0
    kx, ky = W / sw, H / sh

    def centre(r: dict) -> tuple[int, int]:
        return (int((r["x"] + r["w"] / 2 - x0) / kx), int((r["y"] + r["h"] / 2 - y0) / ky))

    def inside(p) -> bool:
        return 0 <= p[0] < sw and 0 <= p[1] < sh and bool(fr[p[1], p[0]])

    pts = [centre(b)] + [centre(o) for o in others]
    if not inside(pts[0]):
        return None
    pts = [pts[0]] + [p for p in pts[1:] if inside(p)]
    if len(pts) < 2:
        return None
    rects = []
    for i, p in enumerate(pts):
        r = _best_rect(fr, p[0], p[1], [q for j, q in enumerate(pts) if j != i])
        if r is None:
            return None
        rects.append(r)
    # ядро каждой части: её прямоугольник без того, что попало в чужие прямоугольники
    cores = []
    for i, r in enumerate(rects):
        m = np.zeros((sh, sw), bool)
        m[r[1]:r[3], r[0]:r[2]] = True
        for j, q in enumerate(rects):
            if j != i:
                m[q[1]:q[3], q[0]:q[2]] = False
        if not m.any():
            return None
        cores.append(m)
    dist = [cv2.distanceTransform((~m).astype(np.uint8), cv2.DIST_L2, 5) for m in cores]
    mine = fr.copy()
    for d in dist[1:]:
        mine &= dist[0] <= d
    if not mine[pts[0][1], pts[0][0]]:
        return None
    n, lab = cv2.connectedComponents(mine.astype(np.uint8), connectivity=4)
    mine = lab == lab[pts[0][1], pts[0][0]]
    cands = []
    r0 = rects[0]
    c0 = ((r0[0] + r0[2]) / 2.0, (r0[1] + r0[3]) / 2.0)
    if mine[int(c0[1]), int(c0[0])]:
        cands.append((c0[0] * kx, c0[1] * ky))
    r1 = _best_rect(mine, pts[0][0], pts[0][1], [])
    if r1 is not None:
        cands.append(((r1[0] + r1[2]) / 2.0 * kx, (r1[1] + r1[3]) / 2.0 * ky))
    if not cands:
        return None
    big = cv2.resize(mine.astype(np.uint8), (W, H), interpolation=cv2.INTER_NEAREST) > 0
    return big & fr_full, cands


def _enclosed(mask: np.ndarray) -> np.ndarray:
    """Всё, что целиком окружено областью mask (её «дырки»)."""
    h, w = mask.shape
    inv = np.ones((h + 2, w + 2), np.uint8)
    inv[1:-1, 1:-1] = (mask == 0).astype(np.uint8)
    ff = np.zeros((h + 4, w + 4), np.uint8)
    cv2.floodFill(inv, ff, (0, 0), 2)          # снаружи заливаем двойкой; единицы остаются только в дырках
    return inv[1:-1, 1:-1] == 1


def _plan(page: np.ndarray, b: dict):
    """Проверить, что текст лежит на ровном одноцветном фоне (пузырь, плашка), и найти буквы.

    Буквы в пузыре — это всё, что со всех сторон окружено его фоном: сам текст, знаки,
    выделенные слова рядом, даже если рамка поиска их не захватила. Контур пузыря и рисунок,
    который заходит в пузырь снаружи, фоном не окружены — их не трогаем.

    Возвращает (цвет фона, буквы, x0, y0, отличие от фона, рисунок, всё окружённое) или None.
    """
    H, W = page.shape[:2]
    bw, bh = b["w"], b["h"]
    pad = int(max(6, 0.14 * min(bw, bh)))
    bubble = b.get("cls") == "text_bubble"
    reach = int(max(pad, 0.5 * min(bw, bh))) if bubble else pad
    x0, y0, x1, y1 = expand(b, reach, W, H)
    crop = page[y0:y1, x0:x1]
    h, w = crop.shape[:2]
    if h < 8 or w < 8:
        return None
    ix0, iy0 = b["x"] - x0, b["y"] - y0
    inner = crop[iy0:iy0 + bh, ix0:ix0 + bw]
    if inner.size == 0:
        return None
    # цвет фона — самый частый цвет внутри рамки блока
    q = (inner >> 3).astype(np.int32)
    keys = (q[..., 0] << 10) | (q[..., 1] << 5) | q[..., 2]
    vals, counts = np.unique(keys, return_counts=True)
    top = int(vals[counts.argmax()])
    center = np.array([(top >> 10) & 31, (top >> 5) & 31, top & 31], np.float32) * 8 + 4
    inf = inner.astype(np.float32)
    near = np.sqrt(((inf - center) ** 2).sum(axis=-1)) < 26
    if near.mean() < 0.4:
        return None
    bg = np.median(inf[near], axis=0)
    dist = np.sqrt(((crop.astype(np.float32) - bg) ** 2).sum(axis=-1))
    # фон пузыря: связная область цвета фона, которая занимает рамку блока
    n, lab = cv2.connectedComponents((dist < 26).astype(np.uint8), connectivity=4)
    ids, cnt = np.unique(lab[iy0:iy0 + bh, ix0:ix0 + bw], return_counts=True)
    pairs = [(c, i) for i, c in zip(ids, cnt) if i != 0]
    if not pairs:
        return None
    c_main, main = max(pairs)
    if c_main < 0.45 * bw * bh:
        return None
    interior = lab == main
    enclosed = _enclosed(interior.astype(np.uint8))
    if b.get("others"):                         # чужие блоки текста и их половину пузыря не трогаем
        enclosed &= cell_mask((h, w), x0, y0, b, b["others"])
    fg_all = dist > 30
    core = (enclosed & fg_all).astype(np.uint8)
    # (кусок вокруг рамки ограничен, поэтому берём всё окружённое фоном в нём: это текст этого блока
    #  и соседние строки, которые рамка поиска не захватила)
    area = float(core[iy0:iy0 + bh, ix0:ix0 + bw].mean())
    if area < 0.02 or area > 0.45:
        return None
    # в середине блока почти всё «не фоновое» должно быть буквами; если буквы срослись
    # с рисунком или фон неровный — это работа для Qwen
    my, mx = int(bh * 0.14), int(bw * 0.14)
    c_all = float(fg_all[iy0 + my:iy0 + bh - my, ix0 + mx:ix0 + bw - mx].sum())
    c_in = float(core[iy0 + my:iy0 + bh - my, ix0 + mx:ix0 + bw - mx].sum())
    if c_all > 0 and c_in / c_all < 0.85:
        return None
    if not bubble:
        # текст без пузыря: заливкой стираем только мелкий текст на ровном фоне.
        # Крупные буквы и буквы, слившиеся с рисунком, оставляем Qwen — заливка испортит рисунок.
        n3, _, st3, _ = cv2.connectedComponentsWithStats(core, connectivity=8)
        areas = st3[1:, cv2.CC_STAT_AREA]
        if len(areas) < 6 or float(areas.max()) > 0.04 * bw * bh:
            return None
    keep_art = (fg_all & ~enclosed).astype(np.uint8)
    return bg, core, x0, y0, dist, keep_art, enclosed


def is_simple(page: np.ndarray, b: dict) -> bool:
    return _plan(page, b) is not None


def fast_fill(page: np.ndarray, out: np.ndarray, b: dict) -> bool:
    """Закрасить буквы цветом фона. page — оригинал, out — куда писать. True, если получилось.

    В b["ebox"] записывается рамка всего стёртого текста (она бывает больше найденной).
    """
    plan = _plan(page, b)
    if plan is None:
        return False
    bg, core, x0, y0, dist, keep_art, enclosed = plan
    # вместе с буквой стираем её размытый край (на сжатых и увеличенных сканах он широкий)
    near = cv2.dilate(core, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (13, 13)))
    halo = ((dist > 8) & (near > 0)).astype(np.uint8)
    fg = cv2.dilate(np.maximum(core, halo), np.ones((3, 3), np.uint8))
    fg[enclosed & (near > 0)] = 1
    # ...но контур пузыря и рисунок рядом с буквами не трогаем (вместе с их размытым краем)
    if keep_art.any():
        soft = (dist > 8).astype(np.uint8)
        n3, lab3 = cv2.connectedComponents(soft, connectivity=8)
        ids = np.unique(lab3[keep_art > 0])
        ids = ids[ids != 0]
        guard = np.isin(lab3, ids) | (keep_art > 0)
        own = cv2.dilate(core, np.ones((3, 3), np.uint8)) > 0
        near_art = cv2.dilate(keep_art, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (5, 5))) > 0
        guard &= ~(own & ~near_art)
        fg[guard] = 0
    region = out[y0:y0 + fg.shape[0], x0:x0 + fg.shape[1]]
    region[fg > 0] = np.clip(np.round(bg), 0, 255).astype(np.uint8)
    ys, xs = np.nonzero(core)
    if len(xs):
        ex0, ey0 = min(b["x"], x0 + int(xs.min())), min(b["y"], y0 + int(ys.min()))
        ex1, ey1 = max(b["x"] + b["w"], x0 + int(xs.max()) + 1), max(b["y"] + b["h"], y0 + int(ys.max()) + 1)
        b["ebox"] = [int(ex0), int(ey0), int(ex1 - ex0), int(ey1 - ey0)]
    return True


QWEN_RUN_SEC = 25.0        # примерно: сколько секунд Qwen тратит на любой запуск сверх самой картинки
QWEN_SEC_PER_MP = 195.0    # примерно: секунд на мегапиксель (по журналу: страница 1536² ≈ 8 мин на 4 ГБ)


def qwen_res(w: int, h: int, full: int) -> int:
    """Параметр resolution для куска: Qwen приводит картинку к площади resolution².
    Берём собственный размер куска, но не меньше 512² (на совсем маленьких картинках Qwen
    хуже держит рисунок) и не больше настройки для целой страницы."""
    r = int(round((w * h) ** 0.5 / 32.0)) * 32
    return int(max(512, min(int(full), r)))


def _qwen_cost(w: int, h: int, full: int) -> float:
    r = qwen_res(w, h, full)
    return QWEN_RUN_SEC + QWEN_SEC_PER_MP * r * r / 1e6


def qwen_crops(boxes: list[dict], W: int, H: int, full: int = 1536) -> list[tuple[int, int, int, int]] | None:
    """Куски страницы, которые надо отдать Qwen: каждая фраза с запасом вокруг для контекста.
    Куски, которые выгоднее стереть одним запуском, сливаются. None — дешевле стереть страницу целиком.

    Запас берётся с избытком: Qwen должен видеть рисунок вокруг букв, а склейка дальше всё равно
    берёт из результата только места самих букв."""
    rects = []
    for b in boxes:
        m = int(max(96, 0.6 * max(b["w"], b["h"])))
        rects.append([max(0, b["x"] - m), max(0, b["y"] - m), min(W, b["x"] + b["w"] + m), min(H, b["y"] + b["h"] + m)])

    def cost(r):
        return _qwen_cost(r[2] - r[0], r[3] - r[1], full)

    def union(p, q):
        return [min(p[0], q[0]), min(p[1], q[1]), max(p[2], q[2]), max(p[3], q[3])]

    while True:
        best = None
        for a in range(len(rects)):
            for c in range(a + 1, len(rects)):
                p, q = rects[a], rects[c]
                u = union(p, q)
                overlap = p[0] < q[2] and q[0] < p[2] and p[1] < q[3] and q[1] < p[3]
                gain = cost(p) + cost(q) - cost(u)
                if overlap or gain > 0:
                    g = float("inf") if overlap else gain
                    if best is None or g > best[0]:
                        best = (g, a, c, u)
        if best is None:
            break
        _, a, c, u = best
        rects[a] = u
        del rects[c]
    if not rects or sum(cost(r) for r in rects) >= _qwen_cost(W, H, full) * 0.9:
        return None
    return [(r[0], r[1], r[2] - r[0], r[3] - r[1]) for r in sorted(rects, key=lambda r: (r[1], r[0]))]


SHEET_GAP = 24


def _shelf(items: list[tuple[int, int, int]]) -> tuple[int, int, list]:
    """Разложить куски (номер, ширина, высота) полками слева направо так, чтобы лист вышел
    наименьшим и ближе к квадрату. Возвращает (W, H, [(номер, x, y)])."""
    ws = sorted((w for _, w, _h in items), reverse=True)
    cands = {ws[0]}
    acc = 0
    for w in ws:
        acc += w + (SHEET_GAP if acc else 0)
        cands.add(acc)
    area = sum((w + SHEET_GAP) * (h + SHEET_GAP) for _, w, h in items)
    cands.add(max(ws[0], int(area ** 0.5)))
    best = None
    for width in sorted(cands):
        W, H, pos = _shelf_at(items, width)
        asp = max(W, H) / max(1, min(W, H))
        score = (asp > 2.2, W * H, asp)          # слишком вытянутые листы Qwen обрабатывает хуже
        if best is None or score < best[0]:
            best = (score, (W, H, pos))
    return best[1]


def _shelf_at(items: list[tuple[int, int, int]], width: int) -> tuple[int, int, list]:
    pos, x, y, row_h = [], 0, 0, 0
    for idx, w, h in sorted(items, key=lambda t: -t[2]):
        if x and x + w > width:
            x, y, row_h = 0, y + row_h + SHEET_GAP, 0
        pos.append((idx, x, y))
        x += w + SHEET_GAP
        row_h = max(row_h, h)
    W = max(px + next(w for i_, w, _h in items if i_ == idx) for idx, px, _py in pos)
    H = y + row_h
    return W, H, pos


def pack_sheets(sizes: list[tuple[int, int, int]], full: int = 1536) -> list[dict]:
    """Сложить куски с разных страниц в общие листы для Qwen. sizes: (ширина, высота, resolution куска).
    Каждый кусок сначала приводится к тому размеру, который Qwen дал бы ему отдельно (маленькие
    увеличиваются до 512²), поэтому качество то же. Кусок кладётся в лист, только если так выходит
    быстрее, чем стирать его отдельно, и лист не больше целой страницы."""
    scaled = []
    for k, (w, h, r) in enumerate(sizes):
        s = r / max(1.0, (w * h) ** 0.5)
        scaled.append((k, max(1, round(w * s)), max(1, round(h * s))))

    def cost_px(W, H):
        return QWEN_RUN_SEC + QWEN_SEC_PER_MP * W * H / 1e6

    def alone(it):
        return cost_px(it[1], it[2])

    # сначала набиваем листы до размера целой страницы…
    sheets: list[list] = []
    for it in sorted(scaled, key=lambda t: -(t[1] * t[2])):
        for sh in sheets:
            W1, H1, _ = _shelf(sh + [it])
            if W1 * H1 <= full * full:
                sh.append(it)
                break
        else:
            sheets.append([it])
    # …потом из невыгодных листов вынимаем самые большие куски — они пойдут отдельно
    final: list[list] = []
    for sh in sheets:
        sh = sorted(sh, key=lambda t: -(t[1] * t[2]))
        while len(sh) > 1:
            W, H, _ = _shelf(sh)
            if cost_px(W, H) < sum(alone(t) for t in sh) - 5:
                break
            final.append([sh.pop(0)])
        final.append(sh)
    sheets = final
    out = []
    for sh in sheets:
        W, H, pos = _shelf(sh)
        dims = {k: (w, h) for k, w, h in sh}
        r = int(max(512, min(full, round((W * H) ** 0.5 / 32.0) * 32)))
        out.append({"W": W, "H": H, "r": r,
                    "items": [(k, x, y, dims[k][0], dims[k][1]) for k, x, y in pos]})
    return out


def fast_missed(orig: np.ndarray, out: np.ndarray, b: dict) -> bool:
    """Быстрая заливка пузыря стёрла не всё: в рамке остались буквы того же цвета, что стёртые.

    Так бывает, когда последняя строка сидит на контуре пузыря или вылезает за него. Тогда фразу
    надо отдать Qwen. Чёрные буквы легко спутать с чёрным контуром пузыря, поэтому для них проверка
    строже: только внутри рамки и с высоким порогом.
    """
    H, W = orig.shape[:2]

    def part(pad):
        x0, y0 = max(0, b["x"] - pad), max(0, b["y"] - pad)
        x1, y1 = min(W, b["x"] + b["w"] + pad), min(H, b["y"] + b["h"] + pad)
        o = orig[y0:y1, x0:x1].astype(np.int16)
        n = out[y0:y1, x0:x1].astype(np.int16)
        return o, n, np.abs(o - n).max(2) > 40

    o, n, ch = part(0)
    cnt = int(ch.sum())
    if cnt < 30:
        return False
    ink = np.median(o[ch], axis=0)
    bg = np.median(n[ch], axis=0)
    if np.abs(ink - bg).max() < 60:
        return False
    coloured = float(ink.max() - ink.min()) >= 60
    if coloured:                                           # остаток обычно торчит за край рамки
        o, n, ch = part(int(max(4, 0.08 * min(b["w"], b["h"]))))
    left = (np.abs(n - ink).max(2) < (60 if coloured else 45)) & ~ch
    left = cv2.morphologyEx(left.astype(np.uint8), cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    # рамку правил сам пользователь — значит, в ней точно только текст: проверяем строго
    return int(left.sum()) > max(25, (0.05 if (coloured or b.get("trust")) else 0.2) * cnt)


def _icons(orig, qwen, b, reach):
    """Сердечки, нотки и похожие значки рядом с текстом: Qwen стирает их вместе с буквами, а их надо оставить.

    Возвращает маску (на всю страницу) значков либо None. Значок — отдельное плотное пятнышко:
    либо другого цвета, чем буквы (розовое сердечко у чёрного текста), либо того же цвета, но
    заметно толще штриха букв (закрашенное сердечко у рукописного текста).
    """
    H, W = orig.shape[:2]
    X0, Y0, X1, Y1 = expand(b, reach, W, H)
    o = orig[Y0:Y1, X0:X1].astype(np.int16)
    q = qwen[Y0:Y1, X0:X1].astype(np.int16)
    diff = np.abs(o - q).max(2)
    d = diff > 30
    bx, by = b["x"] - X0, b["y"] - Y0
    inb = np.zeros(d.shape, bool)
    inb[max(0, by):by + b["h"], max(0, bx):bx + b["w"]] = True
    sel = d & inb
    if int(sel.sum()) < 40:
        return None
    strong = sel & (diff >= np.percentile(diff[sel], 50))
    sat = o.max(2) - o.min(2)
    if int((strong & (sat >= 60)).sum()) >= 0.3 * int(strong.sum()):
        strong &= sat >= 60
    ink = np.median(o[strong], axis=0)                 # цвет букв
    bg = np.median(q[sel], axis=0)
    if np.abs(ink - bg).max() < 60:
        return None
    near = cv2.dilate(d.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(bool)
    box_area = b["w"] * b["h"]
    res = np.zeros(d.shape, np.uint8)

    def compact(st, area):
        w, h = st[cv2.CC_STAT_WIDTH], st[cv2.CC_STAT_HEIGHT]
        return area >= 0.42 * w * h and 0.45 <= w / max(1, h) <= 2.2

    # 1) значки цвета букв: пятно толще штриха
    same = (np.abs(o - ink).max(2) < 60).astype(np.uint8)
    same = cv2.morphologyEx(same, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    n, lab, stats, _ = cv2.connectedComponentsWithStats(same, connectivity=8)
    dtm = cv2.distanceTransform(same, cv2.DIST_L2, 5)
    comps = []
    for k in range(1, n):
        area = int(stats[k, cv2.CC_STAT_AREA])
        if area < 12:
            continue
        m = lab == k
        if not (near & m).any():
            continue
        comps.append((k, area, float(dtm[m].max()), m))
    ink_in = dtm[inb & (same > 0)]
    if ink_in.size >= 40:
        t0 = max(1.0, float(np.percentile(ink_in, 90)))         # полутолщина штриха букв
        size = 0.45 * min(b["w"], b["h"])                       # значок меньше половины высоты рамки
        for k, area, t, m in comps:
            w, h = stats[k, cv2.CC_STAT_WIDTH], stats[k, cv2.CC_STAT_HEIGHT]
            fill = area / float(w * h)
            # точка восклицательного знака тоже плотная, но маленькая: значок заметно больше штриха
            if area < 12 * t0 * t0 or area > 0.12 * box_area or max(w, h) > size or not 0.45 <= w / max(1, h) <= 2.2:
                continue
            # у мелкого почерка «е» и «о» бывают залиты целиком — такие пятнышки тоньше 6 пикселей не берём
            if t >= 3.0 and ((fill >= 0.5 and t >= 1.45 * t0) or (fill >= 0.62 and t >= 1.05 * t0)):
                res[m] = 1
    # 2) значки другого цвета: яркое цветное пятнышко при тёмных или иначе окрашенных буквах
    other = ((sat >= 70) & (np.abs(o - ink).max(2) >= 70) & (np.abs(o - bg).max(2) >= 50)).astype(np.uint8)
    other = cv2.morphologyEx(other, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    n, lab, stats, _ = cv2.connectedComponentsWithStats(other, connectivity=8)
    for k in range(1, n):
        area = int(stats[k, cv2.CC_STAT_AREA])
        if 20 <= area <= 0.12 * box_area and compact(stats[k], area):
            m = lab == k
            # Qwen его действительно стёр (иначе и трогать нечего)
            if int((m & d).sum()) >= 0.3 * area:
                res[m] = 1
    if not res.any():
        return None
    full = np.zeros((H, W), np.uint8)
    full[Y0:Y1, X0:X1] = cv2.dilate(res, np.ones((5, 5), np.uint8))   # с запасом на сглаженный край и обводку
    return full


def _foreign_strokes(orig, qwen, b, boxes, others, join, reach):
    """Чужая надпись рядом с рамкой: маска (на всю страницу) того, что стирать нельзя, либо None.

    Qwen стирает весь текст вокруг, а рамка мелкой подписи часто задевает крупный звук по соседству.
    Смотрим шире рамки и находим толстые штрихи, которые к этой фразе не относятся.
    """
    H, W = orig.shape[:2]
    X0, Y0, X1, Y1 = expand(b, reach, W, H)
    d = (analyze.tolerant_diff(orig[Y0:Y1, X0:X1], qwen[Y0:Y1, X0:X1]) > 30).astype(np.uint8)
    d = cv2.morphologyEx(d, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    for o in (list(boxes) + list(others or [])):
        if o is b:
            continue
        d[max(0, o["y"] - Y0):max(0, o["y"] + o["h"] - Y0), max(0, o["x"] - X0):max(0, o["x"] + o["w"] - X0)] = 0
    bx0, by0 = b["x"] - X0, b["y"] - Y0
    ys, xs = slice(max(0, by0), by0 + b["h"]), slice(max(0, bx0), bx0 + b["w"])
    dtm = cv2.distanceTransform(d, cv2.DIST_L2, 3)
    T = max(3.5, 0.06 * min(b["w"], b["h"]))
    core = (dtm >= T).astype(np.uint8)
    if not core.any():
        return None
    kk = int(2 * T + 3) | 1
    nc, clab = cv2.connectedComponents(cv2.dilate(core, np.ones((kk, kk), np.uint8)) & d, connectivity=8)
    fm = np.zeros_like(d)
    cand, mine, far = [], np.zeros_like(d), []
    for k in range(1, nc):
        blob = clab == k
        tot = int(blob.sum())
        ins = int(blob[ys, xs].sum())
        if tot >= 60 and ins < 0.35 * tot:
            cand.append(blob)
            if ins <= 0.02 * tot:
                far.append(blob)
        elif ins:
            mine[blob] = 1
    # буква целиком за рамкой своя, только если стоит вплотную к своим же толстым буквам
    # (звук шире рамки); если между ними зазор или мелкий мусор — это соседняя надпись
    todo, kj = list(far), np.ones((join, join), np.uint8)
    while todo and mine.any():
        near = cv2.dilate(mine, kj).astype(bool)
        hit = [q for q in todo if (near & q).any()]
        if not hit:
            break
        for q in hit:
            mine[q] = 1
        todo = [q for q in todo if all(q is not h for h in hit)]
    for q in todo:
        fm[q] = 1
    cand = [q for q in cand if not fm[q].any()]
    if cand:
        # чужим считаем только штрих заметно толще своих букв: у крупного звука, который сам
        # вылез за рамку, буквы одной толщины — его надо стирать целиком
        rest = d.astype(bool)
        for blob in cand:
            rest &= ~blob
        own_t = dtm[ys, xs][rest[ys, xs]]
        if own_t.size >= 30:
            lim = 1.8 * float(np.percentile(own_t, 95))
            for blob in cand:
                if float(dtm[blob].max()) >= lim:
                    fm[blob] = 1
    if not fm.any():
        return None
    # сужающиеся кончики тех же штрихов тоньше порога: доращиваем по стёртому месту —
    # вне рамки далеко, внутри рамки чуть-чуть (там к штриху могут прилегать свои буквы)
    inbox = np.zeros(d.shape, bool)
    inbox[ys, xs] = True
    k3 = np.ones((3, 3), np.uint8)
    n_in, n_out = int(5 * T), int(8 * T)
    for i in range(n_out):
        nxt = cv2.dilate(fm, k3) & d
        if i >= n_in:
            nxt[inbox] = fm[inbox]
        if (nxt == fm).all():
            break
        fm = nxt
    full = np.zeros((H, W), np.uint8)
    full[Y0:Y1, X0:X1] = cv2.dilate(fm, np.ones((5, 5), np.uint8))
    return full


def paste_regions(orig: np.ndarray, qwen: np.ndarray, boxes: list[dict], out: np.ndarray,
                  others: list[dict] | None = None) -> list[list[int]]:
    """Взять из картинки Qwen только области с текстом (с мягким краем).

    Если надпись выходит за рамку найденного блока (большие звуки), область расширяется
    по тому, что Qwen реально стёр рядом. Возвращает уточнённые рамки [x, y, w, h].
    """
    H, W = orig.shape[:2]
    if qwen.shape[:2] != (H, W):
        qwen = cv2.resize(qwen, (W, H), interpolation=cv2.INTER_LANCZOS4)
    mask = np.zeros((H, W), np.float32)
    protect = np.zeros((H, W), bool)          # чужие надписи: сюда чистка не заходит даже размытым краем
    eboxes: list[list[int]] = []
    for b in boxes:                              # сердечки и другие значки рядом с текстом оставляем как были
        ic = _icons(orig, qwen, b, int(max(12, 0.35 * max(b["w"], b["h"]))))
        if ic is not None:
            protect |= ic.astype(bool)
    for b in boxes:
        # расширяем область только для надписей поверх рисунка; текст в пузыре за рамку не выходит
        # (не дальше трети размера блока: штрихи и значки рядом со звуком должны остаться на рисунке)
        reach = int(max(b["w"], b["h"]) * 0.35) if b.get("grow", True) else 0
        if b.get("trust"):
            # рамку ставил или правил сам пользователь: за неё выходим совсем чуть-чуть
            reach = min(reach, int(max(6, 0.12 * min(b["w"], b["h"]))))
        X0, Y0, X1, Y1 = expand(b, reach, W, H)
        d = (analyze.tolerant_diff(orig[Y0:Y1, X0:X1], qwen[Y0:Y1, X0:X1]) > 30).astype(np.uint8)
        d = cv2.morphologyEx(d, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
        d[protect[Y0:Y1, X0:X1]] = 0
        for o in (list(boxes) + list(others or [])):  # чужие блоки не захватываем
            if o is b:
                continue
            d[max(0, o["y"] - Y0):max(0, o["y"] + o["h"] - Y0), max(0, o["x"] - X0):max(0, o["x"] + o["w"] - X0)] = 0
        join = int(min(25, max(7, min(b["w"], b["h"]) * 0.12))) | 1
        bx0, by0 = b["x"] - X0, b["y"] - Y0
        foreign = None
        if b.get("grow", True):
            foreign = _foreign_strokes(orig, qwen, b, boxes, others, join, max(reach, int(0.6 * max(b["w"], b["h"])), 40))
            if foreign is not None:
                foreign = np.ascontiguousarray(foreign[Y0:Y1, X0:X1])
                if foreign.any():
                    d = d & (1 - foreign)
                else:
                    foreign = None
        grown = cv2.dilate(d, np.ones((join, join), np.uint8))
        n, lab = cv2.connectedComponents(grown, connectivity=8)
        ids = set(np.unique(lab[by0:by0 + b["h"], bx0:bx0 + b["w"]]))
        ids.discard(0)
        pad = int(max(10, 0.15 * min(b["w"], b["h"])))
        x0, y0, x1, y1 = expand(b, pad, W, H)
        ex0, ey0, ex1, ey1 = b["x"], b["y"], b["x"] + b["w"], b["y"] + b["h"]
        if foreign is not None:
            # только свои буквы (с запасом на размытый край), чужие штрихи остаются как в оригинале
            own = np.isin(lab, list(ids)).astype(np.uint8) if ids else np.zeros_like(d)
            box_m = np.zeros_like(d)
            box_m[max(0, y0 - Y0):y1 - Y0, max(0, x0 - X0):x1 - X0] = 1
            own = own & box_m & (1 - cv2.dilate(foreign, np.ones((3, 3), np.uint8)))
            sub = mask[Y0:Y1, X0:X1]
            np.maximum(sub, own.astype(np.float32), out=sub)
            protect[Y0:Y1, X0:X1] |= foreign.astype(bool)
            if own.any():
                ys, xs = np.nonzero(own)
                ex0, ey0 = min(ex0, X0 + int(xs.min())), min(ey0, Y0 + int(ys.min()))
                ex1, ey1 = max(ex1, X0 + int(xs.max()) + 1), max(ey1, Y0 + int(ys.max()) + 1)
            eboxes.append([int(ex0), int(ey0), int(ex1 - ex0), int(ey1 - ey0)])
            continue
        mask[y0:y1, x0:x1] = 1.0
        if ids and reach > 0:
            comp = np.isin(lab, list(ids)).astype(np.uint8)
            # Стёртое пятно тянется за рамку. Если большая его часть лежит ВНЕ рамки — это не продолжение
            # нашей надписи, а соседняя (крупный звук рядом с мелким текстом): её не трогаем.
            inside = int(comp[max(0, by0):by0 + b["h"], max(0, bx0):bx0 + b["w"]].sum())
            if inside < 0.35 * int(comp.sum()):
                comp[:] = 0
        if ids and reach > 0 and comp.any():
            ys, xs = np.nonzero(comp)
            ex0, ey0 = min(ex0, X0 + int(xs.min())), min(ey0, Y0 + int(ys.min()))
            ex1, ey1 = max(ex1, X0 + int(xs.max()) + 1), max(ey1, Y0 + int(ys.max()) + 1)
            sub = mask[Y0:Y1, X0:X1]
            np.maximum(sub, comp.astype(np.float32), out=sub)
        eboxes.append([int(ex0), int(ey0), int(ex1 - ex0), int(ey1 - ey0)])
    if mask.max() > 0:
        hard = mask.copy()
        soft = cv2.GaussianBlur(cv2.dilate(mask, np.ones((9, 9), np.uint8)), (0, 0), 4)
        m = np.maximum(soft, hard)
        m[protect] = 0.0
        m = m[..., None]
        out[:] = np.clip(out.astype(np.float32) * (1 - m) + qwen.astype(np.float32) * m, 0, 255).astype(np.uint8)
    return eboxes


def free_map(cleaned_crop: np.ndarray, geom: dict, text_mask: np.ndarray | None = None) -> np.ndarray | None:
    """Свободное место пузыря: связная область цвета фона вокруг центра блока текста."""
    h, w = cleaned_crop.shape[:2]
    cx, cy = int(round(geom["cx"])), int(round(geom["cy"]))
    if not (0 <= cx < w and 0 <= cy < h):
        return None
    x0, x1 = max(0, int(geom["cx"] - geom["w"] / 2)), min(w, int(geom["cx"] + geom["w"] / 2) + 1)
    y0, y1 = max(0, int(geom["cy"] - geom["h"] / 2)), min(h, int(geom["cy"] + geom["h"] / 2) + 1)
    if x1 - x0 < 4 or y1 - y0 < 4:
        return None
    cf = cleaned_crop.astype(np.float32)
    bg = np.median(cf[y0:y1, x0:x1].reshape(-1, 3), axis=0)
    ok = (np.sqrt(((cf - bg) ** 2).sum(axis=-1)) < 40).astype(np.uint8)
    if text_mask is not None and text_mask.shape == ok.shape:
        # там, где стояли буквы, место свободно по определению (слабые следы букв не мешают)
        ok = np.maximum(ok, cv2.dilate((text_mask > 0).astype(np.uint8), np.ones((7, 7), np.uint8)))
    ok = cv2.morphologyEx(ok, cv2.MORPH_CLOSE, np.ones((3, 3), np.uint8))
    if ok[y0:y1, x0:x1].mean() < 0.95:
        return None
    n, lab = cv2.connectedComponents(ok, connectivity=4)
    ids, counts = np.unique(lab[y0:y1, x0:x1], return_counts=True)
    keep = [(c, i) for i, c in zip(ids, counts) if i != 0]
    if not keep:
        return None
    return lab == max(keep)[1]


def brush_mask(shape, op) -> np.ndarray:
    """Маска мазка кисти: ломаная линия заданной толщины (0/1)."""
    H, W = shape[:2]
    m = np.zeros((H, W), np.uint8)
    if op.get("poly"):            # «по объекту»: точный контур, найденный нейросетью
        polys = [np.array([[int(round(float(x))), int(round(float(y)))] for x, y in p], np.int32)
                 for p in op["poly"] if len(p) >= 3]
        if polys:
            cv2.fillPoly(m, polys, 1)
            g = int(op.get("grow", 2))
            if g > 0:                 # чуть шире контура: захватить сглаженный край букв
                m = cv2.dilate(m, np.ones((2 * g + 1, 2 * g + 1), np.uint8))
        return m
    r = int(max(1, min(300, round(float(op.get("r", 8))))))
    pts = [(int(round(float(x))), int(round(float(y)))) for x, y in (op.get("pts") or [])[:5000]]
    for a, b in zip(pts, pts[1:]):
        cv2.line(m, a, b, 1, thickness=2 * r, lineType=cv2.LINE_8)
    for a in pts:
        cv2.circle(m, a, r, 1, -1)
    return m


def apply_brush(bg: np.ndarray, orig: np.ndarray, op: dict, smart=None, cleaned=None, files=None) -> None:
    """Ручная правка чистой страницы кистью (меняет bg на месте).

    "orig"  — вернуть в этом месте исходную картинку (стёртое сердечко, кусок рисунка);
    "erase" — затереть остаток текста по соседним точкам;
    мастерская: штамп, палец, размытие, резкость, осветлить, затемнить, вернуть чистку (brushlib),
    "patch" — готовая заплатка (Qwen дорисовал выделение).
    files — откуда брать сохранённые маски и заплатки: files("mask"|"patch", имя).
    """
    from . import brushlib
    t = op.get("t")
    sel = files("mask", op["clipf"]) if (files and op.get("clipf")) else None
    if t in brushlib.RETOUCH:
        brushlib.retouch(bg, orig, cleaned, op, sel)
        return
    if t == "patch":
        mk = files("mask", op.get("maskf")) if files else None
        pt = files("patch", op.get("pf")) if files else None
        if mk is None or pt is None:
            return
        x0, y0 = (int(v) for v in op.get("box", [0, 0])[:2])
        h, w = pt.shape[:2]
        H, W = bg.shape[:2]
        h, w = min(h, H - y0), min(w, W - x0)
        if h <= 0 or w <= 0:
            return
        a = cv2.GaussianBlur(mk[y0:y0 + h, x0:x0 + w].astype(np.float32) / 255.0, (0, 0), 1.2)[..., None]
        bg[y0:y0 + h, x0:x0 + w] = np.clip(bg[y0:y0 + h, x0:x0 + w] * (1 - a) + pt[:h, :w, :3] * a, 0, 255).astype(np.uint8)
        return
    if op.get("tip") and t == "orig":
        # мастерская: «вернуть оригинал» с типом кисти, жёсткостью и нажимом
        a, box = brushlib.stroke_alpha(bg.shape, op)
        if a is None:
            return
        a = brushlib.clip_to(a, box, sel)[..., None]
        y0, y1, x0, x1 = box
        bg[y0:y1, x0:x1] = np.clip(bg[y0:y1, x0:x1] * (1 - a) + orig[y0:y1, x0:x1] * a, 0, 255).astype(np.uint8)
        return
    if op.get("maskf") and files:
        mk = files("mask", op["maskf"])
        m = (mk > 127).astype(np.uint8) if mk is not None else np.zeros(bg.shape[:2], np.uint8)
    elif op.get("tip"):
        a, box = brushlib.stroke_alpha(bg.shape, op)
        m = np.zeros(bg.shape[:2], np.uint8)
        if a is not None:
            y0_, y1_, x0_, x1_ = box
            m[y0_:y1_, x0_:x1_] = (a > 0.35).astype(np.uint8)
    else:
        m = brush_mask(bg.shape, op)
    if sel is not None:
        m = m & (sel > 127).astype(np.uint8)
    if not m.any():
        return
    ys, xs = np.nonzero(m)
    H, W = m.shape
    pad = 16
    y0, y1, x0, x1 = max(0, ys.min() - pad), min(H, ys.max() + pad + 1), max(0, xs.min() - pad), min(W, xs.max() + pad + 1)
    mm = m[y0:y1, x0:x1]
    if op.get("t") == "orig":
        a = cv2.GaussianBlur(mm.astype(np.float32), (0, 0), 1.0)[..., None]      # мягкий край, чтобы не было шва
        a = np.maximum(a, cv2.erode(mm, np.ones((3, 3), np.uint8)).astype(np.float32)[..., None])
        bg[y0:y1, x0:x1] = np.clip(bg[y0:y1, x0:x1] * (1 - a) + orig[y0:y1, x0:x1] * a, 0, 255).astype(np.uint8)
    elif smart is not None:
        # умная заливка LaMa: дорисовывает рисунок, а не размазывает соседние точки
        smart(bg, m, (y0, y1, x0, x1))
    else:
        bg[y0:y1, x0:x1] = cv2.inpaint(np.ascontiguousarray(bg[y0:y1, x0:x1]), mm, 5, cv2.INPAINT_TELEA)

