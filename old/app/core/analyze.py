"""Разбор оригинального текста: маска букв, строки, наклон, размер, цвета."""
from __future__ import annotations

import math

import cv2
import numpy as np


def border_pixels(crop: np.ndarray, t: int = 2) -> np.ndarray:
    return np.concatenate([crop[:t].reshape(-1, 3), crop[-t:].reshape(-1, 3),
                           crop[:, :t].reshape(-1, 3), crop[:, -t:].reshape(-1, 3)]).astype(np.float32)


def bg_info(crop: np.ndarray) -> tuple[np.ndarray, float]:
    """Цвет фона по краю блока и доля края, совпадающая с ним (1.0 = ровный фон)."""
    b = border_pixels(crop)
    bg = np.median(b, axis=0)
    dist = np.sqrt(((b - bg) ** 2).sum(axis=1))
    return bg, float((dist < 26).mean())


def rough_text_mask(crop: np.ndarray) -> np.ndarray:
    """Маска букв по самой картинке (для распознавания, до чистки)."""
    h, w = crop.shape[:2]
    if h < 6 or w < 6:
        return np.zeros((h, w), np.uint8)
    bg, uni = bg_info(crop)
    if uni > 0.8:
        dist = np.sqrt(((crop.astype(np.float32) - bg) ** 2).sum(axis=-1))
        m = (dist > 60).astype(np.uint8)
    else:
        gray = cv2.cvtColor(crop, cv2.COLOR_RGB2GRAY)
        _, m = cv2.threshold(gray, 0, 1, cv2.THRESH_BINARY + cv2.THRESH_OTSU)
        if m.mean() > 0.5:
            m = 1 - m
    return m.astype(np.uint8)


def _runs(flags: np.ndarray) -> list[tuple[int, int]]:
    out, start = [], None
    for i, v in enumerate(flags):
        if v and start is None:
            start = i
        elif not v and start is not None:
            out.append((start, i))
            start = None
    if start is not None:
        out.append((start, len(flags)))
    return out


