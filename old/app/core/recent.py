"""Недавние главы для стартового экрана: список в settings.json и маленькие картинки первой страницы."""
from __future__ import annotations

import hashlib
import io
import os
import time
from pathlib import Path

MAX_RECENT = 8
EXTS = (".png", ".jpg", ".jpeg", ".webp", ".bmp")
MONTHS = ("янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек")


def _key(path: str) -> str:
    return hashlib.md5(os.path.normcase(os.path.abspath(path)).encode("utf-8")).hexdigest()[:16]


def _same(a: str, b: str) -> bool:
    return os.path.normcase(os.path.abspath(a)) == os.path.normcase(os.path.abspath(b))


def remember(settings: dict, path: str, info: dict | None = None, touch: bool = True) -> None:
    """Поднимает главу наверх списка (touch) или только обновляет её сведения."""
    items = [r for r in settings.get("recent", []) if isinstance(r, dict) and r.get("path")]
    old = next((r for r in items if _same(r["path"], path)), None)
    if old is None and not touch:
        return
    rec = dict(old or {})
    rec["path"] = path
    rec["name"] = os.path.basename(path.rstrip("\\/")) or path
    if touch or "t" not in rec:
        rec["t"] = time.time()
    if info:
        rec.update(info)
    rest = [r for r in items if r is not old]
    settings["recent"] = ([rec] + rest if touch else items[:items.index(old)] + [rec] + items[items.index(old) + 1:])[:MAX_RECENT]


def forget(settings: dict, path: str) -> None:
    settings["recent"] = [r for r in settings.get("recent", []) if not _same(r.get("path", ""), path)]


def when_text(t: float, now: float | None = None) -> str:
    """«сегодня, 14:32», «вчера, 09:10», «3 дек» (или «3 дек 2025» для прошлых лет)."""
    lt, ln = time.localtime(t), time.localtime(now or time.time())
    hm = time.strftime("%H:%M", lt)
    day = time.mktime((lt.tm_year, lt.tm_mon, lt.tm_mday, 0, 0, 0, 0, 0, -1))
    today = time.mktime((ln.tm_year, ln.tm_mon, ln.tm_mday, 0, 0, 0, 0, 0, -1))
    d = round((today - day) / 86400)
    if d == 0:
        return "сегодня, " + hm
    if d == 1:
        return "вчера, " + hm
    s = f"{lt.tm_mday} {MONTHS[lt.tm_mon - 1]}"
    return s if lt.tm_year == ln.tm_year else f"{s} {lt.tm_year}"


# Есть ли папка недавней главы, проверяем в фоне и не чаще раза в 20 секунд: окно спрашивает список
# каждую секунду, а папка на отключённой флешке, спящем диске или в сети может отвечать по нескольку секунд.
_EXISTS: dict = {}          # путь → (есть ли, когда проверяли)
_CHECKING: set = set()


def _check(path: str) -> None:
    try:
        ok = os.path.isdir(path)
    except OSError:
        ok = False
    _EXISTS[path] = (ok, time.time())
    _CHECKING.discard(path)


def exists_soon(path: str) -> bool:
    got = _EXISTS.get(path)
    if (got is None or time.time() - got[1] > 20) and path not in _CHECKING:
        import threading
        _CHECKING.add(path)
        threading.Thread(target=_check, args=(path,), daemon=True).start()
    return got[0] if got else True       # пока не проверили — считаем, что папка есть


def listing(settings: dict) -> list[dict]:
    out = []
    for r in settings.get("recent", []):
        if not isinstance(r, dict) or not r.get("path"):
            continue
        out.append({**r, "key": _key(r["path"]), "when": when_text(r.get("t") or 0),
                    "exists": exists_soon(r["path"])})
    return out


def _first_image(folder: str) -> str | None:
    try:
        from core.project import natural_key
        fs = sorted((f for f in os.listdir(folder) if f.lower().endswith(EXTS)), key=natural_key)
    except Exception:
        return None
    return os.path.join(folder, fs[0]) if fs else None


def thumb(cache_dir: Path, settings: dict, key: str) -> bytes | None:
    """Картинка первой страницы главы, ужатая до 360 пикселей по ширине. Хранится в кэше,
    пока первая страница не поменялась."""
    rec = next((r for r in settings.get("recent", []) if _key(r.get("path", "")) == key), None)
    if rec is None:
        return None
    src = _first_image(rec["path"])
    if not src:
        return None
    try:
        st = os.stat(src)
    except OSError:
        return None
    sig = hashlib.md5(f"{src}|{st.st_size}|{int(st.st_mtime)}".encode("utf-8")).hexdigest()[:10]
    f = Path(cache_dir) / f"{key}_{sig}.jpg"
    if f.is_file():
        return f.read_bytes()
    try:
        from PIL import Image
        with Image.open(src) as im:
            im = im.convert("RGB")
            w = 360
            h = max(1, min(720, round(im.height * w / max(1, im.width))))
            # длинные страницы (вебтун) — берём только верх
            crop = im.crop((0, 0, im.width, min(im.height, round(h * im.width / w))))
            crop = crop.resize((w, h), Image.LANCZOS)
            buf = io.BytesIO()
            crop.save(buf, "JPEG", quality=82)
        Path(cache_dir).mkdir(parents=True, exist_ok=True)
        for old in Path(cache_dir).glob(key + "_*.jpg"):
            try:
                old.unlink()
            except OSError:
                pass
        f.write_bytes(buf.getvalue())
        return buf.getvalue()
    except Exception:
        return None
