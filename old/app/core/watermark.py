"""Водяной знак на готовых страницах: картинка-логотип или надпись в выбранном углу.
Настройки общие для всех глав (settings.json → "wm"); программа передаёт их сюда через configure()."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

DEFAULT = {"on": False, "kind": "text", "text": "", "image": "", "corner": "br",
           "size": 18, "opacity": 60, "margin": 2, "spacing": 20}
CORNERS = ("tl", "tr", "bl", "br", "bc", "tc")

_cfg: dict = dict(DEFAULT)
_img_cache: dict = {}


def configure(cfg: dict | None) -> None:
    global _cfg
    c = dict(DEFAULT)
    for k, v in (cfg or {}).items():
        if k in DEFAULT:
            c[k] = v
    try:
        c["size"] = max(3, min(60, int(c["size"])))
        c["opacity"] = max(5, min(100, int(c["opacity"])))
        c["margin"] = max(0, min(15, int(c["margin"])))
        c["spacing"] = max(-30, min(200, int(c["spacing"])))
    except (TypeError, ValueError):
        c = dict(DEFAULT)
    if c["corner"] not in CORNERS:
        c["corner"] = "br"
    _cfg = c


def current() -> dict:
    return dict(_cfg)


def active(cfg: dict | None = None) -> bool:
    c = cfg or _cfg
    if not c.get("on"):
        return False
    if c.get("kind") == "image":
        return bool(c.get("image")) and os.path.isfile(c["image"])
    return bool(_clean_text(c.get("text", "")))


def sig(cfg: dict | None = None) -> str | None:
    """Отпечаток знака для «нужно ли перерисовать страницу». None — знака нет."""
    c = cfg or _cfg
    if not active(c):
        return None
    key = {k: c[k] for k in DEFAULT}
    if c.get("kind") == "image":
        try:
            st = os.stat(c["image"])
            key["img"] = (st.st_size, int(st.st_mtime))
        except OSError:
            pass
    return hashlib.md5(json.dumps(key, sort_keys=True, ensure_ascii=False).encode("utf-8")).hexdigest()[:12]


def _logo(path: str) -> Image.Image | None:
    try:
        st = os.stat(path)
    except OSError:
        return None
    k = (path, st.st_size, int(st.st_mtime))
    if k not in _img_cache:
        _img_cache.clear()
        with Image.open(path) as im:
            _img_cache[k] = im.convert("RGBA")
    return _img_cache[k]


def _font_path() -> str:
    from core import typeset
    return typeset.default_fonts()[0]


def _text_mark(text: str, px: int, align: str, spacing: int = 20) -> Image.Image:
    """Белая надпись с тёмной обводкой — читается и на светлом, и на тёмном. Можно в несколько строк."""
    f = ImageFont.truetype(_font_path(), px)
    sw = max(1, px // 10)
    gap = round(px * spacing / 100)          # расстояние между строками в % от высоты букв
    d = ImageDraw.Draw(Image.new("RGBA", (1, 1)))
    l, t, r, b = d.multiline_textbbox((0, 0), text, font=f, spacing=gap, align=align, stroke_width=sw)
    l, t, r, b = int(l), int(t), int(r + 0.999), int(b + 0.999)
    im = Image.new("RGBA", (r - l + 4, b - t + 4), (0, 0, 0, 0))
    ImageDraw.Draw(im).multiline_text((2 - l, 2 - t), text, font=f, fill=(255, 255, 255, 255), spacing=gap,
                                      align=align, stroke_width=sw, stroke_fill=(20, 20, 20, 255))
    return im


def _clean_text(text: str) -> str:
    lines = [ln.strip() for ln in str(text).replace("\r", "").split("\n")]
    while lines and not lines[0]:
        lines.pop(0)
    while lines and not lines[-1]:
        lines.pop()
    return "\n".join(lines[:8])


def layer(W: int, H: int, cfg: dict | None = None) -> dict | None:
    """Слой знака для страницы W×H: {"name", "image" (RGBA numpy), "left", "top"} или None."""
    c = cfg or _cfg
    if not active(c):
        return None
    # размер считаем от ширины страницы, но для длинных лент — не больше, чем от высоты «обычной» страницы
    base = min(W, int(H * 0.75)) if H > W * 2 else W
    width = max(8, int(base * c["size"] / 100))
    corner = c["corner"]
    if c["kind"] == "image":
        logo = _logo(c["image"])
        if logo is None:
            return None
        h = max(1, round(logo.height * width / logo.width))
        im = logo.resize((width, h), Image.LANCZOS)
    else:
        # у надписи «размер» — высота букв: 10 ≈ 2,5 % ширины страницы
        px = max(8, round(base * c["size"] / 400))
        align = "left" if corner in ("tl", "bl") else ("right" if corner in ("tr", "br") else "center")
        im = _text_mark(_clean_text(c["text"]), px, align, c["spacing"])
    if im.width > W or im.height > H:
        k = min(W / im.width, H / im.height) * 0.95
        im = im.resize((max(1, int(im.width * k)), max(1, int(im.height * k))), Image.LANCZOS)
    a = np.asarray(im).copy()
    a[..., 3] = (a[..., 3].astype(np.float32) * c["opacity"] / 100).astype(np.uint8)
    m = int(min(W, H) * c["margin"] / 100)
    left = m if corner in ("tl", "bl") else (W - im.width - m if corner in ("tr", "br") else (W - im.width) // 2)
    top = m if corner in ("tl", "tr", "tc") else H - im.height - m
    return {"name": "Водяной знак", "image": a, "left": int(left), "top": int(top)}


def apply(rgb: np.ndarray, cfg: dict | None = None) -> np.ndarray:
    """Наложить знак на готовую картинку (RGB numpy)."""
    H, W = rgb.shape[:2]
    lay = layer(W, H, cfg)
    if lay is None:
        return rgb
    canvas = Image.fromarray(rgb).convert("RGBA")
    canvas.alpha_composite(Image.fromarray(lay["image"], "RGBA"), (lay["left"], lay["top"]))
    return np.asarray(canvas.convert("RGB"))


def preview_zoom(src: Path | None, cfg: dict) -> bytes | None:
    """Знак крупно: кусок страницы в настоящем размере вокруг знака."""
    import io
    if src is not None and Path(src).is_file():
        with Image.open(src) as im:
            page = np.asarray(im.convert("RGB"))
    else:
        page = np.full((1400, 1000, 3), 200, np.uint8)
    H, W = page.shape[:2]
    lay = layer(W, H, cfg)
    if lay is None:
        return None
    out = apply(page, cfg)
    h, w = lay["image"].shape[:2]
    pad = max(30, int(0.15 * max(w, h)))
    x0, y0 = max(0, lay["left"] - pad), max(0, lay["top"] - pad)
    x1, y1 = min(W, lay["left"] + w + pad), min(H, lay["top"] + h + pad)
    crop = Image.fromarray(out[y0:y1, x0:x1])
    k = min(1.0, 460 / crop.width, 200 / crop.height)
    if k < 1:
        crop = crop.resize((max(1, int(crop.width * k)), max(1, int(crop.height * k))), Image.LANCZOS)
    buf = io.BytesIO()
    crop.save(buf, "JPEG", quality=90)
    return buf.getvalue()


def preview(src: Path | None, cfg: dict) -> bytes:
    """Маленькая картинка для окна настроек: страница главы (или серый лист) со знаком."""
    import io
    if src is not None and Path(src).is_file():
        with Image.open(src) as im:
            im = im.convert("RGB")
            w = 360
            h = max(1, round(im.height * w / im.width))
            if h > 620:                      # длинная лента — только верх
                im = im.crop((0, 0, im.width, round(620 * im.width / w)))
                h = 620
            page = np.asarray(im.resize((w, h), Image.LANCZOS))
    else:
        page = np.full((500, 360, 3), 200, np.uint8)
    out = apply(page, cfg)
    buf = io.BytesIO()
    Image.fromarray(out).save(buf, "JPEG", quality=88)
    return buf.getvalue()
