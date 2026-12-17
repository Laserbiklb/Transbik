"""Вставка перевода: тот же центр, наклон, выравнивание, цвет; шрифт уменьшается, пока не влезет."""
from __future__ import annotations

import math
import os
import re
from functools import lru_cache

import numpy as np
from PIL import Image, ImageDraw, ImageFont

FALLBACK_SUBS = {"«": '"', "»": '"', "„": '"', "“": '"', "”": '"', "’": "'", "‘": "'",
                 "—": "-", "–": "-", "…": "...", "ё": "е", "Ё": "Е", "\u00a0": " "}


@lru_cache(maxsize=256)
def _font(path: str, size: int) -> ImageFont.FreeTypeFont:
    font = ImageFont.truetype(path, size)
    # при подборе раскладки ширина одних и тех же кусков текста меряется тысячи раз — запоминаем
    orig, cache = font.getlength, {}

    def getlength(text, mode="", direction=None, features=None, language=None):
        if mode or direction or features or language:
            return orig(text, mode, direction, features, language)
        v = cache.get(text)
        if v is None:
            if len(cache) > 50000:
                cache.clear()
            v = cache[text] = orig(text)
        return v

    font.getlength = getlength
    return font


@lru_cache(maxsize=32)
def cap_ratio(path: str) -> float:
    f = _font(path, 200)
    for ch in ("Н", "H", "П", "A"):
        try:
            b = f.getbbox(ch, anchor="ls")
            if b and (b[3] - b[1]) > 20:
                return (b[3] - b[1]) / 200.0
        except Exception:
            pass
    return 0.7


@lru_cache(maxsize=32)
def _missing_sig(path: str) -> bytes:
    f = _font(path, 48)
    return bytes(f.getmask("\uffff")) + bytes(str(f.getbbox("\uffff")), "ascii")


def has_glyph(path: str, ch: str) -> bool:
    if ch.isspace():
        return True
    f = _font(path, 48)
    try:
        box = f.getbbox(ch)
        if not box or box[2] - box[0] <= 0:
            return False
        sig = bytes(f.getmask(ch)) + bytes(str(box), "ascii")
    except Exception:
        return False
    return sig != _missing_sig(path)


def prepare_text(text: str, path: str, upper: bool) -> tuple[str, list[str]]:
    """Подогнать текст под шрифт: регистр, замена символов, которых нет в шрифте.
    Переносы строк, которые поставил пользователь (Enter), сохраняются; пустая строка — промежуток между абзацами."""
    rows = [" ".join(r.split()) for r in text.replace("\r", "").split("\n")]
    while rows and not rows[0]:
        rows.pop(0)
    while rows and not rows[-1]:
        rows.pop()
    keep = []
    for r in rows:                      # несколько пустых строк подряд — один промежуток
        if r or (keep and keep[-1]):
            keep.append(r)
    text = "\n".join(keep)
    if upper:
        text = text.upper()
    out, missing = [], []
    for ch in text:
        if ch == "\n" or is_mark(ch) or has_glyph(path, ch):
            out.append(ch)
            continue
        alt = FALLBACK_SUBS.get(ch)
        if alt and all(has_glyph(path, c) for c in alt):
            out.append(alt)
        elif ch.upper() != ch and has_glyph(path, ch.upper()):
            out.append(ch.upper())
        elif ch.lower() != ch and has_glyph(path, ch.lower()):
            out.append(ch.lower())
        elif ch in TILDES:
            out.append("~")        # волнистой черты в шрифте нет — дорисуем её сами (см. _draw_line)
        else:
            if ch not in missing:
                missing.append(ch)
            out.append(ch)
    return "".join(out), missing


ROW_K = 0.5          # доля вертикального отступа, в пределах которой проверяется ширина строки
ORIG_GAP = True      # не держаться от края пузыря дальше, чем стоял оригинал
TILDES = "~～〜∼˜"
B_ON, B_OFF = "\ue000", "\ue001"       # служебные метки начала и конца жирного куска (в текст на странице не попадают)
I_ON, I_OFF = "\ue002", "\ue003"       # курсив
U_ON, U_OFF = "\ue004", "\ue005"       # подчёркнутый
S_ON, S_OFF = "\ue006", "\ue007"       # зачёркнутый
C_OFF = "\ue0ff"                       # конец своего цвета; начало — \ue100 + номер цвета в списке
L_OFF = "\ue0fe"                       # конец правки отдельных букв; начало — \ue200 + номер правки в списке
MARKS = B_ON + B_OFF + I_ON + I_OFF + U_ON + U_OFF + S_ON + S_OFF + C_OFF + L_OFF
# пометки пользователя в тексте перевода: **жирный**, //курсив//, __подчёркнутый__, {s}зачёркнутый{/s},
# {#ff3300}свой цвет{/}, {=120%,-8°,4px}свои размер, поворот и сдвиг букв{/=} (любая часть может не быть: {=4px})
_NUM = r"-?\d+(?:[.,]\d+)?"
_LETTER = re.compile(r"\{=(?:(" + _NUM + r")%)?,?(?:(" + _NUM + r")°)?,?(?:(" + _NUM + r")px)?\}")
_USER_MARK = re.compile(r"(\*\*|//|__|\{s\}|\{/s\}|\{#[0-9a-fA-F]{6}\}|\{/\}|\{=[-0-9.,%°px]{2,40}\}|\{/=\})")
# эффекты во вкладке «Стили» мастерской, сверху вниз (как в списке)
# порядок по умолчанию: что выше в списке «Эффекты», то рисуется поверх (свечение — над тенью, как было всегда)
FX_KEYS = ("grad", "stroke", "stroke2", "glow", "shadow", "inglow", "bevel", "wear", "fill")


def is_mark(ch: str) -> bool:
    return ch in MARKS or "\ue100" <= ch <= "\ue2ff"


def plain(text: str) -> str:
    """Текст без пометок оформления — каким он будет на странице."""
    return _USER_MARK.sub("", text)


def mark_styles(text: str, letters: list | None = None) -> tuple[str, list[str]]:
    """Пометки пользователя превратить в служебные метки. Возвращает (текст с метками, список своих цветов).
    letters — сюда складываются правки отдельных букв [(размер %, поворот °, сдвиг px)]."""
    out, colors, state = [], [], {"**": False, "//": False, "__": False}
    if letters is None:
        letters = []
    on_off = {"**": (B_ON, B_OFF), "//": (I_ON, I_OFF), "__": (U_ON, U_OFF)}
    for part in _USER_MARK.split(text):
        if part in on_off:
            state[part] = not state[part]
            out.append(on_off[part][0] if state[part] else on_off[part][1])
        elif part == "{s}":
            out.append(S_ON)
        elif part == "{/s}":
            out.append(S_OFF)
        elif part.startswith("{#") and _USER_MARK.fullmatch(part):
            c = "#" + part[2:8].lower()
            if c not in colors:
                colors.append(c)
            out.append(chr(0xE100 + min(colors.index(c), 0xFF)))
        elif part == "{/}":
            out.append(C_OFF)
        elif part == "{/=}":
            out.append(L_OFF)
        elif part.startswith("{=") and _LETTER.fullmatch(part) and any(_LETTER.fullmatch(part).groups()):
            m = _LETTER.fullmatch(part)
            v = tuple(float(g.replace(",", ".")) if g else d_ for g, d_ in zip(m.groups(), (100.0, 0.0, 0.0)))
            v = (max(20.0, min(400.0, v[0])), max(-180.0, min(180.0, v[1])), max(-500.0, min(500.0, v[2])))
            if v not in letters:
                letters.append(v)
            out.append(chr(0xE200 + min(letters.index(v), 0xFF)))
        else:
            out.append(part)
    return "".join(out), colors


def mark_bold(text: str) -> str:
    """Для старого кода: только жирный (**так**)."""
    return mark_styles(text)[0]


def _line_parts(line: str, font, path: str, cap: float):
    """Строка по кускам: обычный текст и волнистые черты, которых нет в шрифте. → ([(вид, текст, ширина)], вся ширина)."""
    if "~" not in line or has_glyph(path, "~"):
        w = font.getlength(line)
        return [("t", line, w)], w
    parts, total = [], 0.0
    for seg in re.split(r"(~+)", line):
        if not seg:
            continue
        if seg[0] == "~":
            w = cap * 1.0 * len(seg) + cap * 0.15
            parts.append(("w", seg, w))
        else:
            w = font.getlength(seg)
            parts.append(("t", seg, w))
        total += w
    return parts, total


def line_width(line: str, font, path: str, cap: float) -> float:
    return _line_parts(line, font, path, cap)[1]


def _draw_line(d, x: float, base_y: float, line: str, font, path: str, cap: float, anchor: str,
               fill, sw: int = 0) -> None:
    """Нарисовать строку. sw > 0 — проход обводки. Волнистую черту, которой нет в шрифте, рисуем линией."""
    parts, total = _line_parts(line, font, path, cap)
    if len(parts) == 1 and parts[0][0] == "t":
        if sw > 0:
            d.text((x, base_y), line, font=font, fill=fill, anchor=anchor, stroke_width=sw, stroke_fill=fill)
        else:
            d.text((x, base_y), line, font=font, fill=fill, anchor=anchor)
        return
    cur = x if anchor[0] == "l" else (x - total if anchor[0] == "r" else x - total / 2.0)
    thick = max(2, int(round(cap * 0.15)))
    for kind, seg, w in parts:
        if kind == "t":
            if sw > 0:
                d.text((cur, base_y), seg, font=font, fill=fill, anchor="ls", stroke_width=sw, stroke_fill=fill)
            else:
                d.text((cur, base_y), seg, font=font, fill=fill, anchor="ls")
        else:
            n = len(seg)
            x0, x1 = cur + cap * 0.15, cur + w - cap * 0.05
            mid, amp = base_y - cap * 0.45, cap * 0.16
            pts = [(x0 + (x1 - x0) * t / 40.0, mid - amp * math.sin(2 * math.pi * n * t / 40.0)) for t in range(41)]
            wd = thick + 2 * sw
            d.line(pts, fill=fill, width=wd, joint="curve")
            r = wd / 2.0
            for px_, py_ in (pts[0], pts[-1]):          # скруглённые концы
                d.ellipse((px_ - r, py_ - r, px_ + r, py_ + r), fill=fill)
        cur += w


def _glyph_table(lines, styles, font, path: str, cap: float, track: float, kern_off: bool):
    """Буквы по одной (мастерская): для каждой — место в строке, шрифт, сдвиг по высоте, поворот, ширина.
    → (таблица по строкам, ширины строк)."""
    has_t = has_glyph(path, "~")
    table, widths = [], []
    for li, line in enumerate(lines):
        row, x, prev = [], 0.0, None
        for k, ch in enumerate(line):
            sy = styles[li][k] if styles and li < len(styles) and k < len(styles[li]) else None
            a = sy.get("a") if sy else None
            ks = 1.0
            if sy and sy.get("sc"):
                ks *= 0.78                       # капитель: строчные — маленькими заглавными
            if a:
                ks *= a[0] / 100.0
            f_ = font if abs(ks - 1.0) < 0.005 else _font(path, max(4, int(round(font.size * ks))))
            adv = cap * 1.15 if (ch == "~" and not has_t) else f_.getlength(ch)
            if prev is not None and not kern_off and f_ is font and prev[1] is font and "~" not in (prev[0], ch):
                x += font.getlength(prev[0] + ch) - font.getlength(prev[0]) - font.getlength(ch)   # пара букв из шрифта
            row.append((x, f_, -(a[2] if a else 0.0), a[1] if a else 0.0, adv))
            x += adv
            if k < len(line) - 1:
                x += track
            prev = (ch, f_)
        table.append(row)
        widths.append(max(0.0, x))
    return table, widths


def _paste(img: Image.Image, piece: Image.Image, x: int, y: int) -> None:
    """Положить кусок поверх, даже если он вылезает за край."""
    l, t = max(0, x), max(0, y)
    r, b = min(img.width, x + piece.width), min(img.height, y + piece.height)
    if r <= l or b <= t:
        return
    img.alpha_composite(piece.crop((l - x, t - y, r - x, b - y)), (l, t))


