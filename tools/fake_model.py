"""Пробная «модель» для проверок перевода моделью: отвечает как LM Studio (OpenAI-совместимый доступ).
Запуск: python3 tools/fake_model.py ПОРТ. Модель в запросе задаёт поведение:
  qwen3-14b (или пусто) — переводит сразу;  slow — части без страницы 1 отвечают через 60 с (снимок «переводится…»);
  skip — в ответе на часть пропускает второй номер (программа должна спросить его ещё раз);
  badkey — ошибка 401;  junk — ответ не списком;  loop — «думающая» модель ходит по кругу в рассуждениях
  (повторяет абзацы раз в 0,1 с, пока программа не оборвёт).
Ответ — по частям (stream, как LM Studio), если программа его просит; иначе целиком.
Ещё — как LM Studio 0.4: /api/v1/models (qwen3-14b загружена), /api/v1/models/unload; выгрузку пишет в журнал
(второй аргумент, если задан)."""
import json, re, sys, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

RU = {"WAIT UP!": "ПОДОЖДИ!", "WE'RE GOING TO BE LATE AGAIN.": "МЫ ОПЯТЬ ОПОЗДАЕМ.", "SPLASH": "ПЛЮХ", "LOOK AT THE SKY.": "ПОСМОТРИ НА НЕБО.",
      "SO WHAT?": "И ЧТО?", "IT'S GOING TO POUR.": "СЕЙЧАС ХЛЫНЕТ.", "CLOSED": "-", "HEY! WHERE ARE YOU GOING?!": "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!",
      "IT'S ABOUT TO RAIN...": "ДОЖДЬ ВОТ-ВОТ НАЧНЁТСЯ...", "BOOM!": "БУМ!", "I KNOW. I'LL BE QUICK.": "ЗНАЮ. Я БЫСТРО."}

LOG = sys.argv[2] if len(sys.argv) > 2 else ""
UNLOADED = []

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, code, obj):
        b = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b))); self.end_headers()
        self.wfile.write(b)
    def do_GET(self):
        if self.path.endswith("/api/v1/models"):
            return self.send(200, {"models": [
                {"type": "llm", "key": "qwen3-14b", "loaded_instances": [] if UNLOADED else [{"id": "qwen3-14b", "config": {}}]},
                {"type": "llm", "key": "gemma-3-12b", "loaded_instances": []},
                {"type": "embedding", "key": "nomic-embed", "loaded_instances": [{"id": "nomic-embed", "config": {}}]}]})
        if self.path.endswith("/v1/models"):
            return self.send(200, {"object": "list", "data": [{"id": "qwen3-14b"}, {"id": "gemma-3-12b"}]})
        if self.path.endswith("/api/v0/models"):
            return self.send(200, {"data": [{"id": "qwen3-14b", "type": "llm", "state": "loaded"}, {"id": "gemma-3-12b", "type": "llm", "state": "not-loaded"}]})
        self.send(404, {"error": "нет"})
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        if self.path.endswith("/api/v1/models/unload"):
            UNLOADED.append(body.get("instance_id"))
            if LOG:
                with open(LOG, "a", encoding="utf-8") as f:
                    f.write(f"ВЫГРУЖЕНА {body.get('instance_id')}\n")
            return self.send(200, {"instance_id": body.get("instance_id")})
        model = body.get("model", "")
        if model == "badkey":
            return self.send(401, {"error": {"message": "Invalid API key"}})
        user = body["messages"][1]["content"]
        if model == "slow" and "=== Страница 1 ===" not in user:
            time.sleep(60)   # первая часть — сразу, остальные — долго
        if model == "junk":
            return self.reply(body, "Извини, я не могу это перевести.")
        if model == "loop":
            self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
            para = "Фраза 1: надо подобрать слово покороче, чтобы влезло в пузырь. Фраза 2: тон должен быть сердитым. "
            try:
                for _ in range(2000):   # ~3 мин, если не оборвут
                    self.wfile.write(b"data: " + json.dumps({"choices": [{"delta": {"reasoning_content": para}}]}, ensure_ascii=False).encode() + b"\n\n")
                    self.wfile.flush()
                    time.sleep(0.1)
            except (BrokenPipeError, ConnectionResetError):
                pass        # программа оборвала — так и надо
            return
        lines = []
        for l in user.splitlines():
            m = re.match(r"^(\d+)\. (?:\[ЗВУК\] )?(.*)$", l)
            if m:
                lines.append(f"{m.group(1)}. {RU.get(m.group(2), m.group(2).lower().capitalize() + ' (ru)')}")
        if model == "skip" and len(lines) > 1:
            lines.pop(1)   # пропустить второй номер (повторный вопрос — только о нём, одной строкой)
        text = "<think>Перевожу аккуратно.</think>\n" + "\n".join(lines)
        self.reply(body, text)
    def reply(self, body, text):
        if not body.get("stream"):
            return self.send(200, {"choices": [{"message": {"role": "assistant", "content": text}}]})
        # по частям, как LM Studio: рассуждения отдельно, ответ кусками
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        chunks = [{"reasoning_content": "Смотрю на фразы."}] + [{"content": text[i:i + 40]} for i in range(0, len(text), 40)]
        for d in chunks:
            self.wfile.write(b"data: " + json.dumps({"choices": [{"delta": d}]}, ensure_ascii=False).encode() + b"\n\n")
        self.wfile.write(b"data: [DONE]\n\n")

ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1]) if len(sys.argv) > 1 else 18734), H).serve_forever()
