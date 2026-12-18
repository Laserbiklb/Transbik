"""Поддельный ComfyUI для проверок без видеокарты: отвечает как ComfyUI (/system_stats, /prompt, /history, /interrupt),
вместо Qwen сильно размывает картинку (вклейка программы берёт из итога только места букв — для проверки хода хватает),
итог кладёт туда, куда велит узел «Сохранить в папку». Полоску шагов («13/25 [00:06<00:05, 0.5s/it]») пишет в журнал,
как настоящий ComfyUI.
В журнал пишет и что пришло: «ЗАДАНИЕ шагов N размер R», «ПРЕРВАТЬ», «ВЫГРУЗИТЬ» — по ним проверки видят прогрев и
прерывание.
Запуск: python3 tools/fake_comfy.py ПОРТ ЖУРНАЛ [секунд_на_задание] [ok|reject|fail|warmslow]
(warmslow — задание прогрева, 2 шага, идёт 120 с: проверка, что «Старт» его прерывает)"""
import json
import os
import sys
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from PIL import Image, ImageFilter

port, log_path = int(sys.argv[1]), sys.argv[2]
seconds = float(sys.argv[3]) if len(sys.argv) > 3 else 3.0
mode = sys.argv[4] if len(sys.argv) > 4 else "ok"
jobs, lock, stop = {}, threading.Lock(), threading.Event()
queue_lock = threading.Lock()          # задания — по одному, как у ComfyUI


def log(line):
    with open(log_path, "a", encoding="utf-8") as f:
        f.write(line + "\n")


def work(pid, prompt):
    with queue_lock:
        stop.clear()
        load = save = None
        steps = 25
        for n in prompt.values():
            if n.get("class_type") == "LoadImageFromFolderByIndex":
                load = n["inputs"]
            elif n.get("class_type") == "SaveImageToFolder":
                save = n["inputs"]
            elif n.get("class_type") == "KSampler":
                steps = int(n["inputs"].get("steps", 25))
        sec = 120.0 if mode == "warmslow" and steps == 2 else seconds
        for k in range(steps + 1):
            if stop.is_set():
                with lock:
                    jobs[pid] = {"status": {"status_str": "error", "completed": False,
                                            "messages": [["execution_interrupted", {}]]}}
                return
            el, left = sec * k / steps, sec * (steps - k) / steps
            log(f"{int(100 * k / steps):3d}%| | {k}/{steps} [00:{int(el) % 60:02d}<00:{int(left) % 60:02d}, {sec / steps:.2f}s/it]")
            for _ in range(10):
                if stop.is_set():
                    break
                time.sleep(sec / steps / 10)
        if mode == "fail":
            with lock:
                jobs[pid] = {"status": {"status_str": "error", "completed": False, "messages": [
                    ["execution_error", {"node_type": "KSampler", "exception_message": "Allocation on device"}]]}}
            return
        folder = load["folder"]
        name = sorted(f for f in os.listdir(folder) if f.lower().endswith((".png", ".jpg", ".jpeg", ".webp")))[0]
        img = Image.open(os.path.join(folder, name)).convert("RGB")
        out_dir = os.path.join(save["folder"], save["subfolder"])
        os.makedirs(out_dir, exist_ok=True)
        img.filter(ImageFilter.GaussianBlur(18)).save(os.path.join(out_dir, os.path.splitext(name)[0] + ".png"))
        with lock:
            jobs[pid] = {"status": {"status_str": "success", "completed": True}, "outputs": {"50": {}}}


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/system_stats":
            return self.send(200, {"system": {"comfyui_version": "fake"}})
        if self.path.startswith("/history/"):
            pid = self.path.split("/")[-1]
            with lock:
                j = jobs.get(pid)
            return self.send(200, {pid: j} if j else {})
        self.send(404, {})

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)) or 0)
        if self.path == "/interrupt":
            log("ПРЕРВАТЬ")
            stop.set()
            return self.send(200, {})
        if self.path == "/free":
            log("ВЫГРУЗИТЬ")
            return self.send(200, {})
        if self.path == "/prompt":
            prompt = json.loads(body)["prompt"]
            for n in prompt.values():
                if n.get("class_type") == "KSampler":
                    res = [m["inputs"].get("resolution") for m in prompt.values() if m.get("class_type") == "TextEncodeQwenImage21"]
                    log(f"ЗАДАНИЕ шагов {n['inputs'].get('steps')} размер {res[0] if res else '?'}")
            if mode == "reject":
                return self.send(400, {"error": {"message": "Prompt outputs failed validation"},
                                       "node_errors": {"451": {"class_type": "UNETLoader", "errors": [
                                           {"message": "Value not in list", "details": "unet_name"}]}}})
            pid = str(uuid.uuid4())
            threading.Thread(target=work, args=(pid, prompt), daemon=True).start()
            return self.send(200, {"prompt_id": pid, "number": 0})
        self.send(404, {})


ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