def _glyph(d, x: float, base_y: float, ch: str, f_, fill, sw: int, rot: float, cap: float, path: str,
           adv: float) -> None:
    """Одна буква (мастерская). rot — поворот буквы вокруг её середины, плюс — по часовой стрелке."""
    if ch.isspace():
        return
    if ch == "~" and not has_glyph(path, "~"):
        x0, x1 = x + cap * 0.15, x + adv - cap * 0.05
        mid, amp = base_y - cap * 0.45, cap * 0.16
        pts = [(x0 + (x1 - x0) * t / 40.0, mid - amp * math.sin(2 * math.pi * t / 40.0)) for t in range(41)]
        wd = max(2, int(round(cap * 0.15))) + 2 * sw
        d.line(pts, fill=fill, width=wd, joint="curve")
        r = wd / 2.0
        for px_, py_ in (pts[0], pts[-1]):
            d.ellipse((px_ - r, py_ - r, px_ + r, py_ + r), fill=fill)
        return
    kw = {"stroke_width": sw, "stroke_fill": fill} if sw > 0 else {}
    if abs(rot) < 0.05:
        d.text((x, base_y), ch, font=f_, fill=fill, anchor="ls", **kw)
        return
    bb = f_.getbbox(ch, anchor="ls", stroke_width=sw)
    m = 2
    tmp = Image.new("RGBA", (int(bb[2] - bb[0]) + 2 * m + 1, int(bb[3] - bb[1]) + 2 * m + 1), (0, 0, 0, 0))
    ImageDraw.Draw(tmp).text((m - bb[0], m - bb[1]), ch, font=f_, fill=fill, anchor="ls", **kw)
    cx_, cy_ = x + (bb[0] + bb[2]) / 2.0, base_y + (bb[1] + bb[3]) / 2.0
    r_ = tmp.rotate(-rot, resample=Image.BICUBIC, expand=True)
    _paste(d._image, r_, int(round(cx_ - r_.width / 2.0)), int(round(cy_ - r_.height / 2.0)))


def _inner_glow(layer: Image.Image, fa: np.ndarray, ig: dict, cap: float) -> Image.Image:
    """Свечение внутри: цвет от краёв букв к середине (только на буквах, не на обводке)."""
    import cv2
    size = max(0.5, float(ig.get("size", 20)) / 100.0 * cap * 0.35)   # 100 — свечение на всю толщину буквы
    a = max(0.0, min(1.0, float(ig.get("alpha", 75)) / 100.0))
    inv = (255 - fa).astype(np.uint8)
    k = int(size * 2) * 2 + 1
    b = cv2.GaussianBlur(inv, (k, k), size * 0.6).astype(np.float32)
    al = np.clip(b * 2.0, 0, 255) * (fa.astype(np.float32) / 255.0) * a
    col = _hex3(ig.get("color", "#fff3a0"))
    top = np.zeros((fa.shape[0], fa.shape[1], 4), np.uint8)
    top[..., :3] = col.astype(np.uint8)
    top[..., 3] = al.astype(np.uint8)
    out = layer.copy()
    out.alpha_composite(Image.fromarray(top, "RGBA"))
    return out


def _emboss(layer: Image.Image, fa: np.ndarray, bv: dict, cap: float) -> Image.Image:
    """Тиснение: свет и тень на самих буквах, будто они выпуклые. Угол — откуда падает свет."""
    import cv2
    size = max(0.5, float(bv.get("size", 12)) / 100.0 * cap)
    a = max(0.0, min(1.0, float(bv.get("alpha", 80)) / 100.0))
    k = int(size * 2) * 2 + 1
    h = cv2.GaussianBlur(fa.astype(np.float32), (k, k), size * 0.5)
    gx = cv2.Sobel(h, cv2.CV_32F, 1, 0, ksize=3)
    gy = cv2.Sobel(h, cv2.CV_32F, 0, 1, ksize=3)
    ang = math.radians(float(bv.get("angle", 135)))
    lx, ly = math.cos(ang), -math.sin(ang)          # куда смотрит свет (y экрана вниз)
    shade = (gx * lx + gy * ly)
    mx = float(np.percentile(np.abs(shade[fa > 0]), 98)) if (fa > 0).any() else 1.0
    shade = np.clip(shade / max(1e-3, mx), -1, 1) * (fa.astype(np.float32) / 255.0) * a
    top = np.zeros((fa.shape[0], fa.shape[1], 4), np.uint8)
    out = layer.copy()
    top[..., :3] = 255                              # блики
    top[..., 3] = (np.clip(shade, 0, 1) * 200).astype(np.uint8)
    out.alpha_composite(Image.fromarray(top.copy(), "RGBA"))
    top[..., :3] = 0                                # тени
    top[..., 3] = (np.clip(-shade, 0, 1) * 200).astype(np.uint8)
    out.alpha_composite(Image.fromarray(top, "RGBA"))
    return out


def _behind(layer: Image.Image, fx: dict, cap: float) -> Image.Image:
    """Эффекты позади букв: вторая обводка, объём, тень, свечение снаружи.
    Порядок — как в списке «Стили»: верхний рисуется поверх нижнего."""
    import cv2
    on = lambda k: isinstance(fx.get(k), dict) and fx[k].get("on")
    keys = []
    for k in list(fx.get("order") or []) + list(FX_KEYS):
        if k in ("stroke2", "shadow", "glow") and on(k) and k not in keys:
            keys.append(k)
        if k == "bevel" and on(k) and fx[k].get("mode") != "emboss" and k not in keys:
            keys.append(k)
    if not keys:
        return layer
    if not fx.get("order") and set(keys) <= {"shadow", "glow"}:
        # как было до мастерской (так выглядят уже готовые страницы): сияние, потом тень от букв вместе с сиянием
        if "glow" in keys:
            layer = _glow(layer, fx["glow"], cap)
        if "shadow" in keys:
            layer = _shadow(layer, fx["shadow"], cap)
        return layer
    m = 2
    if "stroke2" in keys:
        m = max(m, int(fx["stroke2"].get("w", 6)) + 3)
    if "shadow" in keys:
        sh = fx["shadow"]
        m = max(m, int(math.ceil(max(abs(float(sh.get("dx", 8))), abs(float(sh.get("dy", 8)))) / 100.0 * cap
                                 + float(sh.get("blur", 10)) / 100.0 * cap * 3)) + 2)
    if "glow" in keys:
        m = max(m, int(math.ceil(float(fx["glow"].get("size", 25)) / 100.0 * cap * 3)) + 2)
    if "bevel" in keys:
        m = max(m, int(math.ceil(float(fx["bevel"].get("size", 12)) / 100.0 * cap)) + 2)
    W, H = layer.width + 2 * m, layer.height + 2 * m
    base = np.zeros((H, W), np.uint8)
    base[m:m + layer.height, m:m + layer.width] = np.asarray(layer)[..., 3]
    out = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    for k in reversed(keys):                       # снизу вверх
        e = fx[k]
        if k == "stroke2":
            w = int(e.get("w", 6))
            al = cv2.dilate(base, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * w + 1, 2 * w + 1)))
            al = al.astype(np.float32) * (float(e.get("alpha", 100)) / 100.0)
            col = e.get("color", "#111111")
        elif k == "shadow":
            dx = float(e.get("dx", 8)) / 100.0 * cap
            dy = float(e.get("dy", 8)) / 100.0 * cap
            blur = max(0.0, float(e.get("blur", 10)) / 100.0 * cap)
            M = np.float32([[1, 0, dx], [0, 1, dy]])
            al = cv2.warpAffine(base, M, (W, H))
            if blur > 0.3:
                kk = int(blur * 3) * 2 + 1
                al = cv2.GaussianBlur(al, (kk, kk), blur)
            al = al.astype(np.float32) * max(0.0, min(1.0, float(e.get("alpha", 70)) / 100.0))
            col = e.get("color", "#000000")
        elif k == "glow":
            size = max(0.5, float(e.get("size", 25)) / 100.0 * cap)
            g = max(1, int(round(size * 0.35)))
            al = cv2.dilate(base, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * g + 1, 2 * g + 1)))
            kk = int(size * 2.1) * 2 + 1
            al = cv2.GaussianBlur(al, (kk, kk), size * 0.7).astype(np.float32)
            al = np.clip(al * 1.6 * max(0.0, min(1.0, float(e.get("alpha", 90)) / 100.0)), 0, 255)
            col = e.get("color", "#ffee66")
        else:                                       # объём: буквы «выдавлены» в сторону от света
            depth = max(1.0, float(e.get("size", 12)) / 100.0 * cap)
            ang = math.radians(float(e.get("angle", 135)))
            ux, uy = -math.cos(ang), math.sin(ang)
            al = np.zeros_like(base)
            n = int(math.ceil(depth))
            for i in range(1, n + 1):
                M = np.float32([[1, 0, ux * i], [0, 1, uy * i]])
                al = np.maximum(al, cv2.warpAffine(base, M, (W, H)))
            al = al.astype(np.float32) * max(0.0, min(1.0, float(e.get("alpha", 80)) / 100.0))
            col = e.get("color", "#7a2a1a")
        top = np.zeros((H, W, 4), np.uint8)
        top[..., :3] = _hex3(col).astype(np.uint8)
        top[..., 3] = np.clip(al, 0, 255).astype(np.uint8)
        out.alpha_composite(Image.fromarray(top, "RGBA"))
    out.alpha_composite(layer, (m, m))
    return out


def _pieces(text: str) -> list[tuple[str, bool]]:
    """Куски текста, между которыми можно перенести строку: по пробелам и после дефиса.

    Возвращает (кусок, нужен_ли_пробел_перед_ним).
    """
    out: list[tuple[str, bool]] = []
    for wd in text.split():
        parts = re.findall(r"[^-]+-+|[^-]+|-+", wd)
        for k, part in enumerate(parts):
            out.append((part, k == 0))
    return out


def _greedy(words: list, font, maxw: float) -> list[str] | None:
    lines, cur = [], ""
    for item in words:
        wd, space = item if isinstance(item, tuple) else (item, True)
        if font.getlength(wd) > maxw:
            return None
        t = (cur + (" " if space else "") + wd) if cur else wd
        if font.getlength(t) <= maxw:
            cur = t
        else:
            lines.append(cur)
            cur = wd
    if cur:
        lines.append(cur)
    return lines


def wrap(text: str, font, maxw: float) -> list[str] | None:
    words = _pieces(text)
    if not words:
        return [""]
    base = _greedy(words, font, maxw)
    if base is None or len(base) == 1:
        return base
    lo = max(font.getlength(w) for w, _ in words)
    hi = maxw
    best = base
    for _ in range(12):  # самые ровные строки при том же числе строк
        mid = (lo + hi) / 2
        cand = _greedy(words, font, mid)
        if cand is not None and len(cand) <= len(base):
            best, hi = cand, mid
        else:
            lo = mid
    return best


def _wrap_hyph(text: str, font, maxw: float) -> list[str] | None:
    """Перенос по ширине с разрезанием слов по слогам."""
    pieces = make_pieces(text, True)
    for n in range(1, 30):
        lines = fill_lines(pieces, font, [maxw] * n)
        if lines:
            return lines
    return None


def _stroke_at(stroke: float, manual: bool, k: float) -> float:
    """Толщина обводки при данном уменьшении шрифта (ручная обводка задана в пикселях и не меняется)."""
    if stroke <= 0:
        return 0.0
    return float(stroke) if manual else float(stroke) * k


# ------------------------------------------------------------------ запоминание раскладки
# Подбор размера и переносов — самая долгая часть вставки текста. Пока у фразы не меняется текст, шрифт,
# место и обводка, раскладка выходит одна и та же: сдвиг, поворот, цвет, стили её не меняют.
_LAY_CACHE: dict = {}
_LAY_MAX = 600


def _lay_key(kind: str, args: tuple) -> str | None:
    import hashlib
    import json as _json
    parts = []
    for a in args:
        if isinstance(a, np.ndarray):
            parts.append(["nd", a.shape, str(a.dtype), hashlib.blake2b(np.ascontiguousarray(a).tobytes(), digest_size=16).hexdigest()])
        else:
            parts.append(a)
    try:
        return kind + _json.dumps(parts, sort_keys=True, default=repr)
    except Exception:
        return None


def _lay_copy(lay):
    if not isinstance(lay, dict):
        return lay
    import copy as _copy
    return {k: (v if isinstance(v, ImageFont.FreeTypeFont) or k == "font" else _copy.deepcopy(v)) for k, v in lay.items()}


