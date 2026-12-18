"""Эталон связи с ComfyUI для автотеста comfyLikeOld: граф «Чистка папки Qwen» (comfy.build_prompt) — обычная модель
и «Лёгкая» (GGUF), подстановка папки и зерна в свой workflow (patch_exported), разбор ошибок ComfyUI (_format_error)
и шаг Qwen из журнала (_read_step). Запуск: PYTHONPATH=old/app python3 tools/old_comfy_gen.py.
Выход: tests/golden/comfy.json"""
import json, tempfile
from pathlib import Path
from core import comfy

root = Path(__file__).resolve().parent.parent
out = {}
s = dict(comfy.DEFAULTS)
out["defaults"] = s
out["prompt"] = comfy.build_prompt("C:/work/job1", "clean", s, 123456789012)
g = dict(s, unet="qwen_image_2.1_Q4_K_M.gguf", steps=14, resolution=1280)
out["prompt_gguf"] = comfy.build_prompt("D:/x", "clean", g, 7)
exported = {"1": {"class_type": "LoadImageFromFolderByIndex", "inputs": {"folder": "old", "index": 3}},
            "2": {"class_type": "KSampler", "inputs": {"seed": 1, "steps": 20}},
            "3": {"class_type": "KSampler", "inputs": {"seed": ["9", 0]}},
            "4": {"class_type": "TextEncodeQwenImage21", "inputs": {"resolution": 1024}},
            "5": {"class_type": "SaveImageToFolder", "inputs": {"folder": "a", "subfolder": "b"}},
            "6": "мусор"}
out["exported"] = exported
out["patched"] = comfy.patch_exported(exported, "E:/w", "clean", 42, resolution=1536)
out["patched_nores"] = comfy.patch_exported(exported, "E:/w", "clean", 42)
try:
    comfy.patch_exported({"1": {"class_type": "KSampler", "inputs": {}}}, "a", "b", 1)
except comfy.ComfyError as e:
    out["patch_error"] = str(e)
errs = ['не json вовсе',
        json.dumps({"error": {"type": "prompt_outputs_failed_validation", "message": "Prompt outputs failed validation"},
                    "node_errors": {"451": {"class_type": "UNETLoader", "errors": [{"message": "Value not in list", "details": "unet_name: 'x' not in []"}]}}}),
        json.dumps({"error": "простая строка"}),
        json.dumps({"node_errors": {}}),
        json.dumps({"error": {"message": ""}, "node_errors": {"5": {"class_type": "A", "errors": [{"message": "m1"}, {"message": "m2", "details": "d2"}]}}})]
out["errors"] = [[e, comfy._format_error(e)] for e in errs]
logs = ["", "  0%|          | 0/25 [00:00<?, ?it/s]",
        "loading\n 52%|#####2    | 13/25 [06:20<08:25, 26.46s/it]\n",
        " 4/14 [00:10<00:25,  2.5s/it]\n 5/14 [00:12<00:22,  2.4s/it]",
        " 13/25 [1:06:20<1:08:25, 26.46s/it]",
        " 3/25 [00:20<?, ?it/s]",
        " 30/25 [00:20<00:01, 1s/it]"]
res = []
for t in logs:
    f = Path(tempfile.mkdtemp()) / "log.txt"
    f.write_text(t, encoding="utf-8")
    comfy._LOG = f
    comfy.STEP.clear()
    comfy._read_step(0)
    res.append([t, {k: v for k, v in comfy.STEP.items() if k != "t"}])
out["steps"] = res
json.dump(out, open(root / "tests/golden/comfy.json", "w", encoding="utf-8"), ensure_ascii=False, indent=1)
print("готово")
