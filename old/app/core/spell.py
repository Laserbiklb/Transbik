"""Проверка ошибок в переводе: орфография, грамматика, запятые.

С интернетом — LanguageTool (бесплатный сервис). Без интернета — словарь на компьютере (pyspellchecker):
только ошибки в словах. Каждый текст проверяется один раз — результат запоминается по самому тексту,
в том числе между запусками (файл libs/spell_cache.json).
"""
from __future__ import annotations

import json
import re
import sys
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path

LT_URL = "https://api.languagetool.org/v2/check"
KINDS = {"misspelling": "Орфография", "typographical": "Пунктуация", "grammar": "Грамматика",
         "style": "Стиль", "duplication": "Повтор", "whitespace": "Пробелы", "inconsistency": "Согласованность",
         "uncategorized": "Другое"}
_WORD = re.compile(r"[A-Za-zА-Яа-яЁё]+(?:['’-][A-Za-zА-Яа-яЁё]+)*")
# пометки оформления в тексте перевода — их проверять не нужно
_MARK = re.compile(r"\*\*|//|__|\{s\}|\{/s\}|\{#[0-9a-fA-F]{6}\}|\{/\}|\{=[^{}]{1,40}\}|\{/=\}")
RETRY_ONLINE = 300          # без интернета — раз в 5 минут пробуем снова

_lock = threading.Lock()
_cache: dict[str, dict] = {}          # текст → {"online": bool, "errors": [...]}
_ignore: set[str] = set()
_cache_file: Path | None = None
_offline_at = 0.0
_checker = None


def init(root: Path) -> None:
    global _cache_file
    _cache_file = Path(root) / "data" / "spell_cache.json"
    try:
        data = json.loads(_cache_file.read_text(encoding="utf-8"))
        _cache.update(data.get("texts", {}))
        _ignore.update(data.get("ignore", []))
    except Exception:
        pass


def _save() -> None:
    if not _cache_file:
        return
    try:
        _cache_file.parent.mkdir(parents=True, exist_ok=True)
        items = list(_cache.items())[-5000:]          # не копим бесконечно
        _cache_file.write_text(json.dumps({"texts": dict(items), "ignore": sorted(_ignore)}, ensure_ascii=False),
                               encoding="utf-8")
    except OSError:
        pass


def _clean(text: str) -> tuple[str, list[int]]:
    """Текст без пометок оформления и карта: позиция в чистом тексте → позиция в исходном."""
    out, pos, i = [], [], 0
    for m in _MARK.finditer(text):
        for k in range(i, m.start()):
            out.append(text[k])
            pos.append(k)
        i = m.end()
    for k in range(i, len(text)):
        out.append(text[k])
        pos.append(k)
    pos.append(len(text))
    return "".join(out), pos


