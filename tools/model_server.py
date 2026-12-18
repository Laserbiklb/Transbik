"""Сервер моделей для проверок вместо Hugging Face: отдаёт файлы папки с ограничением скорости (скачивание идёт
заметное время — видно, как программа работает, пока модель качается). Поддерживает докачку (Range).
Запуск: python3 tools/model_server.py ПОРТ ПАПКА [МБ_в_секунду]
Адрес для программы: TRANSBIK_DEV_MODEL_HOSTS=http://127.0.0.1:ПОРТ (путь — как на Hugging Face:
<хранилище>/resolve/<коммит>/<файл>)."""
import os
import sys
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from functools import partial

port, root = int(sys.argv[1]), sys.argv[2]
rate = float(sys.argv[3]) * 1e6 if len(sys.argv) > 3 else 20e6


class Handler(SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        path = self.translate_path(self.path)
        if not os.path.isfile(path):
            self.send_error(404)
            return
        size = os.path.getsize(path)
        start = 0
        rng = self.headers.get("Range")
        if rng and rng.startswith("bytes="):
            start = int(rng[6:].split("-")[0] or 0)
        self.send_response(206 if start else 200)
        self.send_header("Content-Length", str(size - start))
        if start:
            self.send_header("Content-Range", f"bytes {start}-{size - 1}/{size}")
        self.end_headers()
        with open(path, "rb") as f:
            f.seek(start)
            t0, sent = time.time(), 0
            while True:
                chunk = f.read(256 * 1024)
                if not chunk:
                    break
                try:
                    self.wfile.write(chunk)
                except (BrokenPipeError, ConnectionResetError):
                    return
                sent += len(chunk)
                ahead = sent / rate - (time.time() - t0)
                if ahead > 0:
                    time.sleep(ahead)


ThreadingHTTPServer(("127.0.0.1", port), partial(Handler, directory=root)).serve_forever()
