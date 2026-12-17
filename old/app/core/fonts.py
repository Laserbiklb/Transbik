"""Список шрифтов для окна выбора: шрифты Windows, добавленные файлом, избранное и картинки-образцы."""
from __future__ import annotations

import io
import os
import threading
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from . import typeset

EXT = {".ttf", ".otf", ".ttc"}
PANGRAM = ["Съешь же ещё этих мягких французских булок, да выпей чаю!",
           "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ",
           "абвгдеёжзийклмнопрстуфхцчшщъыьэюя",
           "0123456789  . , ! ? … — « » ( ) ~ *"]

_lock = threading.Lock()
_info: dict[str, dict] = {}        # путь -> сведения о шрифте (с отметкой времени файла)
_prev: dict[tuple, bytes] = {}     # (путь, текст, вид) -> PNG


def font_dirs() -> list[Path]:
    out = []
    if os.name == "nt":
        out.append(Path(os.environ.get("WINDIR", r"C:\Windows")) / "Fonts")
        la = os.environ.get("LOCALAPPDATA")
        if la:
            out.append(Path(la) / "Microsoft" / "Windows" / "Fonts")     # шрифты, установленные «только для меня»
    else:
        out += [Path("/usr/share/fonts"), Path.home() / ".fonts"]
    return [d for d in out if d.is_dir()]


def _describe(path: str) -> dict | None:
    try:
        st = os.stat(path)
    except OSError:
        return None
    old = _info.get(path)
    if old and old["mt"] == st.st_mtime:
        return old
    try:
        f = ImageFont.truetype(path, 24)
        fam, style = f.getname()
    except Exception:
        return None
    name = (fam or Path(path).stem).strip()
    if style and style.strip().lower() not in ("regular", "normal", "обычный", "standard", "book", "roman"):
        name += " " + style.strip()
    try:
        cyr = all(typeset.has_glyph(path, c) for c in "Жяы")
    except Exception:
        cyr = False
    d = {"path": path, "name": name, "cyr": cyr, "mt": st.st_mtime}
    _info[path] = d
    return d


def scan(extra: list[str] | None = None) -> list[dict]:
    """Все шрифты: из папок Windows и добавленные файлом (extra). По алфавиту."""
    with _lock:
        paths = []
        for d in font_dirs():
            try:
                walk = d.rglob("*") if os.name != "nt" else d.iterdir()
                paths += [str(p) for p in walk if p.suffix.lower() in EXT and p.is_file()]
            except OSError:
                pass
        for p in extra or []:
            if p and os.path.isfile(p):
                paths.append(p)
        seen, out = set(), []
        for p in paths:
            key = os.path.normcase(os.path.abspath(p))
            if key in seen:
                continue
            seen.add(key)
            d = _describe(p)
            if d:
                out.append({"path": d["path"], "name": d["name"], "cyr": d["cyr"]})
        out.sort(key=lambda d: d["name"].lower())
        return out


def known(path: str, extra: list[str] | None = None) -> bool:
    """Можно ли отдавать образец этого файла (только шрифты из списка)."""
    return bool(path) and (path in _info or path in (extra or [])) and os.path.isfile(path)


def name_of(path: str) -> str:
    d = _describe(path) if path else None
    return d["name"] if d else (Path(path).stem if path else "")


def _fit(draw, text: str, font, width: int) -> list[str]:
    words, lines, cur = text.split(), [], ""
    for w in words:
        t = (cur + " " + w).strip()
        if cur and draw.textlength(t, font=font) > width:
            lines.append(cur)
            cur = w
        else:
            cur = t
    if cur:
        lines.append(cur)
    return lines or [""]


def preview(path: str, text: str, big: bool = False, color: str = "#e6e7ec") -> bytes:
    """Образец текста этим шрифтом (PNG с прозрачным фоном). big — предложение со всеми буквами и алфавит."""
    key = (path, text, big, color)
    with _lock:
        if key in _prev:
            return _prev[key]
    probe = ImageDraw.Draw(Image.new("L", (4, 4)))
    if big:
        W, pad = 720, 8
        f1, f2 = ImageFont.truetype(path, 40), ImageFont.truetype(path, 26)
        rows = [(l, f1) for l in _fit(probe, text or PANGRAM[0], f1, W - 2 * pad)]
        for extra in PANGRAM[1:]:
            rows += [(l, f2) for l in _fit(probe, extra, f2, W - 2 * pad)]
        hs = [int(f.size * 1.35) for _, f in rows]
        img = Image.new("RGBA", (W, sum(hs) + 2 * pad + 8), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        y = pad
        for (line, f), h in zip(rows, hs):
            d.text((pad, y + h * 0.78), line, font=f, fill=color, anchor="ls")
            y += h + (8 if f is f1 and (line, f) == [r for r in rows if r[1] is f1][-1] else 0)
    else:
        f = ImageFont.truetype(path, 34)
        line = " ".join((text or "Пример текста").split())[:60]
        w = int(min(1400, probe.textlength(line, font=f) + 16))
        img = Image.new("RGBA", (max(40, w), 52), (0, 0, 0, 0))
        ImageDraw.Draw(img).text((8, 40), line, font=f, fill=color, anchor="ls")
    buf = io.BytesIO()
    img.save(buf, "PNG", compress_level=3)
    data = buf.getvalue()
    with _lock:
        if len(_prev) > 3000:
            _prev.clear()
        _prev[key] = data
    return data
