"""Перевод фраз моделью по адресу (LM Studio, Ollama, OpenRouter и любой сервис с OpenAI-совместимым API).

Программа сама отправляет английские фразы и получает список «номер. перевод».
Картинки модели не отправляются — только распознанный текст.
"""
from __future__ import annotations

import json
import re
import urllib.error
import urllib.request

DEFAULT_URL = "http://127.0.0.1:1234/v1"      # LM Studio: вкладка Developer → Start server

SYSTEM = """Ты профессиональный переводчик комиксов с английского на русский.
Тебе дают пронумерованные фразы со страниц комикса. Переведи каждую.

Правила:
1. Пиши живым разговорным русским, как в хорошем переводе комиксов, а не дословно. Тон, грубость, сленг и мат передавай как в оригинале, ничего не смягчай и не пропускай.
2. Перевод должен быть примерно той же длины, что и оригинал: он должен поместиться на то же место.
3. Строки с пометкой [ЗВУК] — звуковые эффекты. Дай короткий русский звук (например BOOM → БУМ, AHH → АХХ).
4. Имена и прозвища пиши одинаково во всех фразах. Фразы на одной странице идут подряд — это один разговор, учитывай соседние реплики.
5. Текст распознан автоматически и может содержать ошибки — восстанавливай смысл по контексту.
6. Если под номером мусор распознавания, а не текст, — напиши вместо перевода один дефис: -

Формат ответа — строго список «номер. перевод», по одной строке на каждый номер из запроса, с теми же номерами.
Без пояснений, без оригинала, без заголовков страниц, без пометки [ЗВУК], без кавычек вокруг перевода."""


class TranslateError(Exception):
    pass


def _base(url: str) -> str:
    u = (url or DEFAULT_URL).strip().rstrip("/")
    if not re.match(r"^https?://", u):
        u = "http://" + u
    for tail in ("/chat/completions", "/models"):
        if u.endswith(tail):
            u = u[: -len(tail)]
    if not re.search(r"/v\d+$", u) and not u.endswith("/api"):
        u += "/v1"
    return u


def _call(cfg: dict, path: str, body: dict | None, timeout: float) -> dict:
    url = _base(cfg.get("url", "")) + path
    headers = {"Content-Type": "application/json"}
    if cfg.get("key"):
        headers["Authorization"] = "Bearer " + cfg["key"].strip()
    req = urllib.request.Request(url, json.dumps(body).encode("utf-8") if body is not None else None, headers)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read().decode("utf-8", "replace"))
    except urllib.error.HTTPError as e:
        txt = e.read().decode("utf-8", "replace")[:400]
        try:
            j = json.loads(txt)
            txt = (j.get("error") or {}).get("message") if isinstance(j.get("error"), dict) else (j.get("error") or txt)
        except Exception:
            pass
        if e.code in (401, 403):
            raise TranslateError(f"Сервис не принял ключ (ошибка {e.code}). Проверь ключ в настройках. {txt}")
        raise TranslateError(f"Модель ответила ошибкой {e.code}: {txt}")
    except (urllib.error.URLError, ConnectionError, TimeoutError, OSError) as e:
        local = "127.0.0.1" in url or "localhost" in url
        hint = ("Открой LM Studio, загрузи модель и включи сервер: вкладка Developer → Start server."
                if local else "Проверь адрес и интернет.")
        raise TranslateError(f"Нет связи с моделью по адресу {_base(cfg.get('url', ''))}. {hint} ({getattr(e, 'reason', e)})")
    except ValueError:
        raise TranslateError("По этому адресу отвечает не модель (ответ не разобрать). Проверь адрес в настройках.")


def models(cfg: dict) -> list[str]:
    """Какие модели доступны по адресу (заодно проверка связи)."""
    j = _call(cfg, "/models", None, 15)
    return [str(m.get("id")) for m in (j.get("data") or []) if m.get("id")]


def ask(cfg: dict, user: str, lines: int) -> str:
    body = {"messages": [{"role": "system", "content": SYSTEM}, {"role": "user", "content": user}],
            "temperature": 0.3, "max_tokens": int(min(12000, 2500 + 120 * lines)), "stream": False}   # с запасом: «думающие» модели тратят часть ответа на рассуждения
    if cfg.get("model"):
        body["model"] = cfg["model"]
    # локальная модель на процессоре отвечает долго, а первый запрос ещё и загружает её в память
    j = _call(cfg, "/chat/completions", body, 3600)
    try:
        msg = j["choices"][0]["message"]
        text = msg.get("content") or ""
    except (KeyError, IndexError, TypeError):
        raise TranslateError("Модель вернула пустой ответ.")
    if isinstance(text, list):                   # некоторые сервисы отдают ответ кусками
        text = "".join(str(p.get("text", "")) if isinstance(p, dict) else str(p) for p in text)
    text = re.sub(r"<think>.*?</think>", "", text, flags=re.S | re.I)      # рассуждения «думающих» моделей
    text = re.sub(r"^.*?</think>", "", text, flags=re.S | re.I)
    return text.strip()


def numbered(text: str, want: set[int]) -> dict[int, str]:
    """Строки «номер. перевод» из ответа — только для номеров, которые спрашивали."""
    out: dict[int, str] = {}
    for line in text.splitlines():
        m = re.match(r"^\s*(?:[-*•]\s*)?\**(\d{1,5})\**\s*[.):\-—]\s*(.*)$", line.strip().strip("`"))
        if not m:
            continue
        n, t = int(m.group(1)), m.group(2).strip()
        if n in want and n not in out and t:
            out[n] = t
    return out
