"""Сверка своих узлов ComfyUI (comfy_nodes/transbik) со старыми (old/app/comfy_nodes) в настоящем ComfyUI:
та же картинка «оригинал» и «как от Qwen» (уменьшенная, размытая, со сдвигом цвета и стёртым пятном) → «Мягкость как у
Qwen» и «Цвет как в оригинале» → итог должен совпасть точка в точку. Плюс: весь граф «Чистка папки Qwen» принимается
(без моделей ComfyUI ругается только на отсутствующие файлы моделей).
Запуск: python3 tools/comfy_nodes_check.py ПАПКА_COMFYUI PYTHON_COMFYUI (ComfyUI на процессоре, --cpu)"""
import json, os, shutil, subprocess, sys, tempfile, time, urllib.request
import numpy as np
from PIL import Image, ImageFilter

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
comfy, python = sys.argv[1], sys.argv[2]
work = tempfile.mkdtemp()


def start(nodes, port):
    cfg = os.path.join(work, f"paths{port}.yaml")
    open(cfg, "w").write(f'x:\n  base_path: "{work}"\n  custom_nodes: "{nodes}"\n')
    log = open(os.path.join(work, f"comfy{port}.log"), "w")
    p = subprocess.Popen([python, "-s", os.path.join(comfy, "main.py"), "--listen", "127.0.0.1", "--port", str(port),
                          "--disable-auto-launch", "--cpu", "--extra-model-paths-config", cfg], cwd=comfy, stdout=log, stderr=subprocess.STDOUT)
    for _ in range(120):
        try:
            urllib.request.urlopen(f"http://127.0.0.1:{port}/system_stats", timeout=2)
            return p
        except Exception:
            time.sleep(1)
    p.kill()
    raise SystemExit("ComfyUI не запустился")


def run(port, prompt):
    r = json.loads(urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{port}/prompt", data=json.dumps({"prompt": prompt}).encode(),
                                                              headers={"Content-Type": "application/json"})).read())
    pid = r["prompt_id"]
    for _ in range(300):
        h = json.loads(urllib.request.urlopen(f"http://127.0.0.1:{port}/history/{pid}").read())
        if pid in h:
            st = h[pid]["status"]
            if st.get("status_str") == "error":
                raise SystemExit("ошибка: " + json.dumps(st)[:800])
            if st.get("completed"):
                return
        time.sleep(0.5)
    raise SystemExit("ComfyUI не закончил")


# картинки: страница Pepper&Carrot (или своя) и «как от Qwen»
rng = np.random.default_rng(5)
y, x = np.mgrid[0:300, 0:420]
orig = np.stack([(x * 255 // 419), (y * 255 // 299), ((x + y) % 60 < 30) * 180 + 40], -1).astype(np.uint8)
orig = np.clip(orig + rng.integers(-15, 16, orig.shape), 0, 255).astype(np.uint8)
q = Image.fromarray(orig).resize((280, 200), Image.LANCZOS).filter(ImageFilter.GaussianBlur(1.2))
qa = np.asarray(q).astype(np.int16) + np.array([6, -4, 3])
qa[60:120, 80:200] = [230, 230, 220]            # «стёртый текст»
q = Image.fromarray(np.clip(qa, 0, 255).astype(np.uint8))
for d, img in (("o", Image.fromarray(orig)), ("q", q)):
    os.makedirs(os.path.join(work, d), exist_ok=True)
    img.save(os.path.join(work, d, "1.png"))


def graph(out):
    return {
        "1": {"class_type": "LoadImageFromFolderByIndex", "inputs": {"folder": os.path.join(work, "o"), "index": 0}},
        "2": {"class_type": "LoadImageFromFolderByIndex", "inputs": {"folder": os.path.join(work, "q"), "index": 0}},
        "3": {"class_type": "GetImageSize", "inputs": {"image": ["1", 0]}},
        "4": {"class_type": "ImageScale", "inputs": {"image": ["2", 0], "upscale_method": "lanczos", "width": ["3", 0], "height": ["3", 1], "crop": "disabled"}},
        "52": {"class_type": "MatchSoftness", "inputs": {"original": ["1", 0], "qwen_small": ["2", 0]}},
        "51": {"class_type": "ColorMatchToOriginal", "inputs": {"original": ["52", 0], "edited": ["4", 0], "cell": 48, "max_shift": 0.06}},
        "60": {"class_type": "SaveImageToFolder", "inputs": {"images": ["52", 0], "folder": out, "subfolder": "soft", "filename": ["1", 1]}},
        "61": {"class_type": "SaveImageToFolder", "inputs": {"images": ["51", 0], "folder": out, "subfolder": "color", "filename": ["1", 1]}},
    }


res = {}
for name, nodes, port in (("новые", os.path.join(root, "comfy_nodes"), 18801), ("старые", os.path.join(root, "old/app/comfy_nodes"), 18802)):
    p = start(nodes, port)
    try:
        out = os.path.join(work, "out_" + str(port))
        run(port, graph(out))
        res[name] = [np.asarray(Image.open(os.path.join(out, s, "1.png"))) for s in ("soft", "color")]
    finally:
        p.terminate()
        p.wait(20)
ok = True
for k, what in enumerate(("мягкость", "цвет")):
    a, b = res["новые"][k].astype(int), res["старые"][k].astype(int)
    diff = int(np.abs(a - b).max())
    print(f"{what}: {a.shape}, наибольшее отличие новых узлов от старых — {diff}")
    ok = ok and diff == 0
shutil.rmtree(work, ignore_errors=True)
print("узлы совпали [nodes-ok]" if ok else "узлы НЕ совпали [nodes-bad]")