def split_lines(mask: np.ndarray) -> list[tuple[int, int, int, int]]:
    """Строки текста: список (y0, y1, x0, x1)."""
    h, w = mask.shape[:2]
    if mask.sum() < 8:
        return []
    rows = mask.sum(axis=1)
    runs = _runs(rows > max(1, 0.02 * rows.max()))
    if not runs:
        return []
    heights = sorted(b - a for a, b in runs)
    med = heights[len(heights) // 2]
    big = [r for r in runs if (r[1] - r[0]) >= 0.5 * med] or runs
    med = float(np.median([b - a for a, b in big]))
    # слить точки над i, запятые, хвостики с ближайшей строкой
    merged: list[list[int]] = []
    for a, b in runs:
        if merged and (b - a) < 0.45 * med and (a - merged[-1][1]) < 0.35 * med:
            merged[-1][1] = b
        elif merged and (merged[-1][1] - merged[-1][0]) < 0.45 * med and (a - merged[-1][1]) < 0.35 * med:
            merged[-1][1] = b
        else:
            merged.append([a, b])
    lines = []
    for a, b in merged:
        if (b - a) < max(3, 0.3 * med):
            continue
        cols = np.flatnonzero(mask[a:b].sum(axis=0) > 0)
        if len(cols) == 0:
            continue
        lines.append((int(a), int(b), int(cols[0]), int(cols[-1]) + 1))
    if len(lines) > 1:  # строки-«мусор» (несколько случайных точек) не считаем
        mass = [float(mask[a:b].sum()) for a, b, _, _ in lines]
        top = max(mass)
        lines = [l for l, m in zip(lines, mass) if m >= 0.12 * top]
    return lines


def _rotate_mask(mask: np.ndarray, angle: float) -> np.ndarray:
    """Повернуть маску на angle градусов против часовой (с расширением холста)."""
    h, w = mask.shape[:2]
    d = int(math.ceil(math.hypot(h, w))) + 4
    canvas = np.zeros((d, d), np.uint8)
    oy, ox = (d - h) // 2, (d - w) // 2
    canvas[oy:oy + h, ox:ox + w] = mask
    M = cv2.getRotationMatrix2D((d / 2.0, d / 2.0), angle, 1.0)
    return cv2.warpAffine(canvas, M, (d, d), flags=cv2.INTER_NEAREST)


def estimate_angle(mask: np.ndarray, base: float = 0.0, span: int = 40) -> float:
    """Наклон текста в градусах против часовой стрелки (0 = ровно)."""
    if mask.sum() < 30:
        return base
    h, w = mask.shape[:2]
    s = 220.0 / max(h, w)
    small = cv2.resize(mask, (max(8, int(w * s)), max(8, int(h * s))), interpolation=cv2.INTER_AREA) if s < 1 else mask
    small = (small > 0).astype(np.uint8)

    def score(a: float) -> float:
        r = _rotate_mask(small, -a)
        p = r.sum(axis=1).astype(np.float64)
        return float((p ** 2).sum())

    best_a, best_s = base, score(base)
    s0 = best_s
    for a in range(int(base) - span, int(base) + span + 1, 4):
        sc = score(a)
        if sc > best_s:
            best_a, best_s = float(a), sc
    for a in np.arange(best_a - 3, best_a + 3.01, 1.0):
        sc = score(float(a))
        if sc > best_s:
            best_a, best_s = float(a), sc
    if best_s < s0 * 1.12 or abs(best_a - base) < 3:
        return base
    return best_a


def tolerant_diff(orig: np.ndarray, clean: np.ndarray, win: int = 7) -> np.ndarray:
    """Насколько пиксель оригинала выходит за диапазон цветов чистой картинки рядом с ним.

    Линии рисунка есть на обеих картинках (пусть сдвинутые на пиксель или более мягкие) — для них 0.
    Буквы есть только в оригинале — для них значение большое.
    """
    k = np.ones((win, win), np.uint8)
    lo = cv2.erode(clean, k).astype(np.int16)
    hi = cv2.dilate(clean, k).astype(np.int16)
    o = orig.astype(np.int16)
    d = np.maximum(np.maximum(o - hi, lo - o), 0)
    return d.max(axis=-1)


def text_mask_from_clean(orig: np.ndarray, clean: np.ndarray, thr: int = 30) -> np.ndarray:
    """Буквы = то, что исчезло после чистки."""
    m = (tolerant_diff(orig, clean) > thr).astype(np.uint8)
    m = cv2.morphologyEx(m, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    # убрать мелкий мусор
    n, lab, stats, _ = cv2.connectedComponentsWithStats(m, connectivity=8)
    if n > 1:
        areas = stats[1:, cv2.CC_STAT_AREA]
        big = float(np.percentile(areas, 90))
        small = np.flatnonzero(areas < max(4.0, big * 0.02)) + 1
        if len(small):
            m[np.isin(lab, small)] = 0
    return m


def fill_holes(mask: np.ndarray) -> np.ndarray:
    """Закрасить замкнутые «дырки» в маске: у букв с обводкой внутри лежит заливка, она тоже буква."""
    m = (mask > 0).astype(np.uint8)
    if m.sum() == 0 or m.mean() > 0.45:
        return m
    h, w = m.shape
    pad = np.zeros((h + 2, w + 2), np.uint8)
    pad[1:-1, 1:-1] = m
    inv = (1 - pad).astype(np.uint8)
    ff = np.zeros((h + 4, w + 4), np.uint8)
    cv2.floodFill(inv, ff, (0, 0), 2)
    holes = (inv[1:-1, 1:-1] == 1)
    out = m.copy()
    out[holes] = 1
    return out


def _word_angle(mask: np.ndarray, fallback: float) -> float:
    """Наклон короткого слова: линия через середины его букв (значки рядом мельче букв и не учитываются)."""
    m = (mask > 0).astype(np.uint8)
    nc, lab, st, cen = cv2.connectedComponentsWithStats(m, connectivity=8)
    comps = [(int(st[k, cv2.CC_STAT_HEIGHT]), int(st[k, cv2.CC_STAT_AREA]), float(cen[k][0]), float(cen[k][1]))
             for k in range(1, nc) if st[k, cv2.CC_STAT_AREA] >= 12]
    if not comps:
        return 0.0
    hmax = max(c[0] for c in comps)
    big = sorted([c for c in comps if c[0] >= 0.62 * hmax], key=lambda c: c[2])
    if len(big) < 2:
        return 0.0                         # одна буква — наклон не определить, ставим ровно
    xs = np.array([c[2] for c in big]); ys = np.array([c[3] for c in big])
    if float(xs.max() - xs.min()) < 0.6 * hmax:
        return 0.0 if abs(fallback) > 25 else fallback
    k, c0 = np.polyfit(xs, ys, 1)
    ang = -float(np.degrees(np.arctan(k)))  # в картинке y растёт вниз, а наклон считаем против часовой
    off = float(np.abs(ys - (k * xs + c0)).max())
    if off > 0.3 * hmax or abs(ang) > 45:
        # Буквы не лежат на одной линии: это два звука один под другим, а не наклонное слово.
        return fallback if abs(fallback) <= 30 else 0.0
    return float(round(ang))


def geometry(mask: np.ndarray, orient: str = "h", n_chars: int = 0) -> dict | None:
    """Расположение текста по маске букв (в координатах блока).

    Возвращает: angle, cx, cy (центр блока), w, h (размер ровного блока),
    cap (высота букв), spacing (шаг строк / высота букв), align, n_lines, vertical.
    """
    if mask is None or mask.sum() < 25:
        return None
    base = {"h": 0.0, "stack": 0.0, "ccw": 90.0, "cw": -90.0}.get(orient, 0.0)
    # буквы столбиком стоят ровно: наклон для них не ищем (он находится ложно)
    angle = 0.0 if orient == "stack" else estimate_angle(mask, base=base, span=40 if base == 0 else 20)
    if orient == "h" and 0 < n_chars <= 6:
        # У короткого слова («Ah» с сердечками вокруг) наклон по строкам находится ложно.
        # Берём линию, по которой стоят сами буквы — самые крупные пятна.
        angle = _word_angle(mask, angle)
    rot = _rotate_mask((mask > 0).astype(np.uint8), -angle)
    lines = split_lines(rot)
    if not lines:
        return None
    heights = [b - a for a, b, _, _ in lines]
    cap = float(np.median(heights))
    if len(lines) == 1 and orient == "h":
        # Одна строка (обычно звук): высота строки включает сердечки, волны и остаток наклона,
        # и буквы кажутся крупнее, чем есть. Настоящая высота буквы — самое высокое отдельное пятно.
        nc_, _, st_, _ = cv2.connectedComponentsWithStats((rot > 0).astype(np.uint8), connectivity=8)
        hs_ = [int(st_[k, cv2.CC_STAT_HEIGHT]) for k in range(1, nc_) if st_[k, cv2.CC_STAT_AREA] >= 20]
        if hs_ and 0.35 * cap <= max(hs_) <= cap * 1.02:
            # буквы в рукописном звуке бывают разного роста («AAahh» — от большой к маленьким):
            # берём средний рост настоящих букв, а не самую высокую
            tall = [h_ for h_ in hs_ if h_ >= 0.5 * max(hs_)]
            cap = min(cap, float(np.mean(tall)))
        # есть ли в самой надписи волнистая черта или тире (плоское широкое пятно): тогда её место уже
        # входит в ширину оригинала, и черту перевода надо уместить в ту же ширину
        flat = any(st_[k, cv2.CC_STAT_AREA] >= 20 and st_[k, cv2.CC_STAT_HEIGHT] < 0.45 * cap
                   and st_[k, cv2.CC_STAT_WIDTH] > 0.7 * cap for k in range(1, nc_))
        # ширина самих букв (без сердечек, волн и тире по краям)
        ks_ = [k for k in range(1, nc_) if st_[k, cv2.CC_STAT_AREA] >= 20
               and st_[k, cv2.CC_STAT_HEIGHT] >= 0.5 * max(hs_)] if hs_ else []
        if ks_:
            lx0 = min(int(st_[k, cv2.CC_STAT_LEFT]) for k in ks_)
            lx1 = max(int(st_[k, cv2.CC_STAT_LEFT] + st_[k, cv2.CC_STAT_WIDTH]) for k in ks_)
            w_text = float(lx1 - lx0)
        else:
            w_text = 0.0
    else:
        flat = False
        w_text = 0.0
    if len(lines) > 1:
        tops = [a for a, _, _, _ in lines]
        pitch = float(np.median(np.diff(tops)))
        spacing = pitch / cap if cap > 0 else 1.25
    else:
        spacing = 1.25
    spacing = float(min(2.2, max(1.15, spacing)))
    x0 = min(l[2] for l in lines)
    x1 = max(l[3] for l in lines)
    y0, y1 = lines[0][0], lines[-1][1]
    widths = [l[3] - l[2] for l in lines]
    align = "center"
    if len(lines) == 2:
        dl = abs(lines[0][2] - lines[1][2])
        dr = abs(lines[0][3] - lines[1][3])
        if dl < cap * 0.2 and dr > cap * 0.7:
            align = "left"
        elif dr < cap * 0.2 and dl > cap * 0.7:
            align = "right"
    if len(lines) >= 3:
        lefts = np.std([l[2] for l in lines])
        rights = np.std([l[3] for l in lines])
        cents = np.std([(l[2] + l[3]) / 2 for l in lines])
        best = min(lefts, rights, cents)
        if best == lefts and lefts < cents * 0.5 and lefts < cap * 0.35:
            align = "left"
        elif best == rights and rights < cents * 0.5 and rights < cap * 0.35:
            align = "right"
    n_lines = len(lines)
    # строки с обводкой часто слипаются в одну «строку» и буквы кажутся огромными.
    # Сверяемся с числом букв: площадь блока ≈ число букв × площадь одной буквы.
    if n_chars >= 6 and orient in ("h",) and (x1 - x0) > 0 and (y1 - y0) > 0:
        est = float(np.sqrt((x1 - x0) * (y1 - y0) / (0.95 * n_chars)))
        if cap > 1.6 * est:
            cap = est
            n_lines = max(1, int(round((y1 - y0) / (cap * 1.2))))
            spacing = 1.2
    # Столбик из букв — это когда в каждой «строке» по одной букве. Три коротких слова узким высоким
    # шрифтом («CUM / INSIDE / ME!») столбиком не являются: букв там намного больше, чем строк.
    vertical = orient == "stack" or (len(lines) >= 3 and float(np.median(widths)) <= cap * 1.45
                                     and abs(angle) < 20 and (n_chars <= 0 or n_chars <= len(lines) * 1.4))
    # центр блока обратно в координаты исходной маски
    d = rot.shape[0]
    h, w = mask.shape[:2]
    cxr, cyr = (x0 + x1) / 2.0, (y0 + y1) / 2.0
    M = cv2.getRotationMatrix2D((d / 2.0, d / 2.0), angle, 1.0)
    px = M[0, 0] * cxr + M[0, 1] * cyr + M[0, 2]
    py = M[1, 0] * cxr + M[1, 1] * cyr + M[1, 2]
    cx = px - (d - w) // 2
    cy = py - (d - h) // 2
    return {"angle": round(float(angle), 1), "cx": float(cx), "cy": float(cy),
            "w": float(x1 - x0), "h": float(y1 - y0), "cap": cap, "spacing": round(spacing, 3),
            "align": align, "n_lines": n_lines, "vertical": bool(vertical), "flat_marks": bool(flat), "w_text": w_text}


def letters(orig: np.ndarray, clean: np.ndarray, mask: np.ndarray) -> dict | None:
    """Разделить стёртое место на сами буквы и их обводку (для цветного текста поверх рисунка).

    У текста с толстой обводкой стёртое место — это буквы вместе с обводкой, слипшиеся в одно пятно.
    По такому пятну размер букв получается завышенным, а цвета путаются. Здесь пятно делится по цвету:
    обводка — тот цвет, что лежит по краю пятна, буквы — тот, что внутри.
    Возвращает {"mask", "fill", "stroke", "stroke_w"} или None, если обводки нет.
    """
    m = mask > 0
    n = int(m.sum())
    if n < 200:
        return None
    dt = cv2.distanceTransform(m.astype(np.uint8), cv2.DIST_L2, 3)
    if float(np.percentile(dt[m], 95)) < 3.0:
        return None                      # тонкий текст без обводки
    px = orig[m].astype(np.float32)
    dts = dt[m]
    crit = (cv2.TERM_CRITERIA_EPS + cv2.TERM_CRITERIA_MAX_ITER, 25, 1.0)
    try:
        cv2.setRNGSeed(7)
        _, labels, centers = cv2.kmeans(px, 3, None, crit, 4, cv2.KMEANS_PP_CENTERS)
    except cv2.error:
        return None
    labels = labels.ravel()
    # близкие цвета — это один цвет
    group = list(range(3))
    for i in range(3):
        for j in range(i + 1, 3):
            if np.linalg.norm(centers[i] - centers[j]) < 48:
                gi, gj = group[i], group[j]
                group = [gi if g == gj else g for g in group]
    ids = sorted(set(group))
    if len(ids) < 2:
        return None
    lab = np.array(group)[labels]
    stats = []
    for g in ids:
        sel = lab == g
        cnt = int(sel.sum())
        if cnt < 0.04 * n:
            continue
        stats.append({"g": g, "n": cnt, "edge": float((dts[sel] <= 1.6).mean()),
                      "deep": float(np.median(dts[sel])), "c": np.median(px[sel], axis=0)})
    if len(stats) < 2:
        return None
    bg = np.median(clean[m].astype(np.float32), axis=0)
    # Обводка окружает букву. Для каждой пары цветов смотрим, чем занята узкая кайма вокруг первого цвета:
    # если почти вся она второго цвета — первый цвет это буквы, второй — их обводка.
    full = np.full(m.shape, -1, np.int32)
    full[m] = lab
    k3 = np.ones((3, 3), np.uint8)

    rings = {}
    for a in stats:
        am = (full == a["g"]).astype(np.uint8)
        rings[a["g"]] = (cv2.dilate(am, k3, iterations=2) > 0) & (am == 0)
        a["out"] = float((full[rings[a["g"]]] == -1).mean()) if rings[a["g"]].any() else 1.0

    def surround(a: dict, b: dict) -> float:
        ring = rings[a["g"]]
        tot = int(ring.sum())
        return float((full[ring] == b["g"]).sum()) / tot if tot else 0.0

    best = None
    for a in stats:
        for b2 in stats:
            if a is b2 or np.linalg.norm(a["c"] - b2["c"]) < 70:
                continue
            sab, sba = surround(a, b2), surround(b2, a)
            # буква реже обводки граничит с тем, что снаружи пятна
            if sab >= 0.45 and sab > sba + 0.08 and a["out"] < b2["out"] and (best is None or sab > best[0]):
                best = (sab, a, b2)
    if best is None:
        return None
    _, inner, outer = best
    blob = (full == inner["g"]).astype(np.uint8)
    nb, bl, bs, _ = cv2.connectedComponentsWithStats(blob, connectivity=8)
    panel = False
    if nb > 1 and inner["deep"] > 3.0 * max(outer["deep"], 1.5) and inner["n"] > outer["n"]:
        k = 1 + int(np.argmax(bs[1:, cv2.CC_STAT_AREA]))
        one_piece = bs[k, cv2.CC_STAT_AREA] >= 0.85 * int(blob.sum())
        # сплошное пятно (плашка, блик) почти целиком заполняет свою выпуклую оболочку; слово из букв — нет
        cnts, _ = cv2.findContours((bl == k).astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
        hull = cv2.contourArea(cv2.convexHull(max(cnts, key=cv2.contourArea))) if cnts else 0.0
        solid = float(bs[k, cv2.CC_STAT_AREA]) / hull if hull > 1 else 0.0
        n_thin = cv2.connectedComponents((full == outer["g"]).astype(np.uint8), connectivity=8)[0] - 1
        panel = bool(one_piece and solid >= 0.75 and n_thin >= 3)
    if panel:
        # «Буквы» — одно сплошное пятно, намного толще своей «обводки»: на деле это плашка или блик на ней
        # (окно сообщения), которые чистка перекрасила, а текст — тонкие линии поверх.
        # Буквы — второй цвет, обводки нет.
        thin = np.zeros(m.shape, np.uint8)
        thin[m] = (lab == outer["g"]).astype(np.uint8)
        thin = cv2.morphologyEx(thin, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
        if int(thin.sum()) < 40:
            return None
        return {"mask": thin, "fill": _hex(outer["c"]), "stroke": None, "stroke_w": 0.0}
    ci, co = inner["c"], outer["c"]
    seg = bg - ci
    L = float(np.dot(seg, seg))
    off = float(np.linalg.norm(co - (ci + np.clip(np.dot(co - ci, seg) / L, 0, 1) * seg))) if L > 1 else 99.0
    # сглаженный край буквы (смесь буквы с фоном) и сам фон — не обводка
    if off < 40 or np.linalg.norm(co - bg) < 35 or outer["n"] < 0.15 * n:
        return None
    # В одной фразе строки бывают разного цвета (первая тёмная, остальные светлее) — буквами считаем
    # каждый цвет, который так же окружён этой обводкой.
    def off_line(c, p, q) -> float:
        """Расстояние от цвета c до отрезка цветов p–q (смесь двух цветов лежит на этом отрезке)."""
        d = q - p
        dd = float(np.dot(d, d))
        if dd <= 1:
            return float(np.linalg.norm(c - p))
        return float(np.linalg.norm(c - (p + np.clip(np.dot(c - p, d) / dd, 0, 1) * d)))

    # сглаженные края (смесь обводки с фоном или буквы с обводкой) — не отдельный цвет букв
    inners = [inner] + [a for a in stats if a is not inner and a is not outer
                        and np.linalg.norm(a["c"] - co) >= 70 and np.linalg.norm(a["c"] - bg) >= 70
                        and off_line(a["c"], co, bg) >= 35 and off_line(a["c"], ci, co) >= 35
                        and surround(a, outer) >= 0.45 and a["out"] < outer["out"]]
    let = np.zeros(m.shape, np.uint8)
    let[m] = np.isin(lab, [a["g"] for a in inners]).astype(np.uint8)
    let = cv2.morphologyEx(let, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    # Сердечки, капли и прочие значки рядом с текстом — не буквы: они другого цвета
    # или сплошные и заметно толще, чем линии букв.
    nc, cl, cs, _ = cv2.connectedComponentsWithStats(let, connectivity=8)
    dl = cv2.distanceTransform(let, cv2.DIST_L2, 3)
    comps = []
    for k in range(1, nc):
        area = int(cs[k, cv2.CC_STAT_AREA])
        if area < 12:
            continue
        sel = cl == k
        comps.append((k, area, float(dl[sel].max()), area / float(cs[k, cv2.CC_STAT_WIDTH] * cs[k, cv2.CC_STAT_HEIGHT]), sel))
    if comps:
        dims = {k: (int(cs[k, cv2.CC_STAT_WIDTH]), int(cs[k, cv2.CC_STAT_HEIGHT])) for k, *_ in comps}
        # сплошное пятно: толщина почти во весь его размер (у буквы линия намного тоньше самой буквы)
        blob = {k: 2 * th >= 0.55 * min(dims[k]) and solid > 0.5 for k, area, th, solid, sel in comps}
        lines_th = sorted(2 * th for k, area, th, solid, sel in comps if not blob[k])
        stroke_th = lines_th[len(lines_th) // 2] if lines_th else 0.0
        hs = sorted(dims[k][1] for k, area, th, solid, sel in comps if not blob[k])
        med_h = hs[len(hs) // 2] if hs else 0.0
        for k, area, th, solid, sel in comps:
            col = np.median(orig[sel].astype(np.float32), axis=0)
            far = min(float(np.linalg.norm(col - a["c"])) for a in inners) > 60
            # «I», тире и точки — тоже сплошные, но они не толще линии буквы; значок заметно толще
            # ...а у жирных рукописных звуков значки (сердечки, капли) наоборот заметно мельче букв.
            # Заодно так отпадают точки и чёрточки — на размер и место текста они не влияют.
            if far or (stroke_th > 0 and blob[k] and (min(dims[k]) > max(2.5 * stroke_th, 0.55 * med_h)
                                                      or max(dims[k]) < 0.5 * med_h)):
                let[sel] = 0
    if int(let.sum()) > 0:                   # основной цвет букв — тот, которым написано больше всего
        cnt = {a["g"]: int((let[m] > 0)[lab == a["g"]].sum()) for a in inners}
        inner = max(inners, key=lambda a: cnt[a["g"]])
        ci = inner["c"]
    if int(let.sum()) < max(40, 0.08 * n):
        return None
    ring = np.zeros(m.shape, np.uint8)
    ring[m] = (lab == outer["g"]).astype(np.uint8)
    # ширина обводки — насколько далеко она отходит от края буквы
    away = cv2.distanceTransform((let == 0).astype(np.uint8), cv2.DIST_L2, 3)
    vals = away[(ring > 0) & (let == 0)]
    rdt = cv2.distanceTransform(ring, cv2.DIST_L2, 3)[ring > 0]
    lim = 1.5 * 2.2 * float(np.percentile(rdt, 90)) if len(rdt) else 99.0   # не верим замеру, если он вдруг огромный
    sw = round(float(max(1.0, min(2.0 * np.median(vals), lim))), 1) if len(vals) else 1.0
    deep = cv2.distanceTransform(let, cv2.DIST_L2, 3)
    main = np.zeros(m.shape, np.uint8)
    main[m] = (lab == inner["g"]).astype(np.uint8)
    main &= let
    deep = cv2.distanceTransform(main, cv2.DIST_L2, 3) if int(main.sum()) > 5 else deep
    core = (deep > 0) & (deep >= max(1.0, float(np.percentile(deep[deep > 0], 50))))
    fill = np.median(orig[core].astype(np.float32), axis=0) if int(core.sum()) > 5 else ci
    stroke = _hex(co)
    fix = _thin_stroke(orig, m, fill, co, sw)
    if fix:
        stroke, sw = fix
    return {"mask": let, "fill": _hex(fill), "stroke": stroke, "stroke_w": sw}


def outlined(raw: np.ndarray, filled: np.ndarray) -> bool:
    """Похоже ли, что маска — это обводка вокруг светлых букв (а не сами буквы с дырками)."""
    r = (raw > 0).astype(np.uint8)
    if int(r.sum()) < 25:
        return True
    holes = ((filled > 0) & (r == 0)).astype(np.uint8)
    n, lab, st, _ = cv2.connectedComponentsWithStats(r, connectivity=8)
    big = [k for k in range(1, n) if st[k, cv2.CC_STAT_AREA] >= 20]
    if len(big) < 3:
        return int(holes.sum()) >= 0.5 * int(r.sum())
    near = cv2.dilate(holes, np.ones((3, 3), np.uint8))
    touched = set(np.unique(lab[near > 0]).tolist())        # какие куски касаются дырок — одним проходом
    with_hole = sum(1 for k in big if k in touched)
    return with_hole >= 0.85 * len(big)


def _hex(c) -> str:
    return "#%02x%02x%02x" % tuple(int(max(0, min(255, round(float(v))))) for v in c)


def _thin_stroke(orig, m, ci, co, sw):
    """Уточнить тонкую обводку. Возвращает (цвет, ширина) или None, если уточнять нечего.

    Тонкий контур (пиксель-два) почти весь состоит из сглаженных точек: средний цвет «обводки» выходит
    грязной смесью контура с заливкой, а ширина — завышенной. Настоящий цвет контура — самые крайние
    по яркости точки, а ширина — сколько точек такого цвета приходится на длину края букв.
    """
    px = orig[m].astype(np.float32)
    ci, co = np.asarray(ci, np.float32), np.asarray(co, np.float32)
    d_o = np.linalg.norm(px - co, axis=1)
    d_i = np.linalg.norm(px - ci, axis=1)
    out_px = px[d_o < d_i]
    if len(out_px) < 20:
        return None
    lum = out_px.mean(axis=1)
    darker = float(co.mean()) < float(ci.mean())
    edge = lum <= np.percentile(lum, 20) if darker else lum >= np.percentile(lum, 80)
    true_c = np.median(out_px[edge], axis=0)
    if float(np.linalg.norm(true_c - co)) < 15:
        return None                       # цвет и так чистый — обводка настоящая, широкая
    n_true = int((np.linalg.norm(px - true_c, axis=1) < 0.8 * d_i).sum())
    mm = m.astype(np.uint8)
    per = int((mm & (1 - cv2.erode(mm, np.ones((3, 3), np.uint8)))).sum())
    if per <= 0:
        return None
    w_true = n_true / float(per)
    if w_true >= float(sw):
        return None
    return _hex(true_c), round(float(max(1.0, w_true)), 1)


def style(orig: np.ndarray, clean: np.ndarray, mask: np.ndarray, drop_same: bool = True) -> dict:
    """Цвет букв и обводки. orig/clean — блок до и после чистки, mask — буквы."""
    res = _style(orig, clean, mask, drop_same)
    if not res.get("stroke"):
        # обводку не нашли — проверим край надписи: может, это буквы в обводке другого цвета
        m = mask > 0
        if int(m.sum()) >= 80:
            dt = cv2.distanceTransform(m.astype(np.uint8), cv2.DIST_L2, 3)
            fix = _edge_outline(orig[m].astype(np.float32), dt[m], np.median(clean[m].astype(np.float32), axis=0))
            if fix:
                res.update(fix)
    return res


def _style(orig: np.ndarray, clean: np.ndarray, mask: np.ndarray, drop_same: bool = True) -> dict:
    res = {"fill": "#000000", "stroke": None, "stroke_w": 0.0}
    m = mask > 0
    # Пиксели, которые чистка не изменила, — не буквы: это дырки внутри «О», «Д» и кромка фона.
    # Если их оставить, у тонкого шрифта «цветом букв» выходит белый фон, а сами буквы — «обводкой».
    same = np.sqrt(((orig.astype(np.float32) - clean.astype(np.float32)) ** 2).sum(axis=-1)) < 28
    changed = int((m & ~same).sum())
    # ...но только если таких пикселей немного. У белых букв с тёмной обводкой на светлом фоне «неизменной»
    # оказывается вся середина буквы — её выбрасывать нельзя (там их больше, чем самой обводки).
    if drop_same and changed >= max(25, 0.3 * int(m.sum())) and int((m & same).sum()) < 0.5 * changed:
        m = m & ~same
    n = int(m.sum())
    if n < 25:
        return res
    dt = cv2.distanceTransform(m.astype(np.uint8), cv2.DIST_L2, 3)
    px = orig[m].astype(np.float32)
    dts = dt[m]
    bg = np.median(clean[m].astype(np.float32), axis=0)
    # цвет букв = самые «не похожие на фон» пиксели (края букв размыты и светлее)
    far = np.sqrt(((px - bg) ** 2).sum(axis=1))
    core = far >= np.percentile(far, 65)
    res["fill"] = _hex(np.median(px[core], axis=0))
    # обводку ищем только у толстых букв — у тонкого текста её не отличить от размытого края
    if n < 200 or float(np.percentile(dts, 95)) < 4.0:
        return res
    crit = (cv2.TERM_CRITERIA_EPS + cv2.TERM_CRITERIA_MAX_ITER, 20, 1.0)
    try:
        _, labels, centers = cv2.kmeans(px, 2, None, crit, 3, cv2.KMEANS_PP_CENTERS)
    except cv2.error:
        return res
    labels = labels.ravel()
    c0, c1 = centers
    if np.linalg.norm(c0 - c1) < 70:
        return res
    # Заливка — это цвет в самой середине букв. Смотрим, какой из двух цветов преобладает
    # в самых «глубоких» точках (так белое свечение вокруг обводки не путает заливку с обводкой).
    deep_px = dts >= np.percentile(dts, 75)
    inner = 0 if (labels[deep_px] == 0).sum() >= (labels[deep_px] == 1).sum() else 1
    # Обводка — это то, что лежит по самому краю надписи. Если край почти весь одного цвета, этот цвет
    # и есть обводка (у тонких букв с толстой обводкой «самые глубокие» точки — обводка между буквами,
    # и по глубине заливка с обводкой путались).
    edge = dts <= 1.5
    if int(edge.sum()) >= 30:
        e1 = float((labels[edge] == 1).mean())
        if e1 >= 0.8:
            inner = 0
        elif e1 <= 0.2:
            inner = 1
    outer = 1 - inner
    frac = float((labels == outer).mean())
    if not (0.12 <= frac <= 0.72):
        return res
    co, ci = centers[outer], centers[inner]
    # край буквы из-за сглаживания даёт «промежуточный» цвет между буквой и фоном — это не обводка
    seg = bg - ci
    L = float(np.dot(seg, seg))
    if L > 1:
        t = float(np.clip(np.dot(co - ci, seg) / L, 0, 1))
        off = float(np.linalg.norm(co - (ci + t * seg)))
    else:
        off = float(np.linalg.norm(co - ci))
    if off < 45 or np.linalg.norm(co - bg) < 45:
        return res
    if float(np.median(dts[labels == inner])) < 2.5:
        return res
    inner_deep = (labels == inner) & (dts >= np.percentile(dts[labels == inner], 40))
    res["fill"] = _hex(np.median(px[inner_deep], axis=0)) if inner_deep.sum() > 5 else _hex(ci)
    res["stroke"] = _hex(np.median(px[labels == outer], axis=0))
    # ширина обводки — по толщине самой обводки, а не по расстоянию до края всей надписи
    ring = np.zeros(m.shape, np.uint8)
    ring[m] = (labels == outer).astype(np.uint8)
    dt_ring = cv2.distanceTransform(ring, cv2.DIST_L2, 3)
    vals = dt_ring[ring > 0]
    # у полосы толщиной t расстояние до края не больше t/2, поэтому t ≈ 2.2 × (почти наибольшее расстояние)
    res["stroke_w"] = round(float(max(1.0, 2.2 * np.percentile(vals, 90))), 1) if len(vals) else 1.0
    fix = _thin_stroke(orig, m, ci, co, res["stroke_w"])
    if fix:
        res["stroke"], res["stroke_w"] = fix
    return res


def _edge_outline(px: np.ndarray, dts: np.ndarray, bg: np.ndarray) -> dict | None:
    """Мелкие буквы в обводке другого цвета (например, розовые в белой обводке на голубом небе).
    По краю надписи почти всё — цвет обводки, внутри — цвет букв. Без этого заливкой считалось то,
    что дальше от фона, — часто как раз белая обводка."""
    crit = (cv2.TERM_CRITERIA_EPS + cv2.TERM_CRITERIA_MAX_ITER, 20, 1.0)
    try:
        _, labels, centers = cv2.kmeans(px, 2, None, crit, 3, cv2.KMEANS_PP_CENTERS)
    except cv2.error:
        return None
    labels = labels.ravel()
    if np.linalg.norm(centers[0] - centers[1]) < 80:
        return None
    edge = dts <= 1.5
    if int(edge.sum()) < 30:
        return None
    e1 = float((labels[edge] == 1).mean())
    if 0.2 < e1 < 0.8:
        return None
    outer = 1 if e1 >= 0.8 else 0
    inner = 1 - outer
    frac_in = float((labels == inner).mean())
    if not (0.12 <= frac_in <= 0.75):
        return None
    ci, co = centers[inner], centers[outer]
    # «обводка» не должна быть просто сглаженным краем: её цвет не лежит между буквами и фоном
    seg = bg - ci
    L = float(np.dot(seg, seg))
    off = float(np.linalg.norm(co - (ci + float(np.clip(np.dot(co - ci, seg) / L, 0, 1)) * seg))) if L > 1 else 99.0
    if off < 45 or np.linalg.norm(co - bg) < 45:
        return None
    inner_px = px[labels == inner]
    return {"fill": _hex(np.median(inner_px, axis=0)), "stroke": _hex(np.median(px[labels == outer], axis=0)),
            # ширина обводки — насколько буквы отстоят от края надписи
            "stroke_w": round(float(max(1.0, np.percentile(dts[labels == inner], 10))), 1)}


def gradient(orig: np.ndarray, mask: np.ndarray, angle: float = 0.0, stroke_w: float = 0.0) -> dict | None:
    """Переход цвета внутри букв оригинала (сверху вниз или слева направо), если он есть.

    orig — блок страницы, mask — буквы, angle — наклон текста, stroke_w — ширина обводки (её пиксели не смотрим).
    Возвращает {"dir": "v" | "h", "stops": [начало, середина, конец]} или None, если буквы одного цвета.
    Снимаем три цвета: блики и рисунок внутри букв на другие буквы перенести нельзя."""
    m = mask > 0
    if int(m.sum()) < 400:
        return None
    dt = cv2.distanceTransform(m.astype(np.uint8), cv2.DIST_L2, 3)
    core = dt >= max(1.5, float(stroke_w) + 1.0)      # без сглаженной кромки и без обводки
    if int(core.sum()) < 300:
        return None
    ys, xs = np.nonzero(core)
    px = orig[core].astype(np.float32)
    a = math.radians(angle)
    u = xs * math.cos(a) - ys * math.sin(a)           # вдоль строки
    v = xs * math.sin(a) + ys * math.cos(a)           # поперёк строки

    def norm(t):
        lo, hi = np.percentile(t, 2), np.percentile(t, 98)
        return (t - lo) / max(1e-6, hi - lo), float(hi - lo)

    un, uext = norm(u)
    vn, vext = norm(v)
    if abs(angle) < 3:
        # несколько строк: в оригинале переход идёт в каждой строке заново
        lines = split_lines(m.astype(np.uint8))
        if len(lines) >= 2:
            vn = np.full(len(ys), -1.0, np.float32)
            hs = []
            for (y0, y1, _x0, _x1) in lines:
                inl = (ys >= y0) & (ys < y1)
                if inl.any() and y1 - y0 >= 4:
                    vn[inl] = (ys[inl] - y0) / float(y1 - y0)
                    hs.append(y1 - y0)
            vext = float(np.median(hs)) if hs else 0.0

    def bands(t, k):
        out = []
        for i in range(k):
            sel = (t >= i / k) & (t < (i + 1) / k + (1e-6 if i == k - 1 else 0))
            if int(sel.sum()) < 25:
                return None
            c = np.median(px[sel], axis=0)
            out.append((c, float(np.median(np.sqrt(((px[sel] - c) ** 2).sum(axis=1))))))
        return out

    def measure(t, ext):
        if ext < 14:
            return None
        ok = (t >= 0) & (t <= 1)
        if int(ok.sum()) < 300:
            return None
        tt = np.where(ok, t, -9.0)
        b3, b5 = bands(tt, 3), bands(tt, 5)
        if b3 is None or b5 is None:
            return None
        c3 = [c for c, _ in b3]
        span = max(float(np.linalg.norm(c3[i] - c3[j])) for i in range(3) for j in range(i + 1, 3))
        spread = float(np.mean([sp for _, sp in b3]))
        steps = [float(np.linalg.norm(b5[i + 1][0] - b5[i][0])) for i in range(4)]
        path = sum(steps)
        if span < 48 or span < 1.6 * spread or path < 1 or max(steps) > 0.78 * path:
            return None      # одного цвета, пёстрый рисунок или резкая граница (два слова разного цвета)
        # концы перехода — по крайним пятым долям: так цвет у самого верха и низа букв не теряется
        # (медиана крайней пятой доли — это цвет на 10% от края; дотягиваем его до самого края)
        lo = np.clip(b5[0][0] - 0.5 * (b5[1][0] - b5[0][0]), 0, 255)
        hi = np.clip(b5[4][0] + 0.5 * (b5[4][0] - b5[3][0]), 0, 255)
        return span, [lo, c3[1], hi]

    best = None
    for name, t, ext in (("v", vn, vext), ("h", un, uext)):
        r = measure(t, ext)
        if r and (best is None or r[0] > best[1] * 1.15):
            best = (name, r[0], r[1])
    if best is None:
        return None
    res = {"dir": best[0], "stops": [_hex(c) for c in best[2]]}
    # Кромка букв. У настоящей обводки она одного цвета сверху и снизу; если же её цвет меняется вместе
    # с переходом, обводки нет — просто программа приняла два конца перехода за «буквы» и «обводку».
    ring = m & (dt >= 1.0) & (dt <= 3.0)
    ry, rx = np.nonzero(ring)
    if len(ry) >= 80:
        tr = (vn if best[0] == "v" else un)
        full = np.full(m.shape, -1.0, np.float32)
        full[ys, xs] = tr
        # кромка в «сердцевину» не входит — её положение берём у ближайшей точки сердцевины той же строки/столбца
        mlines = split_lines(m.astype(np.uint8)) if (best[0] == "v" and abs(angle) < 3) else []
        if len(mlines) >= 2:
            pos = np.full(len(ry), 0.5, np.float32)
            for (y0, y1, _x0, _x1) in mlines:
                inl = (ry >= y0) & (ry < y1)
                if inl.any() and y1 - y0 >= 4:
                    pos[inl] = (ry[inl] - y0) / float(y1 - y0)
        else:
            a_ = math.radians(angle)
            raw = (rx * math.sin(a_) + ry * math.cos(a_)) if best[0] == "v" else (rx * math.cos(a_) - ry * math.sin(a_))
            src = v if best[0] == "v" else u
            lo, hi = np.percentile(src, 2), np.percentile(src, 98)
            pos = (raw - lo) / max(1e-6, hi - lo)
        if pos is not None:
            rp = orig[ring].astype(np.float32)
            a1, a2 = pos < 0.33, pos > 0.67
            if int(a1.sum()) >= 25 and int(a2.sum()) >= 25:
                d_ring = float(np.linalg.norm(np.median(rp[a1], axis=0) - np.median(rp[a2], axis=0)))
                res["ring_varies"] = bool(d_ring > 0.5 * best[1])
    return res


def stroke_ratio(orig: np.ndarray, clean: np.ndarray) -> float | None:
    """Насколько толстые штрихи у букв: толщина штриха, делённая на высоту буквы.
    Нужно, чтобы отличить жирную реплику от обычных на той же странице."""
    m = text_mask_from_clean(orig, clean)
    if int(m.sum()) < 150:
        return None
    n, _lab, stats, _c = cv2.connectedComponentsWithStats(m, connectivity=8)
    hs = [int(stats[i, cv2.CC_STAT_HEIGHT]) for i in range(1, n) if stats[i, cv2.CC_STAT_AREA] >= 12]
    if not hs:
        return None
    tall = [h for h in hs if h >= 0.5 * max(hs)]
    cap = float(np.median(tall))
    if cap < 8:
        return None
    dt = cv2.distanceTransform(m, cv2.DIST_L2, 5)
    ridge = (m > 0) & (dt >= cv2.dilate(dt, np.ones((3, 3), np.uint8)) - 1e-6) & (dt >= 1.0)
    if int(ridge.sum()) < 20:
        return None
    # среднее по «хребту» штрихов (медиана скачет ступеньками в один пиксель и мелкий текст не различает)
    return float(np.mean(dt[ridge]) * 2.0 / cap)


def thin_outline(orig: np.ndarray, clean: np.ndarray, raw: np.ndarray, filled: np.ndarray) -> dict | None:
    """Мелкие светлые буквы с тонким тёмным контуром (рукописные подписи поверх рисунка).

    У такого текста стёртое место — это один контур в пиксель-два толщиной, и «цвет букв» выходит серым
    цветом контура, без обводки. Признаки: штрихи тонкие, внутри большинства букв есть просвет, просвет
    заметно светлее контура. Тогда буквы — цвета просвета, обводка — цвета контура, толщиной в пиксель.
    """
    r = (raw > 0).astype(np.uint8)
    f = (filled > 0).astype(np.uint8)
    if int(r.sum()) < 150:
        return None
    dt = cv2.distanceTransform(f, cv2.DIST_L2, 3)
    if float(np.percentile(dt[f > 0], 95)) >= 6.0:
        return None                         # буквы толстые — это не тот случай
    holes = ((f > 0) & (r == 0)).astype(np.uint8)
    if int(holes.sum()) < 0.06 * int(f.sum()):
        return None
    n, lab, st, _ = cv2.connectedComponentsWithStats(r, connectivity=8)
    big = [k for k in range(1, n) if st[k, cv2.CC_STAT_AREA] >= 20]
    if len(big) < 3:
        return None
    near = cv2.dilate(holes, np.ones((3, 3), np.uint8))
    touched = set(np.unique(lab[near > 0]).tolist())        # какие куски касаются дырок — одним проходом
    with_hole = sum(1 for k in big if k in touched)
    if with_hole < 0.7 * len(big):
        return None                         # просветы только в части букв — обычный текст («О», «Д», «Р»)
    o = orig.astype(np.float32)
    lum = o.mean(axis=2)
    lv = lum[f > 0]
    px = o[f > 0]
    lo, hi = np.percentile(lv, 20), np.percentile(lv, 80)
    dark = np.median(px[lv <= lo], axis=0)
    light = np.median(px[lv >= hi], axis=0)
    if float(np.linalg.norm(light - dark)) < 55:
        return None                         # контур и середина почти одного цвета
    return {"fill": _hex(light), "stroke": _hex(dark), "stroke_w": 1.0}