def _memo_layout(kind: str, fn, args: tuple):
    key = _lay_key(kind, args)
    if key is None:
        return fn(*args)
    if key in _LAY_CACHE:
        return _lay_copy(_LAY_CACHE[key])
    res = fn(*args)
    if len(_LAY_CACHE) >= _LAY_MAX:
        for k in list(_LAY_CACHE)[:_LAY_MAX // 4]:     # самые старые записи
            _LAY_CACHE.pop(k, None)
    _LAY_CACHE[key] = _lay_copy(res)
    return res



def layout_fixed(lines: list[str], path: str, geom: dict, lay: dict, free: np.ndarray | None,
                 stroke: float = 0.0, manual: bool = False) -> dict:
    """Строки заданы пользователем (он сам расставил переносы): подбираем только размер шрифта, чтобы
    этот блок поместился. lay — обычная раскладка того же текста: от неё берём место (центр)."""
    ratio = cap_ratio(path)
    size0 = max(4.0, geom["cap"]) / ratio
    size = size0
    floor = max(7.0, size0 * 0.3)
    W = max(float(geom.get("max_w") or 0), geom["w"] * 1.04 + 2)
    H = max(float(geom.get("max_h") or 0), geom["h"] * 1.08 + 2)
    cx, cy = lay.get("center") or (geom["cx"], geom["cy"])
    fr = free.astype(bool) if free is not None else None
    if fr is not None and (not (0 <= int(cy) < fr.shape[0] and 0 <= int(cx) < fr.shape[1]) or int(fr.sum()) < 50):
        fr = None
    while True:
        font = _font(path, max(6, int(round(size))))
        capx = font.size * ratio
        sw_ = _stroke_at(stroke, manual, font.size / max(1.0, size0))
        pitch = max(capx * max(1.25, geom.get("spacing", 1.25)), capx * 1.12 + 2 * sw_)
        bw = max([line_width(l, font, path, capx) for l in lines] or [1.0]) + 2 * sw_
        bh = pitch * (len(lines) - 1) + capx + 2 * sw_
        if fr is not None:
            # в пузыре: блок должен почти целиком лежать на свободном месте
            g = capx * 0.45          # отступ от края пузыря — около половины высоты буквы
            x0, x1 = int(round(cx - bw / 2 - g)), int(round(cx + bw / 2 + g))
            y0, y1 = int(round(cy - bh / 2 - g)), int(round(cy + bh / 2 + g))
            inside = fr[max(0, y0):max(0, y1), max(0, x0):max(0, x1)]
            area = max(1, (x1 - x0) * (y1 - y0))
            ok = float(inside.sum()) >= 0.93 * area      # углы блока в круглом пузыре могут чуть выходить за отступ
        else:
            ok = bw <= W and bh <= H
        if ok or size <= floor:
            break
        size *= 0.955
    return {"font": font, "lines": lines, "pitch": pitch, "cap": font.size * ratio,
            "shrink": font.size / max(1.0, size0), "center": lay.get("center")}


def layout(text: str, path: str, geom: dict, scale: float = 1.0, stroke: float = 0.0,
           manual: bool = False) -> dict:
    return _memo_layout("L", _layout_real, (text, path, geom, scale, stroke, manual))


def _layout_real(text: str, path: str, geom: dict, scale: float = 1.0, stroke: float = 0.0,
                 manual: bool = False) -> dict:
    """Раскладка в рамке оригинального текста (для текста поверх рисунка)."""
    res = _layout_box(text, path, geom, geom["w"] * 1.04 + 2, geom["h"] * 1.08 + 2, scale, stroke, manual)
    # Перевод длиннее оригинала и в ту же рамку влезает только мелким. Если вокруг есть место
    # (его заранее посчитали: до соседних блоков и до края страницы) — лучше занять его, чем мельчить.
    if res["shrink"] < 0.9 and geom.get("max_w") and not geom.get("vertical"):
        big = _layout_box(text, path, geom, max(geom["max_w"], geom["w"] * 1.04 + 2),
                          max(geom["max_h"], geom["h"] * 1.08 + 2), scale, stroke, manual)
        if big["shrink"] > res["shrink"] + 0.03:
            return big
    return res


def _layout_box(text: str, path: str, geom: dict, W: float, H: float, scale: float = 1.0,
                stroke: float = 0.0, manual: bool = False) -> dict:
    cap = max(4.0, geom["cap"]) * scale
    ratio = cap_ratio(path)
    size0 = cap / ratio
    size = size0
    vertical = geom.get("vertical", False)
    floor = max(7.0, size0 * 0.3)
    while True:
        font = _font(path, max(6, int(round(size))))
        capx = font.size * ratio
        sw_ = _stroke_at(stroke, manual, font.size / max(1.0, size0))
        # строки с обводкой не должны наезжать друг на друга: между ними место под две обводки
        pitch = max(capx * max(1.25, geom.get("spacing", 1.25)), capx * 1.12 + 2 * sw_)
        if vertical:
            lines = [c for c in text if not c.isspace()] or [""]
            pitch = max(capx * max(1.1, geom.get("spacing", 1.2)), capx * 1.08 + 2 * sw_)
            ok = max(font.getlength(c) for c in lines) <= max(W, capx * 1.6)
        else:
            lines = wrap(text, font, max(8.0, W - 2 * sw_))
            if lines is None and size < size0 * 0.62:
                lines = _wrap_hyph(text, font, max(8.0, W - 2 * sw_))
            ok = lines is not None
        if ok:
            total = pitch * (len(lines) - 1) + capx
            if total <= H:
                break
        if size <= floor:
            if lines is None:
                lines = text.split() or [""]
            break
        size *= 0.955
    return {"font": font, "lines": lines, "pitch": pitch, "cap": font.size * ratio,
            "shrink": font.size / max(1.0, size0)}


_VOW = "аеёиоуыэюя"


def hyphen_points(word: str) -> list[int]:
    """Места, где русское слово можно перенести (индексы, перед которыми ставится перенос)."""
    w = word.lower()
    n = len(w)
    if n < 5 or not all(c.isalpha() for c in w):
        return []

    def typ(c: str) -> str:
        if c in _VOW:
            return "g"
        if c in "ьъй":
            return "x"
        return "s"

    t = "".join(typ(c) for c in w)
    rules = (("x", "ll"), ("gss", "ssg"), ("gs", "ssg"), ("sg", "sg"), ("gs", "sg"), ("sg", "gl"))
    pts = set()
    for left, right in rules:
        for p in range(len(left), n - len(right) + 1):
            if t[p - len(left):p] != left:
                continue
            seg = t[p:p + len(right)]
            if all(r == "l" or r == c for r, c in zip(right, seg)):
                pts.add(p)
    good = []
    for p in sorted(pts):
        if p < 2 or n - p < 3:
            continue
        if not any(c in _VOW for c in w[:p]) or not any(c in _VOW for c in w[p:]):
            continue
        good.append(p)
    return good


def make_pieces(text: str, hyphenate: bool, only: set | None = None) -> list[tuple[str, bool, bool]]:
    """Куски текста: (кусок, пробел_перед, мягкий_перенос_после).

    Строку можно закончить после любого куска. Если после куска стоит мягкий перенос
    (слово разрезано посередине), в конце строки добавляется дефис.
    """
    out: list[tuple[str, bool, bool]] = []
    for wd in text.split():
        parts = re.findall(r"[^-]+-+|[^-]+|-+", wd)
        for k, part in enumerate(parts):
            sub = [part]
            if hyphenate and (only is None or wd in only):
                m = re.match(r"^([^A-Za-zА-Яа-яЁё]*)([A-Za-zА-Яа-яЁё]+)(.*)$", part, re.S)
                if m:
                    pre, core, post = m.groups()
                    pts = hyphen_points(core)
                    if pts:
                        cuts = [0] + pts + [len(core)]
                        sub = [core[cuts[i]:cuts[i + 1]] for i in range(len(cuts) - 1)]
                        sub[0] = pre + sub[0]
                        sub[-1] = sub[-1] + post
            for j, sp in enumerate(sub):
                out.append((sp, k == 0 and j == 0, j < len(sub) - 1))
    return out


def fill_lines(pieces, font, widths: list[float], targets: list[float] | None = None) -> list[str] | None:
    """Разложить куски по строкам заданной ширины. Нужны ровно len(widths) строк."""
    i, lines = 0, []
    for li, Wd in enumerate(widths):
        cur, soft_end = "", False
        last = li == len(widths) - 1
        while i < len(pieces):
            sp_text, space, soft = pieces[i]
            cand = cur + (" " if (space and cur) else "") + sp_text
            if font.getlength(cand + ("-" if soft else "")) > Wd:
                break
            if targets and not last and cur and font.getlength(cand) > targets[li] + 0.5 * font.getlength(sp_text):
                break
            cur, soft_end = cand, soft
            i += 1
        if not cur:
            return None
        lines.append(cur + ("-" if soft_end else ""))
    return lines if i == len(pieces) else None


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


def layout_shape(text: str, path: str, geom: dict, free: np.ndarray, bubble: bool,
                 shared: bool = False, stroke: float = 0.0, manual: bool = False,
                 centers: list | None = None) -> dict | None:
    return _memo_layout("S", _layout_shape_real, (text, path, geom, free, bubble, shared, stroke, manual, centers))


def _layout_shape_real(text: str, path: str, geom: dict, free: np.ndarray, bubble: bool,
                       shared: bool = False, stroke: float = 0.0, manual: bool = False,
                       centers: list | None = None) -> dict | None:
    """Раскладка по свободному месту. В пузыре пробуем два центра: центр самого пузыря и место,
    где стоял оригинал, — и берём тот, где текст получается крупнее. Если в одном пузыре несколько
    блоков текста (shared), каждый остаётся на своём месте."""
    lens = bubble and geom.get("align", "center") == "center"
    if lens and centers:
        # общий пузырь поделён на части: текст встаёт в середину своей части и повторяет её форму
        best = None
        for cx, cy in centers:
            lay = _layout_at(text, path, geom, free, bubble, cx, cy, False, stroke, manual, 1.0)
            if lay is not None and (best is None or lay["shrink"] > best["shrink"] + 0.03):
                best = lay
        here = _layout_at(text, path, geom, free, bubble, geom["cx"], geom["cy"], False, stroke, manual, 1.0)
        if best is None or (here is not None and here["shrink"] > best["shrink"] + 0.05):
            return here
        return best
    here = _layout_at(text, path, geom, free, bubble, geom["cx"], geom["cy"], shared, stroke, manual)
    if not lens:
        return here
    fr = free.astype(bool)
    if int(fr.sum()) <= 50:
        return here
    # центр пузыря (или своей части сдвоенного пузыря) — середина самого большого круга,
    # который в него помещается; хвостик и узкие перемычки на него не влияют
    import cv2
    pad_fr = np.zeros((fr.shape[0] + 2, fr.shape[1] + 2), np.uint8)
    pad_fr[1:-1, 1:-1] = fr
    dtf = cv2.distanceTransform(pad_fr, cv2.DIST_L2, 5)[1:-1, 1:-1]
    fy, fx = np.unravel_index(int(dtf.argmax()), dtf.shape)
    # у прямоугольной рамки таких кругов много (целая полоса посередине) — берём середину этой полосы,
    # иначе текст в высокой рамке прилипал бы к её верху
    top_ = (dtf >= float(dtf.max()) - 1.5).astype(np.uint8)
    _, lab_ = cv2.connectedComponents(top_, connectivity=8)
    py_, px_ = np.nonzero(lab_ == lab_[fy, fx])
    my_, mx_ = int(round(py_.mean())), int(round(px_.mean()))
    if fr[my_, mx_] and dtf[my_, mx_] >= float(dtf.max()) - 3:
        fy, fx = my_, mx_
    fx, fy = float(fx), float(fy)
    if not fr[int(fy), int(fx)]:
        return here
    # Один блок в пузыре: строки повторяют форму пузыря.
    # Несколько блоков в одном пузыре: каждый встаёт в середину своей части, а пропорции берёт от оригинала
    # (форму «общего» пузыря делить не на что).
    mid = _layout_at(text, path, geom, free, bubble, fx, fy, shared, stroke, manual)
    # У неровного пузыря (сверху узкий, снизу широкий) самый большой круг сидит в широкой части,
    # и текст уезжал бы туда. Середина пузыря для глаза — его «центр тяжести»; берём её,
    # если текст там помещается не хуже.
    ys_, xs_ = np.nonzero(fr)
    gx, gy = float(xs_.mean()), float(ys_.mean())
    if fr[int(gy), int(gx)] and dtf[int(gy), int(gx)] >= 0.6 * float(dtf.max()) \
            and (abs(gx - fx) > 3 or abs(gy - fy) > 3):
        cen = _layout_at(text, path, geom, free, bubble, gx, gy, shared, stroke, manual)
        # (ради середины пузыря допускаем шрифт чуть мельче — до 12%: текст не по центру заметнее)
        if cen is not None and (mid is None or cen["shrink"] >= mid["shrink"] - 0.12):
            mid = cen
    if mid is None:
        return here
    if here is None or mid["shrink"] >= here["shrink"] - 0.05:
        return mid
    return here


def _layout_at(text: str, path: str, geom: dict, free: np.ndarray, bubble: bool,
               cx: float, cy: float, shared: bool = False, stroke: float = 0.0,
               manual: bool = False, min_aspect: float = 0.05) -> dict | None:
    """Подбор размера, переносов и формы текста по свободному месту.

    В пузыре текст повторяет его форму: строки у середины длиннее, к краям короче.
    Вне пузыря (или если оригинал выровнен по краю) сохраняется ширина и выравнивание оригинала.
    Сначала пробуем без переносов слов; если не помещается без сильного уменьшения — с переносами.
    """
    if not text.split():
        return None
    cap0 = max(4.0, geom["cap"])
    ratio = cap_ratio(path)
    size0 = cap0 / ratio
    H, W = free.shape[:2]
    align = geom.get("align", "center")
    spacing = min(1.6, max(1.25, geom.get("spacing", 1.25)))
    fr = free.astype(bool)
    # несколько блоков в одном пузыре: форму пузыря делить не на что — держим пропорции оригинального блока
    lens = bubble and align == "center" and not shared
    icx, icy = int(round(cx)), int(round(cy))
    if not (0 <= icx < W and 0 <= icy < H):
        return None

    # для каждой строки пикселей: сколько свободно влево и вправо от центра блока
    ok_, l_, r_ = _runs_at(fr, icx)
    left_run = np.where(ok_, cx - l_, 0.0).astype(np.float32)
    right_run = np.where(ok_, r_ - cx, 0.0).astype(np.float32)
    ys = np.flatnonzero(left_run + right_run > 0)
    if len(ys) == 0:
        return None
    # непрерывный участок по вертикали вокруг центра
    y_top = icy
    while y_top > 0 and (left_run[y_top - 1] + right_run[y_top - 1]) > 0:
        y_top -= 1
    y_bot = icy
    while y_bot < H - 1 and (left_run[y_bot + 1] + right_run[y_bot + 1]) > 0:
        y_bot += 1
    free_h = y_bot - y_top + 1
    # «тело» пузыря по вертикали: участок вокруг центра, где ширина не меньше половины ширины в центре.
    # Хвостик, перемычка к соседнему пузырю и узкие отростки в него не входят — по нему выбираем пропорции текста.
    wc = float(min(left_run[icy], right_run[icy]))
    b_top = icy
    while b_top > y_top and min(left_run[b_top - 1], right_run[b_top - 1]) >= 0.5 * wc:
        b_top -= 1
    b_bot = icy
    while b_bot < y_bot and min(left_run[b_bot + 1], right_run[b_bot + 1]) >= 0.5 * wc:
        b_bot += 1
    body_h = max(1, b_bot - b_top + 1)
    ow = geom["w"]
    # Насколько близко к краю пузыря стоял сам оригинал. Перевод не обязан держаться от края дальше, чем
    # оригинальный текст: иначе в маленьком пузыре короткая фраза выходит мельче оригинала.
    gap_x = gap_y = None
    if bubble:
        try:
            ocx, ocy = int(round(geom["cx"])), int(round(geom["cy"]))
            oy0, oy1 = int(round(geom["cy"] - geom["h"] / 2)), int(round(geom["cy"] + geom["h"] / 2))
            gaps = []
            ya_, yb_ = max(0, oy0), min(H, oy1 + 1)
            if 0 <= ocx < W and yb_ > ya_:
                ok_, l_, r_ = _runs_at(fr[ya_:yb_], ocx)
                gaps = np.minimum((geom["cx"] - geom["w"] / 2) - l_[ok_], r_[ok_] - (geom["cx"] + geom["w"] / 2)).tolist()
            if gaps:
                gap_x = float(np.percentile(gaps, 25))
            if 0 <= ocx < W and 0 <= ocy < H and fr[ocy, ocx]:
                t_ = ocy
                while t_ > 0 and fr[t_ - 1, ocx]:
                    t_ -= 1
                b_ = ocy
                while b_ < H - 1 and fr[b_ + 1, ocx]:
                    b_ += 1
                gap_y = float(min(oy0 - t_, b_ - oy1))
        except Exception:
            gap_x = gap_y = None

    def attempt(size: float, hyph: bool, widen: float = 1.06):
        font = _font(path, max(6, int(round(size))))
        cap = font.size * ratio
        sw_ = _stroke_at(stroke, manual, font.size / max(1.0, size0))
        pitch = max(cap * spacing, cap * 1.12 + 2 * sw_)
        # от края пузыря до текста — ширина одной буквы, без лишнего запаса
        lw = float(font.getlength("НОАЕТСИ")) / 7.0  # средняя ширина буквы этого шрифта
        mx, my = (lw, lw * 0.9) if bubble else (cap * 0.32, cap * 0.28)
        if bubble and ORIG_GAP:      # не дальше от края, чем стоял оригинал (но и не вплотную)
            if gap_x is not None:
                mx = min(mx, max(2.0, gap_x))
            if gap_y is not None:
                my = min(my, max(2.0, gap_y))
        mx, my = mx + sw_, my + sw_   # обводка тоже занимает место
        only = None
        if hyph and hyph is not True:
            # переносить разрешено только самые длинные слова (hyph = сколько таких слов):
            # так переносов выходит ровно столько, сколько нужно, а не в каждой строке
            only = set(sorted(set(text.split()), key=len, reverse=True)[:int(hyph)])
        pieces = make_pieces(text, bool(hyph), only)
        total = font.getlength(text)
        n_max = int(max(1, min(14, (free_h - 2 * my - cap) // pitch + 1)))
        best = None
        for n in range(1, n_max + 1):
            bh = pitch * (n - 1) + cap
            top = cy - bh / 2.0
            widths, ok = [], True
            for i in range(n):
                a = int(np.floor(top + i * pitch - my))
                b = int(np.ceil(top + i * pitch + cap + my))
                if a < y_top or b > y_bot + 1:
                    ok = False
                    break
                # Ширину строки меряем по рядам самой строки с небольшим запасом, а не по всей полосе отступа:
                # в маленьком скруглённом пузыре ряды у самого края узкие, и из-за них строка зря выходила мелкой.
                a = int(np.floor(top + i * pitch - my * ROW_K))
                b = int(np.ceil(top + i * pitch + cap + my * ROW_K))
                if lens:
                    half = float(min(left_run[a:b].min(), right_run[a:b].min()))
                    wd = 2 * (half - mx)
                elif align == "left":
                    wd = min(ow * widen + 2, float(right_run[a:b].min()) + ow / 2 - mx)
                    if float(left_run[a:b].min()) < ow / 2 - 2:
                        ok = False
                        break
                elif align == "right":
                    wd = min(ow * widen + 2, float(left_run[a:b].min()) + ow / 2 - mx)
                    if float(right_run[a:b].min()) < ow / 2 - 2:
                        ok = False
                        break
                else:
                    half = float(min(left_run[a:b].min(), right_run[a:b].min()))
                    wd = min(ow * widen + 2, 2 * (half - mx))
                if wd <= cap:
                    ok = False
                    break
                widths.append(wd)
            if not ok:
                continue
            if total > sum(widths):
                continue
            lines = None
            # форма места, смягчённая наполовину: крайние строки короче средних, но не одно слово на строку
            wmax_ = max(widths)
            soft = [0.5 * w_ + 0.5 * wmax_ for w_ in widths]   # это желаемая длина; сама строка шире места не станет
            if lens and n > 1:
                k = total / sum(soft)
                lines = fill_lines(pieces, font, widths, [k * w_ * 1.04 for w_ in soft])
            if lines is None and not lens and n > 1:
                # вне пузыря: строки примерно одной длины, без одинокого слова посреди блока
                lines = fill_lines(pieces, font, widths, [total / n * 1.05] * n)
            if lines is None:
                lines = fill_lines(pieces, font, widths)
            if lines is None:
                continue
            ends = sum(1 for l in lines[:-1] if l.endswith("-"))
            hy = ends if hyph else 0
            # строка из одного коротенького слова («Я», «НЕ», «И») посреди реплики смотрится оторванной
            orph = sum(1 for l in lines if len(lines) > 1 and " " not in l.strip()
                       and len([c for c in l if c.isalpha()]) <= 2 and not l.endswith("-")) if len(text.split()) > 2 else 0
            # разрыв слова по его собственному дефису («Л-/ЛАДНО», «ТУК-/ТУК») — тоже перенос, только без
            # лишнего знака; без нужды так не делаем
            nat = 0 if hyph else ends
            if lens:
                # насколько строки повторяют форму места: длина каждой строки ~ ширине места на её высоте
                k = total / sum(soft)
                dev = sum(abs(font.getlength(l) - k * w_) for l, w_ in zip(lines, soft)) / max(1.0, total)
                mw = max(font.getlength(l) for l in lines)
                room_w = 2 * float(min(left_run[icy], right_run[icy])) - 2 * mx
                room_h = body_h - 2 * my
                want = max(min_aspect, room_w / max(1.0, room_h))
                shape = abs(float(np.log(max(0.05, mw / bh) / want)))  # пропорции блока текста ~ пропорциям пузыря
                score = dev + 0.5 * shape + 0.9 * hy + 0.9 * nat + 0.8 * orph
                if n == 1 and int(geom.get("n_lines") or 0) == 1:
                    score -= 1.0   # в оригинале одна строка и перевод тоже влезает в одну — так и оставляем
            else:
                score = n + 0.5 * hy + 0.4 * nat + 0.6 * orph  # вне пузыря: как можно меньше строк при ширине оригинала
            if best is None or score < best[0]:
                best = (score, lines, pitch, cap, font, hy, orph)
            if not lens:
                break
        if best is None:
            return None
        _, lines, pitch, cap, font, hy, orph = best
        return {"font": font, "lines": lines, "pitch": pitch, "cap": cap, "hyph": hy, "orph": orph,
                "nat": 0 if hyph else sum(1 for l in lines[:-1] if l.endswith("-")),
                "center": (cx, cy) if (bubble and align == "center") else None,
                "shrink": font.size / max(1.0, size0)}

    floor = max(7.0, size0 * 0.3)
    sizes = []
    size = size0
    while size >= floor:
        sizes.append(size)
        size *= 0.955
    # 1) без переносов слов и в ширину оригинала: самый крупный размер, при котором текст помещается
    def first_plain(widen: float):
        for k, size in enumerate(sizes):
            lay = attempt(size, False, widen)
            if lay:
                if lay.get("nat"):
                    # Слово разорвано по его собственному дефису («Л-/ЛАДНО»). Если чуть меньшим шрифтом
                    # (до 20%) оно встаёт целиком — лучше так.
                    for small in sizes[k + 1:]:
                        if small < size * 0.8:
                            break
                        alt = attempt(small, False, widen)
                        if alt and not alt.get("nat"):
                            return alt
                if lay.get("orph"):
                    # одинокое коротенькое слово на строке: если чуть меньшим шрифтом (до 15%) строки
                    # складываются без него — лучше так
                    for small in sizes[k + 1:]:
                        if small < size * 0.85:
                            break
                        alt = attempt(small, False, widen)
                        if alt and not alt.get("orph") and not alt.get("nat"):
                            return alt
                return lay
        return None

    plain = first_plain(1.06)
    WIDE = 1.5
    if plain and plain["shrink"] >= 0.9:
        if not lens and len(plain["lines"]) > max(1, int(geom.get("n_lines") or 1)):
            # строк вышло больше, чем в оригинале: если рядом есть место, лучше блок пошире, чем лишняя строка
            wide = first_plain(WIDE)
            if wide and len(wide["lines"]) < len(plain["lines"]) and wide["shrink"] >= plain["shrink"] - 0.01:
                return wide
        return plain
    if not lens:
        # 2) вне пузыря: если рядом есть свободное место, даём блоку стать шире оригинала (до полутора раз)
        wide = first_plain(WIDE)
        if wide and (plain is None or wide["shrink"] > plain["shrink"] + 0.03):
            plain = wide
    if plain and plain["shrink"] >= (0.9 if lens else 0.62):
        return plain
    # 3) без переносов пришлось бы уменьшать (в пузыре — мельче 90%, вне пузыря — мельче 62%):
    #    тогда пробуем переносы слов. Каждый перенос «стоит» как уменьшение шрифта на 15%
    #    (в пузыре на 5%): выбираем самый дешёвый вариант.
    best, best_cost = plain, (1 - plain["shrink"]) if plain else 9.0
    for size in sizes:
        if plain and size <= plain["font"].size:
            break
        for level in (1, 2, True):       # сначала переносим одно самое длинное слово, потом два, потом любые
            lay = attempt(size, level, 1.06 if lens else WIDE)
            if lay:
                cost = (1 - lay["shrink"]) + (0.05 if lens else 0.15) * lay["hyph"]
                if cost < best_cost:
                    best, best_cost = lay, cost
                break
    return best


def render(text: str, path: str, geom: dict, st: dict, origin: tuple[int, int],
           free: np.ndarray | None = None, bubble: bool = False,
           adj: dict | None = None, shared: bool = False,
           centers: list | None = None, bold_all: bool = False) -> tuple[Image.Image, int, int, dict]:
    """Нарисовать перевод. Возвращает (слой RGBA, left, top на странице, layout-info).
    bold_all — вся фраза жирная; отдельные жирные куски помечены в тексте метками B_ON/B_OFF."""
    lay = None
    tail = 0
    # Жирность: буквы утолщаются на месте, ширина строк и переносы от неё не зависят.
    # Оформление отдельных слов: жирный, курсив, подчёркнутый, свой цвет — у каждой буквы свой набор.
    src_chars, src_flags, src_style = None, None, None
    wcolors = list(st.get("word_colors") or [])
    ladj = list(st.get("letter_adj") or [])
    caps = (adj or {}).get("caps")
    if caps == "all":            # «ВСЕ»: все буквы заглавные
        text = text.upper()
    if bold_all or caps == "small" or any(is_mark(c) for c in text):
        chars, styles = [], []
        cur_ = {"b": bold_all, "i": False, "u": False, "s": False, "c": None, "a": None, "sc": False}
        for ch_ in text:
            if ch_ == B_ON:
                cur_["b"] = True
            elif ch_ == B_OFF:
                cur_["b"] = bold_all
            elif ch_ == I_ON:
                cur_["i"] = True
            elif ch_ == I_OFF:
                cur_["i"] = False
            elif ch_ == U_ON:
                cur_["u"] = True
            elif ch_ == U_OFF:
                cur_["u"] = False
            elif ch_ == S_ON:
                cur_["s"] = True
            elif ch_ == S_OFF:
                cur_["s"] = False
            elif ch_ == C_OFF:
                cur_["c"] = None
            elif "\ue100" <= ch_ <= "\ue1ff":
                k_ = ord(ch_) - 0xE100
                cur_["c"] = wcolors[k_] if k_ < len(wcolors) else None
            elif ch_ == L_OFF:
                cur_["a"] = None
            elif "\ue200" <= ch_ <= "\ue2ff":
                k_ = ord(ch_) - 0xE200
                cur_["a"] = ladj[k_] if k_ < len(ladj) else None
            else:
                if caps == "small" and ch_.islower() and len(ch_.upper()) == 1 and ch_.upper() != ch_:
                    # «Кап»: строчные — маленькими заглавными
                    chars.append(ch_.upper())
                    styles.append(dict(cur_, sc=True))
                    continue
                chars.append(ch_)
                styles.append(dict(cur_))
        text = "".join(chars)
        src_chars = [c for c in chars if not c.isspace()]
        src_style = [sy for c, sy in zip(chars, styles) if not c.isspace()]
        src_flags = [sy["b"] for sy in src_style]
    if not has_glyph(path, "~"):
        mt = re.search(r"~+$", text)
        if mt and text[:mt.start()].strip():
            # В шрифте нет волнистой черты, а текст ею кончается («Ах~»). Черту дорисуем после слова сами,
            # и размер букв подбираем без неё — иначе из-за неё слово вышло бы мельче оригинала.
            tail = len(mt.group())
            text = text[:mt.start()].rstrip()
            # Черта тоже занимает место: в оригинале она входит в ту же рамку, что и буквы.
            # Оставляем под неё долю ширины, иначе звук с чертой выходит шире оригинала.
            n_let = max(1, len(text.replace(" ", "")))
            # (только если в оригинале черта тоже была: иначе ширина оригинала — это одни буквы,
            # и черта перевода просто встанет рядом, где в оригинале стояло сердечко)
            keep = (n_let * 0.8) / (n_let * 0.8 + tail * 0.95) if geom.get("flat_marks") else 1.0
            geom = dict(geom)
            geom["w"] = geom["w"] * keep
            if geom.get("max_w"):
                geom["max_w"] = geom["max_w"] * keep
    if adj and adj.get("vert") and not geom.get("vertical"):
        # буквы столбиком по желанию: столбик высотой с длинную сторону рамки оригинала
        geom = dict(geom, vertical=True, w=min(geom["w"], geom["h"]), h=max(geom["w"], geom["h"]))
        geom.pop("max_w", None)
    sw0 = float(st.get("stroke_w") or 0) if st.get("stroke") else 0.0
    man = bool(st.get("stroke_manual"))
    own_lines = text.split("\n") if ("\n" in text and not geom.get("vertical")) else None
    if "\n" in text:
        text = " ".join(text.split())
    # (небольшой наклон — до 6 градусов — вписыванию в пузырь не мешает: запас по краям его покрывает)
    use_free = free is not None and abs(geom.get("angle", 0)) < 6 and not geom.get("vertical")
    if use_free:
        lay = layout_shape(text, path, geom, free, bubble, shared, sw0, man, centers)
    if lay is None:
        lay = layout(text, path, geom, stroke=sw0, manual=man)
    if own_lines:      # переносы расставил пользователь — строки не трогаем, подбираем только размер
        lay = layout_fixed(own_lines, path, geom, lay, free if use_free else None, sw0, man)
    font, lines, pitch, cap = lay["font"], lay["lines"], lay["pitch"], lay["cap"]
    if adj and abs(float(adj.get("scale", 1.0)) - 1.0) > 0.005:
        # ручная правка размера: те же строки, другой размер шрифта
        k = max(0.3, min(4.0, float(adj["scale"])))
        font = _font(path, max(6, int(round(font.size * k))))
        k = font.size / lay["font"].size
        pitch, cap = pitch * k, cap * k
        lay = dict(lay, shrink=lay["shrink"] * k)
    if adj and adj.get("ls"):      # расстояние между строками, заданное вручную
        pitch = pitch * max(0.5, min(3.0, float(adj["ls"])))
    sw = 0
    if st.get("stroke") and st.get("stroke_w", 0) > 0:
        if st.get("stroke_manual"):
            sw = int(round(max(1.0, st["stroke_w"])))       # задано вручную — берём как есть, в пикселях
        else:
            sw = int(round(max(1.0, st["stroke_w"] * lay["shrink"])))
            sw = min(sw, max(1, int(cap * 0.3)))
    # какие буквы готовых строк жирные: идём по строкам и сверяем буквы с исходным текстом по порядку
    line_flags, bold_w, line_style, all_style = None, 0, None, None
    if src_style:
        line_style, idx, prev = [], 0, {"b": False, "i": False, "u": False, "s": False, "c": None, "a": None, "sc": False}
        for l in lines:
            ls_ = []
            for c in l:
                if not c.isspace() and idx < len(src_chars) and c == src_chars[idx]:
                    prev = src_style[idx]
                    idx += 1
                ls_.append(prev)       # пробел и дефис переноса — как у соседней буквы
            line_style.append(ls_)
        all_style = line_style
        if any(src_flags):
            line_flags = [[sy["b"] for sy in ls_] for ls_ in line_style]
            bold_w = max(1, int(round(cap * 0.055)))
        if not any(sy["i"] or sy["u"] or sy["s"] or sy["c"] for sy in src_style):
            line_style = None
    # Мастерская: трекинг, кернинг, свои размер/поворот/сдвиг букв, капитель — тогда буквы ставим по одной.
    track = float(adj.get("track", 0) or 0) / 1000.0 * font.size if adj else 0.0
    kern_off = bool(adj and adj.get("kern") == "off")
    gl = None
    if abs(track) > 0.01 or kern_off or (all_style and any(sy.get("a") or sy.get("sc") for ls_ in all_style for sy in ls_)):
        gl, widths = _glyph_table(lines, all_style, font, path, cap, track, kern_off)
    else:
        widths = [line_width(l, font, path, cap) for l in lines]
    bw = max(widths) if widths else 1
    bh = pitch * (len(lines) - 1) + cap
    gpad = 0
    if gl:
        for row in gl:
            for gx, f_, gdy, grot, adv in row:
                gpad = max(gpad, max(0, f_.size - font.size) + abs(gdy) + (f_.size * 0.35 if grot else 0))
    pad = int(sw + bold_w + font.size * 0.6 + 6 + gpad)
    tail_w = cap * (0.85 * tail + 0.1) if tail else 0.0
    padx = pad + int(math.ceil(tail_w))          # место под висячую черту (с обеих сторон, чтобы центр не уехал)
    cw, ch = int(bw + 2 * padx) + 2, int(bh + 2 * pad) + 2
    layer = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    align = "center" if geom.get("vertical") else geom.get("align", "center")
    # Два прохода: сначала обводка всех строк, потом заливка всех строк.
    # Иначе обводка следующей строки закрашивает буквы предыдущей.
    spots = []
    for i, line in enumerate(lines):
        base_y = pad + cap + i * pitch
        if align == "left":
            x, anchor = padx, "ls"
        elif align == "right":
            x, anchor = padx + bw, "rs"
        else:
            x, anchor = padx + bw / 2.0, "ms"
        spots.append((x, base_y, line, anchor))

    def wave(fill, extra: int, d=d) -> None:
        x, base_y, line, anchor = spots[-1]
        w = widths[-1]
        end = x + w if anchor[0] == "l" else (x if anchor[0] == "r" else x + w / 2.0)
        x0, x1 = end + cap * 0.12, end + tail_w
        mid, amp = base_y - cap * 0.45, cap * 0.16
        pts = [(x0 + (x1 - x0) * t / 40.0, mid - amp * math.sin(2 * math.pi * tail * t / 40.0)) for t in range(41)]
        wd = max(2, int(round(cap * 0.15))) + 2 * extra
        d.line(pts, fill=fill, width=wd, joint="curve")
        r = wd / 2.0
        for px_, py_ in (pts[0], pts[-1]):
            d.ellipse((px_ - r, py_ - r, px_ + r, py_ + r), fill=fill)

    def line_x0(li: int) -> float:
        x, _b, _l, anchor = spots[li]
        total = widths[li]
        return x if anchor[0] == "l" else (x - total if anchor[0] == "r" else x - total / 2.0)

    def draw_lines(dd, fill, width: int = 0) -> None:
        """Все строки: обычным способом или (мастерская) по одной букве."""
        for li, (x, base_y, line, anchor) in enumerate(spots):
            if not line:
                continue
            if gl is None:
                _draw_line(dd, x, base_y, line, font, path, cap, anchor, fill, width)
                continue
            x0 = line_x0(li)
            for k, ch in enumerate(line):
                gx, f_, gdy, grot, adv = gl[li][k]
                _glyph(dd, x0 + gx, base_y + gdy, ch, f_, fill, width, grot, cap, path, adv)

    def bold_pass(dd, fill, width: int) -> None:
        """Поверх обычных букв — те же буквы потолще, только на жирных кусках."""
        if not line_flags:
            return
        if gl is not None:
            for li, ((x, base_y, line, anchor), lf) in enumerate(zip(spots, line_flags)):
                x0 = line_x0(li)
                for k, ch in enumerate(line):
                    if lf[k] and not ch.isspace():
                        gx, f_, gdy, grot, adv = gl[li][k]
                        _glyph(dd, x0 + gx, base_y + gdy, ch, f_, fill, width, grot, cap, path, adv)
            return
        for (x, base_y, line, anchor), lf, total in zip(spots, line_flags, widths):
            x0 = x if anchor[0] == "l" else (x - total if anchor[0] == "r" else x - total / 2.0)
            i = 0
            while i < len(line):
                if not lf[i] or line[i].isspace():
                    i += 1
                    continue
                j = i
                while j < len(line) and lf[j]:
                    j += 1
                seg = line[i:j].rstrip()
                if seg:
                    dd.text((x0 + font.getlength(line[:i]), base_y), seg, font=font, fill=fill, anchor="ls",
                            stroke_width=width, stroke_fill=fill)
                i = j

    if sw > 0:
        draw_lines(d, st["stroke"], sw)
        bold_pass(d, st["stroke"], sw + bold_w)
        if tail:
            wave(st["stroke"], sw)
    fx = st.get("fx") or {}
    mg, sg = grad_specs(fx)
    box = (padx, pad, padx + bw, pad + bh)
    if sw > 0 and sg:
        # переход цвета у обводки: на слое пока только обводка — перекрашиваем её, прозрачность та же
        a_ = np.asarray(layer).copy()
        a_[..., :3] = grad_fill(cw, ch, box, sg, st.get("stroke") or "#ffffff", sw)
        layer = Image.fromarray(a_, "RGBA")
        d = ImageDraw.Draw(layer)
    sa = max(0.0, min(1.0, float(fx.get("stroke_a", 100)) / 100.0))
    fa = max(0.0, min(1.0, float(fx.get("fill_a", 100)) / 100.0))
    if sw > 0 and sa < 0.999:              # обводка полупрозрачная: пока на слое только она — гасим её
        a_ = np.asarray(layer).copy()
        a_[..., 3] = (a_[..., 3].astype(np.float32) * sa).astype(np.uint8)
        layer = Image.fromarray(a_, "RGBA")
        d = ImageDraw.Draw(layer)
    grad = st.get("grad")
    if mg:
        grad = {"manual": mg}
    if grad and (grad.get("manual") or len(grad.get("stops") or []) == 3):
        # Переход цвета как в оригинале: буквы рисуем отдельно и красим по высоте строки или по ширине блока.
        fl = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        df = ImageDraw.Draw(fl)
        draw_lines(df, "#ffffff")
        bold_pass(df, "#ffffff", bold_w)
        if tail:
            wave("#ffffff", 0, df)
        alpha = np.asarray(fl)[..., 3]
        if grad.get("manual"):
            rgb = grad_fill(cw, ch, box, grad["manual"], st.get("fill", "#000000")).astype(np.float32)
        elif grad.get("dir") == "h":
            t = np.clip((np.arange(cw, dtype=np.float32) - padx) / max(1.0, bw), 0, 1)[None, :].repeat(ch, 0)
        else:
            yy = np.arange(ch, dtype=np.float32)
            # к какой строке относится ряд: граница — посередине между низом одной строки и верхом следующей
            # (значки над буквами, как у «Й», должны краситься вместе со своей строкой, а не с верхней)
            bases = [base_y for _, base_y, _, _ in spots]
            cuts = np.array([(bases[k - 1] + bases[k] - cap) / 2.0 for k in range(1, len(bases))], np.float32)
            near = np.searchsorted(cuts, yy, side="right") if len(cuts) else np.zeros(ch, np.int64)
            tops = np.array([base_y - cap for _, base_y, _, _ in spots], np.float32)[near]
            t = np.clip((yy - tops) / max(1.0, cap), 0, 1)[:, None].repeat(cw, 1)
        if not grad.get("manual"):
            stops = np.array([[int(c[i:i + 2], 16) for i in (1, 3, 5)] for c in grad["stops"]], np.float32)
            t2 = t * 2.0
            i0 = np.minimum(t2.astype(np.int32), 1)
            f = (t2 - i0)[..., None]
            rgb = stops[i0] * (1 - f) + stops[i0 + 1] * f
        if fa < 0.999:
            alpha = (alpha.astype(np.float32) * fa).astype(np.uint8)
        fill_img = np.dstack([np.clip(rgb, 0, 255).astype(np.uint8), alpha])
        layer.alpha_composite(Image.fromarray(fill_img, "RGBA"))
    elif fa < 0.999:
        # буквы полупрозрачные: рисуем их отдельно, гасим и кладём поверх обводки
        fl = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        df = ImageDraw.Draw(fl)
        draw_lines(df, st.get("fill", "#000000"))
        bold_pass(df, st.get("fill", "#000000"), bold_w)
        if tail:
            wave(st.get("fill", "#000000"), 0, df)
        a_ = np.asarray(fl).copy()
        a_[..., 3] = (a_[..., 3].astype(np.float32) * fa).astype(np.uint8)
        layer.alpha_composite(Image.fromarray(a_, "RGBA"))
    else:
        draw_lines(d, st.get("fill", "#000000"))
        bold_pass(d, st.get("fill", "#000000"), bold_w)
        if tail:
            wave(st.get("fill", "#000000"), 0)
    # свечение внутри и тиснение кладутся только на сами буквы (не на обводку) — нужна их маска
    ig = fx.get("inglow") if isinstance(fx.get("inglow"), dict) and fx["inglow"].get("on") else None
    bv = fx.get("bevel") if isinstance(fx.get("bevel"), dict) and fx["bevel"].get("on") else None
    fm = None
    if ig or (bv and bv.get("mode") == "emboss"):
        fm = Image.new("RGBA", (cw, ch), (0, 0, 0, 0))
        dm = ImageDraw.Draw(fm)
        draw_lines(dm, "#ffffff")
        bold_pass(dm, "#ffffff", bold_w)
        if tail:
            wave("#ffffff", 0, dm)
    if line_style:
        _word_styles(layer, spots, line_style, widths, font, cap, sw, bold_w, st, gl=gl, path=path, mask=fm)
    if fm is not None:
        fa_m = np.asarray(fm)[..., 3]
        if ig:
            layer = _inner_glow(layer, fa_m, ig, cap)
        if bv and bv.get("mode") == "emboss":
            layer = _emboss(layer, fa_m, bv, cap)
    # высота и ширина букв: растягиваем готовые строки (как «масштаб по вертикали/горизонтали» в фотошопе);
    # центр фразы остаётся на месте
    vs = max(0.3, min(3.0, float(adj.get("vs", 1) or 1))) if adj else 1.0
    hs = max(0.3, min(3.0, float(adj.get("hs", 1) or 1))) if adj else 1.0
    if abs(vs - 1.0) > 0.005 or abs(hs - 1.0) > 0.005:
        layer = layer.resize((max(1, int(round(cw * hs))), max(1, int(round(ch * vs)))), Image.LANCZOS)
        bw = bw * hs
    skew = float(adj.get("skew", 0) or 0) if adj else 0.0
    if abs(skew) >= 0.1:
        # наклон всей фразы (как «искусственный курсив»): верх уходит вправо, середина на месте
        k = math.tan(math.radians(max(-45.0, min(45.0, skew))))
        H_ = layer.height
        extra = int(math.ceil(abs(k) * H_)) + 2
        W_ = layer.width + extra
        # x_исх = x_нов - extra/2 - k·(H/2 - y)
        layer = layer.transform((W_, H_), Image.AFFINE, (1, k, -extra / 2.0 - k * H_ / 2.0, 0, 1, 0),
                                resample=Image.BICUBIC)
    if adj and (adj.get("warp") or adj.get("mesh")):
        layer = warp_layer(layer, adj.get("warp"), adj.get("mesh"))
    if adj and (adj.get("flipx") or adj.get("flipy")):          # отражение, как «Отразить по горизонтали/вертикали»
        if adj.get("flipx"):
            layer = layer.transpose(Image.FLIP_LEFT_RIGHT)
        if adj.get("flipy"):
            layer = layer.transpose(Image.FLIP_TOP_BOTTOM)
    if fx.get("wear"):
        layer = _wear(layer, fx, cap)
    layer = _behind(layer, fx, cap)
    angle = geom.get("angle", 0.0)
    if adj and adj.get("rot"):
        angle -= float(adj["rot"])       # ручной поворот: плюс — по часовой стрелке
    if abs(angle) >= 0.5:
        layer = layer.rotate(angle, resample=Image.BICUBIC, expand=True)
    cx = origin[0] + geom["cx"]
    cy = origin[1] + geom["cy"]
    if lay.get("center"):
        cx, cy = origin[0] + lay["center"][0], origin[1] + lay["center"][1]
    if adj:  # ручной сдвиг
        cx += float(adj.get("dx", 0))
        cy += float(adj.get("dy", 0))
        base = float(adj.get("base", 0) or 0)
        if base:     # смещение строки вверх (плюс) или вниз — вдоль наклона текста
            a_ = math.radians(angle)
            cx -= base * math.sin(a_)
            cy -= base * math.cos(a_)
    # выравнивание по краю: держим тот же левый (или правый) край, что в оригинале
    shift = 0.0
    if align == "left":
        shift = (bw - geom["w"]) / 2.0
    elif align == "right":
        shift = -(bw - geom["w"]) / 2.0
    if shift:
        a = math.radians(angle)
        cx += shift * math.cos(a)
        cy -= shift * math.sin(a)
    left = int(round(cx - layer.width / 2.0))
    top = int(round(cy - layer.height / 2.0))
    quad = None
    persp = adj.get("persp") if adj else None
    if persp and len(persp) == 4 and any(abs(float(v)) > 0.5 for pt in persp for v in pt):
        # перспектива: углы текста растянуты туда, куда их утащили (как надпись на стене или вывеске)
        layer, mx, my, quad = _perspective(layer, persp)
        left, top = left + mx, top + my
        quad = [[round(left + qx, 1), round(top + qy, 1)] for qx, qy in quad]
    info_ = {"size": font.size, "shrink": round(lay["shrink"], 3), "lines": len(lines),
             "rows": [str(l) for l in lines], "stroke_w": sw}
    if quad:
        info_["quad"] = quad
    return layer, left, top, info_


WARP_FORMS = ("arc", "arch", "bulge", "wave", "flag", "fisheye", "inflate", "squeeze", "twist", "rise")


def _mesh_forward(src: np.ndarray, pts: np.ndarray) -> np.ndarray:
    """Сетка: каждая ячейка (мелкая, сглаженная между узлами) переносится туда, куда утащили её углы."""
    import cv2
    h0, w0 = src.shape[:2]
    n = pts.shape[0] - 1
    d = pts * np.array([w0, h0], np.float32)
    pad_x = int(np.abs(d[..., 0]).max()) + 3
    pad_y = int(np.abs(d[..., 1]).max()) + 3
    W, H = w0 + 2 * pad_x, h0 + 2 * pad_y
    m = max(n * 4, 8)

    def disp(a_, b_):                     # сдвиг в точке (a, b) ∈ [0,1]² — плавно между узлами
        fx, fy = a_ * n, b_ * n
        i, j = min(n - 1, int(fx)), min(n - 1, int(fy))
        tx, ty = fx - i, fy - j
        tx, ty = tx * tx * (3 - 2 * tx), ty * ty * (3 - 2 * ty)
        return (d[j, i] * (1 - tx) * (1 - ty) + d[j, i + 1] * tx * (1 - ty)
                + d[j + 1, i] * (1 - tx) * ty + d[j + 1, i + 1] * tx * ty)

    S = np.zeros((m + 1, m + 1, 2), np.float32)
    D = np.zeros((m + 1, m + 1, 2), np.float32)
    for j in range(m + 1):
        for i in range(m + 1):
            a_, b_ = i / m, j / m
            S[j, i] = (a_ * (w0 - 1), b_ * (h0 - 1))
            D[j, i] = S[j, i] + disp(a_, b_) + (pad_x, pad_y)
    out = np.zeros((H, W, 4), np.uint8)
    for j in range(m):
        for i in range(m):
            for tri in ((0, 0), (1, 0), (0, 1)), ((1, 0), (1, 1), (0, 1)):
                st = np.float32([S[j + dy, i + dx] for dx, dy in tri])
                dt = np.float32([D[j + dy, i + dx] for dx, dy in tri])
                x0, y0 = np.floor(dt.min(0)).astype(int) - 1
                x1, y1 = np.ceil(dt.max(0)).astype(int) + 2
                x0, y0, x1, y1 = max(0, x0), max(0, y0), min(W, x1), min(H, y1)
                if x1 <= x0 or y1 <= y0:
                    continue
                M = cv2.getAffineTransform(st, (dt - np.float32([x0, y0])).astype(np.float32))
                piece = cv2.warpAffine(src, M, (x1 - x0, y1 - y0), flags=cv2.INTER_LINEAR,
                                       borderMode=cv2.BORDER_CONSTANT, borderValue=(0, 0, 0, 0))
                mk = np.zeros((y1 - y0, x1 - x0), np.uint8)
                poly = np.round(dt - (x0, y0)).astype(np.int32)
                cv2.fillConvexPoly(mk, poly, 1)
                cv2.polylines(mk, [poly], True, 1, 1)        # без щелей между треугольниками
                roi = out[y0:y1, x0:x1]
                sel = mk.astype(bool) & (piece[..., 3] > 0)
                roi[sel] = piece[sel]
    return out


def warp_layer(layer: Image.Image, warp: dict | None, mesh: dict | None) -> Image.Image:
    """Изгиб текста, как «Деформация текста» в фотошопе (дуга, арка, волна, флаг…), и сетка с ручками.
    warp: {form, bend −100…100, hd, vd −100…100}; mesh: {n, pts: [[dx, dy], …]} — сдвиги узлов в долях слоя."""
    import cv2
    src = np.asarray(layer)
    if src.shape[0] < 2 or src.shape[1] < 2:
        return layer
    if isinstance(mesh, dict) and mesh.get("pts"):
        n = int(mesh.get("n", 4))
        if 2 <= n <= 8 and len(mesh["pts"]) == (n + 1) * (n + 1):
            pts = np.array(mesh["pts"], np.float32).reshape(n + 1, n + 1, 2)
            if np.abs(pts).max() > 1e-4:
                src = _mesh_forward(np.ascontiguousarray(src), pts)
    h0, w0 = src.shape[:2]
    form = None
    b = hd = vd = 0.0
    if isinstance(warp, dict) and warp.get("form") in WARP_FORMS:
        form = warp["form"]
        b = max(-1.0, min(1.0, float(warp.get("bend", 0)) / 100.0))
        hd = max(-1.0, min(1.0, float(warp.get("hd", 0)) / 100.0))
        vd = max(-1.0, min(1.0, float(warp.get("vd", 0)) / 100.0))
    if not form:
        return Image.fromarray(np.ascontiguousarray(src), "RGBA")
    # запас вокруг: изгиб уводит буквы вверх-вниз
    py = int(h0 * (0.7 * abs(b) + 0.5 * abs(hd)) + 4)
    px = int(w0 * (0.25 * abs(vd)) + 4)
    if form in ("inflate", "fisheye", "twist"):
        py, px = py + int(h0 * 0.3 * abs(b)), px + int(w0 * 0.15 * abs(b))
    W, H = w0 + 2 * px, h0 + 2 * py
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    x = xx - px
    y = yy - py
    cx, cy = w0 / 2.0, h0 / 2.0
    u = (x - cx) / max(1.0, cx)                  # −1…1 по ширине
    v = (y - cy) / max(1.0, cy)                  # −1…1 по высоте
    if form == "arc":                            # дуга: вся строка идёт по дуге
        y = y + b * 0.5 * h0 * (1 - u * u)
    elif form == "arch":                         # арка: верх выгнут сильнее, низ слабее
        y = y + b * 0.5 * h0 * (1 - u * u) * (0.75 - 0.25 * v)
    elif form == "bulge":                        # выпуклость: середина выше и ниже краёв
        y = cy + (y - cy) / np.maximum(0.2, 1.0 + b * 1.0 * (1 - u * u))
    elif form == "squeeze":                      # сжатие: середина ниже краёв
        y = cy + (y - cy) / np.maximum(0.2, 1.0 - b * 0.5 * (1 - u * u))
    elif form == "wave":                         # волна: две волны по строке
        y = y + b * 0.22 * h0 * np.sin(np.pi * u * 2)
    elif form == "flag":                         # флаг: одна плавная волна
        y = y + b * 0.3 * h0 * np.sin(np.pi * u)
    elif form == "rise":                         # подъём: строка поднимается вправо
        y = y + b * 0.45 * h0 * u
    elif form in ("inflate", "fisheye"):         # вздутие / рыбий глаз: середина крупнее
        r2 = u * u + v * v if form == "inflate" else np.minimum(1.0, u * u + v * v)
        s_ = 1.0 + b * (0.6 if form == "inflate" else 0.9) * np.clip(1 - r2, 0, 1)
        x = cx + (x - cx) / np.maximum(0.2, s_)
        y = cy + (y - cy) / np.maximum(0.2, s_)
    elif form == "twist":                        # скручивание: середина повёрнута сильнее краёв
        r = np.sqrt(np.clip(u * u + v * v, 0, 4))
        ang = -b * (np.pi / 3) * np.clip(1 - r / 1.5, 0, 1)
        ca, sa = np.cos(ang), np.sin(ang)
        dx_, dy_ = x - cx, y - cy
        x, y = cx + dx_ * ca - dy_ * sa, cy + dx_ * sa + dy_ * ca
    if hd:                                       # искажение ↔: одна сторона крупнее (перспектива)
        y = cy + (y - cy) / np.maximum(0.2, 1.0 + hd * 0.6 * ((x - cx) / max(1.0, cx)))
    if vd:                                       # искажение ↕: верх или низ шире
        x = cx + (x - cx) / np.maximum(0.2, 1.0 + vd * 0.6 * ((y - cy) / max(1.0, cy)))
    out = cv2.remap(np.ascontiguousarray(src), x.astype(np.float32), y.astype(np.float32), cv2.INTER_LINEAR,
                    borderMode=cv2.BORDER_CONSTANT, borderValue=(0, 0, 0, 0))
    a = out[..., 3]
    ys, xs = np.nonzero(a)
    if len(ys):        # лишние прозрачные поля обрезаем, но так, чтобы середина осталась серединой
        mx = min(xs.min(), W - 1 - xs.max())
        my = min(ys.min(), H - 1 - ys.max())
        out = out[my:H - my, mx:W - mx]
    return Image.fromarray(np.ascontiguousarray(out), "RGBA")


def _persp_coeffs(out_pts, in_pts) -> list:
    """Коэффициенты PIL PERSPECTIVE: для точки результата — где она в исходной картинке."""
    m = []
    for (x, y), (u, v) in zip(out_pts, in_pts):
        m.append([x, y, 1, 0, 0, 0, -u * x, -u * y])
        m.append([0, 0, 0, x, y, 1, -v * x, -v * y])
    rhs = [c for pt in in_pts for c in pt]
    return np.linalg.solve(np.array(m, np.float64), np.array(rhs, np.float64)).tolist()


def _perspective(layer: Image.Image, persp) -> tuple:
    """Углы букв (рамка вокруг нарисованного) сдвигаются на persp[k] = (dx, dy): левый верх, правый верх,
    правый низ, левый низ. Возвращает (новый слой, сдвиг его левого верха, углы четырёхугольника в слое)."""
    a = np.asarray(layer)[..., 3]
    ys, xs = np.nonzero(a)
    if not len(xs):
        return layer, 0, 0, None
    bx0, by0, bx1, by1 = float(xs.min()), float(ys.min()), float(xs.max() + 1), float(ys.max() + 1)
    src = [(bx0, by0), (bx1, by0), (bx1, by1), (bx0, by1)]
    dst = [(sx + float(p[0]), sy + float(p[1])) for (sx, sy), p in zip(src, persp)]
    minx = min(0.0, min(x for x, _ in dst))
    miny = min(0.0, min(y for _, y in dst))
    maxx = max(float(layer.width), max(x for x, _ in dst))
    maxy = max(float(layer.height), max(y for _, y in dst))
    W, H = int(math.ceil(maxx - minx)) + 4, int(math.ceil(maxy - miny)) + 4
    shifted = [(x - minx, y - miny) for x, y in dst]
    try:
        coeffs = _persp_coeffs(shifted, src)
    except np.linalg.LinAlgError:
        return layer, 0, 0, None
    out = layer.transform((W, H), Image.PERSPECTIVE, coeffs, resample=Image.BICUBIC)
    return out, int(math.floor(minx)), int(math.floor(miny)), shifted


def _rgba(c: str, a: float) -> tuple:
    c = (c or "#000000").lstrip("#")
    return (int(c[0:2], 16), int(c[2:4], 16), int(c[4:6], 16), int(round(255 * max(0.0, min(1.0, a)))))


def _shadow(layer: Image.Image, sh: dict, cap: float) -> Image.Image:
    """Тень под текстом (вместе с обводкой): сдвиг и размытие — в долях высоты букв, чтобы не зависеть от размера."""
    from PIL import ImageFilter
    dx = float(sh.get("dx", 8)) / 100.0 * cap
    dy = float(sh.get("dy", 8)) / 100.0 * cap
    blur = max(0.0, float(sh.get("blur", 10)) / 100.0 * cap)
    a = max(0.0, min(1.0, float(sh.get("alpha", 70)) / 100.0))
    m = int(math.ceil(max(abs(dx), abs(dy)) + blur * 3)) + 2
    W, H = layer.width + 2 * m, layer.height + 2 * m
    alpha = Image.new("L", (W, H), 0)
    alpha.paste(layer.getchannel("A"), (m + int(round(dx)), m + int(round(dy))))
    if blur > 0.3:
        alpha = alpha.filter(ImageFilter.GaussianBlur(blur))
    col = _rgba(sh.get("color", "#000000"), 1.0)
    shadow = Image.new("RGBA", (W, H), col[:3] + (0,))
    shadow.putalpha(alpha.point(lambda v: int(v * a)))
    shadow.alpha_composite(layer, (m, m))
    return shadow


GRAD_STYLES = ("linear", "radial", "reflected", "diamond", "angle")


def _hex3(c) -> np.ndarray:
    c = str(c or "#000000").lstrip("#")
    try:
        return np.array([int(c[0:2], 16), int(c[2:4], 16), int(c[4:6], 16)], np.float32)
    except ValueError:
        return np.zeros(3, np.float32)


def _norm_grad(g) -> dict | None:
    """Градиент в одном виде: точки цвета, стиль, угол, масштаб, обратить, непрозрачность.
    Понимает и старую запись (два цвета c1, c2)."""
    if not isinstance(g, dict) or not g.get("on"):
        return None
    stops = g.get("stops")
    angle = float(g.get("angle", 90))
    if not stops:            # старая запись: угол считался по экрану вниз, первый цвет — в начале
        stops = [[0, g.get("c1") or "#ffee00"], [100, g.get("c2") or "#ff3300"]]
        angle = (-angle) % 360
    stops = sorted([[max(0.0, min(100.0, float(p))), str(c)] for p, c in stops if c], key=lambda s: s[0])
    if len(stops) < 2:
        return None
    return {"stops": stops, "style": g.get("style") if g.get("style") in GRAD_STYLES else "linear",
            "angle": angle, "scale": max(10.0, min(300.0, float(g.get("scale", 100)))),
            "reverse": bool(g.get("reverse")), "opacity": max(0.0, min(100.0, float(g.get("opacity", 100))))}


def grad_specs(fx: dict) -> tuple:
    """(градиент букв, градиент обводки) из настроек фразы."""
    g, s = fx.get("grad"), fx.get("sgrad")
    fg, sg = _norm_grad(g), _norm_grad(s)
    if isinstance(g, dict) and g.get("target") in ("stroke", "both") and not s:   # старая запись
        sg = fg
        if g.get("target") == "stroke":
            fg = None
    return fg, sg


def grad_fill(w: int, h: int, box, g: dict, base: str, grow: float = 0) -> np.ndarray:
    """Цвета градиента (h, w, 3) по блоку текста — как «Наложение градиента» в фотошопе:
    стиль, угол, масштаб, обратить; непрозрачность смешивает с обычным цветом base."""
    x0, y0, x1, y1 = box
    x0, y0, x1, y1 = x0 - grow, y0 - grow, x1 + grow, y1 + grow
    cx, cy = (x0 + x1) / 2.0, (y0 + y1) / 2.0
    hw, hh = max(1.0, (x1 - x0) / 2.0), max(1.0, (y1 - y0) / 2.0)
    a = math.radians(g["angle"])
    ux, uy = math.cos(a), -math.sin(a)          # 90° — сверху вниз, как в фотошопе: угол против часовой
    xx = np.arange(w, dtype=np.float32)[None, :] - cx
    yy = np.arange(h, dtype=np.float32)[:, None] - cy
    along = xx * ux + yy * uy                    # вдоль направления
    across = -xx * uy + yy * ux                  # поперёк
    k = 100.0 / g["scale"]
    half = abs(ux) * hw + abs(uy) * hh           # половина длины блока вдоль направления
    st_ = g["style"]
    if st_ == "radial":
        t = np.sqrt(xx ** 2 + yy ** 2) / max(hw, hh) * k
    elif st_ == "reflected":
        t = np.abs(along) / half * k
    elif st_ == "diamond":
        t = (np.abs(along) / half + np.abs(across) / max(1.0, abs(uy) * hw + abs(ux) * hh)) * k
    elif st_ == "angle":
        t = ((np.degrees(np.arctan2(-yy, xx)) - g["angle"]) % 360.0) / 360.0 + 0 * along
    else:
        t = along / (2 * half) * k + 0.5
    t = np.clip(t, 0.0, 1.0)
    if g["reverse"]:
        t = 1.0 - t
    pos = np.array([s[0] / 100.0 for s in g["stops"]], np.float32)
    cols = np.stack([_hex3(s[1]) for s in g["stops"]])
    out = np.empty(t.shape + (3,), np.float32)
    for c in range(3):
        out[..., c] = np.interp(t, pos, cols[:, c])
    o = g["opacity"] / 100.0
    if o < 0.999:
        out = out * o + _hex3(base)[None, None, :] * (1 - o)
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def _grad_rgb(w: int, h: int, box, c1: str, c2: str, angle: float, grow: float = 0) -> np.ndarray:
    """Линейный переход двух цветов через блок текста. angle: 90 — сверху вниз, 0 — слева направо."""
    def rgb(c):
        c = (c or "#000000").lstrip("#")
        return np.array([int(c[0:2], 16), int(c[2:4], 16), int(c[4:6], 16)], np.float32)
    x0, y0, x1, y1 = box
    x0, y0, x1, y1 = x0 - grow, y0 - grow, x1 + grow, y1 + grow
    a = math.radians(angle)
    ux, uy = math.cos(a), math.sin(a)
    cx, cy = (x0 + x1) / 2.0, (y0 + y1) / 2.0
    half = abs(ux) * (x1 - x0) / 2.0 + abs(uy) * (y1 - y0) / 2.0
    xx = np.arange(w, dtype=np.float32)[None, :] - cx
    yy = np.arange(h, dtype=np.float32)[:, None] - cy
    t = np.clip((xx * ux + yy * uy) / max(1.0, 2 * half) + 0.5, 0, 1)[..., None]
    return np.clip(rgb(c1) * (1 - t) + rgb(c2) * t, 0, 255).astype(np.uint8)


def _glow(layer: Image.Image, gl: dict, cap: float) -> Image.Image:
    """Сияние: мягкий ореол цвета вокруг букв (вместе с обводкой)."""
    from PIL import ImageFilter
    size = max(0.5, float(gl.get("size", 25)) / 100.0 * cap)
    a = max(0.0, min(1.0, float(gl.get("alpha", 90)) / 100.0))
    m = int(math.ceil(size * 3)) + 2
    W, H = layer.width + 2 * m, layer.height + 2 * m
    alpha = Image.new("L", (W, H), 0)
    alpha.paste(layer.getchannel("A"), (m, m))
    grow = max(1, int(round(size * 0.35)))
    alpha = alpha.filter(ImageFilter.MaxFilter(grow * 2 + 1)).filter(ImageFilter.GaussianBlur(size * 0.7))
    # ореол плотнее у букв: усиливаем и обрезаем
    alpha = alpha.point(lambda v: min(255, int(v * 1.6 * a)))
    col = _rgba(gl.get("color", "#ffee66"), 1.0)
    out = Image.new("RGBA", (W, H), col[:3] + (0,))
    out.putalpha(alpha)
    out.alpha_composite(layer, (m, m))
    return out


def _wear(layer: Image.Image, fx: dict, cap: float) -> Image.Image:
    """Потёртость краски: часть букв «стёрта» узором. Узор один и тот же для одной фразы (не прыгает при правке)."""
    k = max(0.0, min(1.0, float(fx.get("wear", 0)) / 100.0))
    if k <= 0:
        return layer
    w, h = layer.size
    rng = np.random.default_rng(int(fx.get("seed", 7)))
    kind = fx.get("wear_kind", "spots")
    if kind == "grain":                  # мелкое зерно, как старая печать
        cell = max(1.0, cap / 14.0)
    elif kind == "scratch":              # царапины: вытянутые по горизонтали полосы
        cell = max(2.0, cap / 6.0)
    else:                                # пятна облупившейся краски
        cell = max(2.0, cap / 4.0)
    gw, gh = max(2, int(w / cell) + 2), max(2, int(h / cell) + 2)
    if kind == "scratch":
        gw = max(2, gw // 6)
    noise = Image.fromarray((rng.random((gh, gw)) * 255).astype(np.uint8), "L").resize((w, h), Image.BICUBIC)
    if kind != "grain":                  # второй, мелкий слой — рваные края
        fine = Image.fromarray((rng.random((max(2, h // 3), max(2, w // 3))) * 255).astype(np.uint8), "L").resize((w, h), Image.BILINEAR)
        n = np.asarray(noise, np.float32) * 0.75 + np.asarray(fine, np.float32) * 0.25
    else:
        n = np.asarray(noise, np.float32)
    thr = 255.0 * (k * 0.7)              # чем больше потёртость, тем больше стёртых мест
    keep = np.clip((n - thr) / 18.0 + 0.5, 0.0, 1.0)
    a_ = np.asarray(layer).copy()
    a_[..., 3] = (a_[..., 3].astype(np.float32) * keep).astype(np.uint8)
    return Image.fromarray(a_, "RGBA")


def _runs(flags: list, line: str):
    """Куски строки подряд с одинаковым значением: [(начало, конец, значение)], пробелы по краям не берём."""
    out, i = [], 0
    while i < len(line):
        v = flags[i]
        j = i
        while j < len(line) and flags[j] == v:
            j += 1
        a, b = i, j
        while a < b and line[a].isspace():
            a += 1
        while b > a and line[b - 1].isspace():
            b -= 1
        if v and a < b:
            out.append((a, b, v))
        i = j
    return out


def _word_styles(layer: Image.Image, spots, line_style, widths, font, cap: float, sw: int, bold_w: int,
                 st: dict, gl=None, path: str = "", mask: Image.Image | None = None) -> None:
    """Оформление отдельных слов поверх уже нарисованных строк: свой цвет, подчёркивание, курсив.
    gl — буквы по одной (мастерская); mask — маска букв, с которой делаем то же самое (подчёркивание, курсив)."""
    d = ImageDraw.Draw(layer)
    dm = ImageDraw.Draw(mask) if mask is not None else None
    bases = [sp[1] for sp in spots]
    for li, ((x, base_y, line, anchor), ls_, total) in enumerate(zip(spots, line_style, widths)):
        x0 = x if anchor[0] == "l" else (x - total if anchor[0] == "r" else x - total / 2.0)
        if gl is not None:
            row = gl[li]
            px = lambda k, row=row, x0=x0: x0 + (row[k][0] if k < len(row) else (row[-1][0] + row[-1][4] if row else 0.0))
        else:
            px = lambda k: x0 + font.getlength(line[:k])
        # свой цвет: те же буквы поверх, другим цветом (жирные — с той же толщиной)
        for a, b, c in _runs([sy["c"] for sy in ls_], line):
            for k in range(a, b):
                if line[k].isspace():
                    continue
                wd = bold_w if ls_[k]["b"] else 0
                if gl is not None:
                    gx, f_, gdy, grot, adv = gl[li][k]
                    _glyph(d, x0 + gx, base_y + gdy, line[k], f_, c, wd, grot, cap, path, adv)
                    continue
                d.text((px(k), base_y), line[k], font=font, fill=c, anchor="ls",
                       stroke_width=wd, stroke_fill=c)
        # подчёркнутый: линия под буквами, с обводкой, если она есть
        for a, b, _v in _runs([sy["u"] for sy in ls_], line):
            ux0, ux1 = px(a), px(b)
            uy = base_y + cap * 0.16
            th = max(1.0, cap * 0.075)
            col = ls_[a]["c"] or st.get("fill", "#000000")
            if sw > 0 and st.get("stroke"):
                d.rectangle((ux0 - sw, uy - sw, ux1 + sw, uy + th + sw), fill=st["stroke"])
            d.rectangle((ux0, uy, ux1, uy + th), fill=col)
            if dm is not None:
                dm.rectangle((ux0, uy, ux1, uy + th), fill="#ffffff")
        # зачёркнутый: линия через середину букв, с обводкой, если она есть
        for a, b, _v in _runs([sy.get("s") for sy in ls_], line):
            ux0, ux1 = px(a), px(b)
            th = max(1.0, cap * 0.075)
            seg = line[a:b]
            low = sum(c.islower() for c in seg) > sum(c.isupper() for c in seg)
            uy = base_y - cap * (0.36 if low else 0.5) - th / 2.0   # через середину строчных или заглавных
            col = ls_[a]["c"] or st.get("fill", "#000000")
            if sw > 0 and st.get("stroke"):
                d.rectangle((ux0 - sw, uy - sw, ux1 + sw, uy + th + sw), fill=st["stroke"])
            d.rectangle((ux0, uy, ux1, uy + th), fill=col)
            if dm is not None:
                dm.rectangle((ux0, uy, ux1, uy + th), fill="#ffffff")
        # курсив: кусок строки (вместе с обводкой) наклоняем вправо, как наклонный шрифт
        for a, b, _v in _runs([sy["i"] for sy in ls_], line):
            ix0, ix1 = int(math.floor(px(a))) - sw - 1, int(math.ceil(px(b))) + sw + 1
            top_, bot_ = int(base_y - cap * 1.45) - sw, int(base_y + cap * 0.5) + sw
            # не задеть соседние строки: сверху — хвосты букв строки выше, снизу — верх строки ниже
            if li > 0:
                top_ = max(top_, int(bases[li - 1] + cap * 0.38) + sw)
            if li + 1 < len(bases):
                bot_ = min(bot_, int(bases[li + 1] - cap * 1.12) - sw)
            ix0, top_ = max(0, ix0), max(0, top_)
            ix1, bot_ = min(layer.width, ix1), min(layer.height, bot_)
            if ix1 <= ix0 or bot_ <= top_:
                continue
            k = 0.21                              # наклон ~12°
            base_l = base_y - top_
            extra = int(math.ceil(k * base_l)) + 1
            for im_ in ((layer, mask) if mask is not None else (layer,)):
                piece = im_.crop((ix0, top_, ix1, bot_))
                w_, h_ = piece.width + extra, piece.height
                # x_исх = x_нов - extra + k·(base - y): верх сдвигается вправо, линия строки на месте
                sheared = piece.transform((w_, h_), Image.AFFINE, (1, k, -k * base_l, 0, 1, 0),
                                          resample=Image.BICUBIC)
                im_.paste((0, 0, 0, 0), (ix0, top_, ix1, bot_))
                im_.alpha_composite(sheared.crop((0, 0, min(w_, im_.width - ix0), h_)), (ix0, top_))


@lru_cache(maxsize=64)
def caps_only(path: str) -> bool:
    """В шрифте нет строчных букв: «а» рисуется так же высоко, как «А» (обычное дело для комиксных шрифтов)."""
    f = _font(path, 100)
    try:
        lo = f.getbbox("ах")
        up = f.getbbox("АХ")
        return (lo[3] - lo[1]) >= 0.92 * (up[3] - up[1])
    except Exception:
        return False


def default_fonts() -> tuple[str, str]:
    win = os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")
    cands_d = [os.path.join(win, n) for n in ("comicbd.ttf", "comic.ttf", "arialbd.ttf")]
    cands_s = [os.path.join(win, n) for n in ("impact.ttf", "ariblk.ttf", "arialbd.ttf")]
    linux = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
    d = next((p for p in cands_d if os.path.isfile(p)), linux)
    s = next((p for p in cands_s if os.path.isfile(p)), linux)
    return d, s