def _online(text: str) -> list[dict]:
    data = urllib.parse.urlencode({"text": text, "language": "ru-RU", "level": "default"}).encode("utf-8")
    req = urllib.request.Request(LT_URL, data=data, headers={"User-Agent": "Transbik", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=15) as r:
        res = json.loads(r.read().decode("utf-8"))
    out = []
    for m in res.get("matches", []):
        rule = m.get("rule") or {}
        kind = rule.get("issueType") or "uncategorized"
        cat = (rule.get("category") or {}).get("id", "")
        if cat in ("CASING",) and text.isupper():
            continue                          # в комиксах всё заглавными — это не ошибка
        what = KINDS.get(kind, "Другое")
        if cat in ("PUNCTUATION", "TYPOGRAPHY"):
            what = "Пунктуация"
        elif cat == "GRAMMAR":
            what = "Грамматика"
        out.append({"o": int(m["offset"]), "l": int(m["length"]),
                    "kind": "spell" if kind == "misspelling" else "grammar",
                    "what": what, "msg": m.get("message", ""),
                    "fix": [r_["value"] for r_ in (m.get("replacements") or [])[:6]]})
    return out


def _offline(text: str) -> list[dict]:
    global _checker
    if _checker is None:
        try:
            from spellchecker import SpellChecker
        except ImportError:
            libs = (_cache_file.parent / "py") if _cache_file else None
            if libs and libs.is_dir() and str(libs) not in sys.path:
                sys.path.insert(0, str(libs))
            try:
                from spellchecker import SpellChecker
            except ImportError:
                _checker = False
                return []
        _checker = SpellChecker(language="ru", distance=1)
    if not _checker:
        return []
    out = []
    for m in _WORD.finditer(text):
        w = m.group()
        if not re.search(r"[А-Яа-яЁё]", w) or len(w) < 3:
            continue
        low = w.lower().replace("ё", "е")
        if low in _checker or w.lower() in _checker:
            continue
        cands = sorted(_checker.candidates(low) or [])[:5]
        out.append({"o": m.start(), "l": len(w), "kind": "spell", "what": "Орфография",
                    "msg": "Возможно, ошибка в слове", "fix": cands})
    return out


def _online_many(cleans: list[str]) -> list[list[dict]]:
    """Несколько текстов одним запросом (бесплатный LanguageTool: до 20 запросов в минуту, до 20 КБ за раз).
    Тексты склеиваются через пустую строку, ошибки раскладываются обратно по своим текстам."""
    out: list[list[dict]] = [[] for _ in cleans]
    i = 0
    while i < len(cleans):
        group, size = [], 0
        while i < len(cleans) and (not group or size + len(cleans[i]) + 2 < 15000):
            group.append(i)
            size += len(cleans[i]) + 2
            i += 1
        joined, starts = "", []
        for k in group:
            starts.append(len(joined))
            c = cleans[k]
            # всё заглавными (как часто пишут в комиксах) сервис почти не проверяет — даём ему строчными
            joined += (c.lower() if c.isupper() else c) + "\n\n"
        errs = _online(joined)
        for e in errs:
            for j, k in enumerate(group):
                a_, b_ = starts[j], starts[j] + len(cleans[k])
                if a_ <= e["o"] < b_:
                    e = dict(e, o=e["o"] - a_, l=min(e["l"], b_ - e["o"]))
                    skip = False
                    if cleans[k].isupper():
                        e["fix"] = [f.upper() for f in e["fix"]]
                        seg = cleans[k][e["o"]:e["o"] + e["l"]]
                        skip = bool(e["fix"]) and all(f == seg for f in e["fix"])   # «с большой буквы» — не ошибка
                    if not skip:
                        out[k].append(e)
                    break
    return out


_LET = re.compile(r"[A-Za-zА-Яа-яЁё]")


def _token(text: str, o: int, l: int) -> str:
    """Всё слово вокруг ошибки, вместе с дефисами («ОГО-О-О», а не только «ОГО»)."""
    a, b = o, o + max(1, l)
    while a > 0 and (_LET.match(text[a - 1]) or (text[a - 1] == "-" and a > 1 and _LET.match(text[a - 2]))):
        a -= 1
    while b < len(text) and (_LET.match(text[b]) or (text[b] == "-" and b + 1 < len(text) and _LET.match(text[b + 1]))):
        b += 1
    return text[a:b]


def stretched(word: str) -> bool:
    """Растянутое или заикающееся слово, как пишут в комиксах: «ОГО-О-О», «УРА-А-А», «СИ-И-ИНЕЕ»,
    «П-привет», «НЕЕЕТ». Это не ошибка."""
    w = word.lower()
    if re.search(r"([а-яёa-z])\1\1", w):                      # одна буква три раза подряд
        return True
    parts = [p for p in w.split("-") if p]
    if len(parts) < 2:
        return False
    for i, p in enumerate(parts):
        if len(p) == 1:                                        # кусок из одной буквы: «О-О-О», «П-привет»
            return True
        if i and len(set(p)) == 1 and p[0] == parts[i - 1][-1]:  # «ОГО-ОО»: тянется последняя буква
            return True
    return False


def check(texts: list[str], online_ok: bool = True) -> dict[str, list[dict]]:
    """Ошибки в каждом тексте: {текст: [{o, l, kind, what, msg, fix}]} — позиции в исходном тексте (с пометками)."""
    global _offline_at
    texts = [t for t in dict.fromkeys(texts) if t and t != "-"]
    use_online = online_ok and time.time() - _offline_at > RETRY_ONLINE
    todo = []
    for t in texts:
        with _lock:
            hit = _cache.get(t)
        if not hit or (use_online and not hit["online"]):
            todo.append(t)
    if todo:
        cleaned = [_clean(t) for t in todo]
        results, online = None, False
        if use_online:
            try:
                results = _online_many([c for c, _ in cleaned])
                online = True
            except Exception:
                _offline_at = time.time()
        if results is None:
            results = [_offline(c) for c, _ in cleaned]
        for t, (clean, pos), errs in zip(todo, cleaned, results):
            for e in errs:                     # позиции — обратно в текст с пометками
                a_, b_ = e["o"], e["o"] + e["l"]
                e["o"] = pos[min(a_, len(pos) - 1)]
                e["l"] = (pos[min(b_ - 1, len(pos) - 1)] + 1 - e["o"]) if b_ > a_ else 0
            with _lock:
                _cache[t] = {"online": online, "errors": errs}
        _save()
    res = {}
    for t in texts:
        errs = _cache.get(t, {}).get("errors", [])
        res[t] = [e for e in errs if t[e["o"]:e["o"] + e["l"]].lower() not in _ignore
                  and not stretched(_token(t, e["o"], e["l"]))]
    return res


def ignore(word: str) -> None:
    w = word.strip().lower()
    if w:
        _ignore.add(w)
        _save()


def words() -> list[str]:
    """Свой словарь: слова, которые проверка не считает ошибками."""
    return sorted(_ignore)


def unignore(word: str) -> None:
    _ignore.discard(word.strip().lower())
    _save()
