"""Отдельный процесс для нейросетей на видеокарте NVIDIA (CUDA).

Transbik сам считает через onnxruntime-directml, а CUDA-версия onnxruntime лежит отдельно (libs/ort_cuda)
и не может работать в том же процессе. Этот помощник запускается с ней и считает по просьбе программы.

Протокол (stdin/stdout): 4 байта длины + pickle. Запросы:
  {"op": "load", "path": …}                    → {"ok": True, "key": …, "provider": …, "inputs": [...], "outputs": [...]}
  {"op": "run", "key": …, "names": …, "feed": …} → {"ok": True, "out": [...]}
Ошибка — {"ok": False, "error": "…"}.
"""
from __future__ import annotations

import os
import pickle
import struct
import sys


def cuda_libraries() -> None:
    """Библиотеки NVIDIA лежат в пакетах nvidia/… рядом с onnxruntime-gpu. Windows сама их там не найдёт,
    поэтому подгружаем их заранее: дальше onnxruntime найдёт их уже загруженными."""
    import ctypes
    import glob
    paths = os.environ.get("PYTHONPATH", "").split(os.pathsep) + [os.environ.get("TRANSBIK_NVIDIA", "")]
    roots = [p for p in paths if p and os.path.isdir(os.path.join(p, "nvidia"))]
    folders = []
    for root in roots:
        for folder, _dirs, names in os.walk(os.path.join(root, "nvidia")):
            if any(n.lower().endswith(".dll") for n in names):
                folders.append(folder)
    for folder in folders:
        os.add_dll_directory(folder)
    os.environ["PATH"] = os.pathsep.join(folders + [os.environ.get("PATH", "")])
    order = ("cudart", "nvJitLink", "nvrtc", "cublasLt", "cublas", "cufft", "curand", "cudnn64")
    rank = lambda f: next((i for i, n in enumerate(order) if os.path.basename(f).startswith(n)), None)  # noqa: E731
    files = sorted((f for d in folders for f in glob.glob(os.path.join(d, "*.dll")) if rank(f) is not None), key=rank)
    for f in files:
        try:
            ctypes.WinDLL(f)
        except OSError as exc:
            sys.stderr.write(f"could not load {os.path.basename(f)}: {exc}\n")


def _read(stream):
    head = stream.read(4)
    if len(head) < 4:
        return None
    n = struct.unpack("<I", head)[0]
    return pickle.loads(stream.read(n))


def _write(stream, obj) -> None:
    data = pickle.dumps(obj, protocol=5)
    stream.write(struct.pack("<I", len(data)) + data)
    stream.flush()


def main() -> int:
    out, inp = sys.stdout.buffer, sys.stdin.buffer
    sys.stdout = sys.stderr            # случайный print не должен ломать обмен
    try:
        if sys.platform == "win32":
            cuda_libraries()
        import onnxruntime as ort
        test = bool(os.environ.get("TRANSBIK_CUDA_TEST"))      # проверка обмена без видеокарты
        if "CUDAExecutionProvider" not in ort.get_available_providers() and not test:
            raise RuntimeError("в onnxruntime нет CUDA")
        _write(out, {"ok": True, "ready": True})
    except Exception as exc:  # noqa: BLE001
        _write(out, {"ok": False, "error": f"{type(exc).__name__}: {exc}"})
        return 3
    sessions = {}
    while True:
        msg = _read(inp)
        if msg is None:
            return 0
        try:
            if msg["op"] == "load":
                key = msg["path"]
                if key not in sessions:
                    opts = ort.SessionOptions()
                    opts.log_severity_level = 3
                    s = ort.InferenceSession(key, opts, providers=[
                        ("CUDAExecutionProvider", {"cudnn_conv_algo_search": "HEURISTIC"}), "CPUExecutionProvider"])
                    if s.get_providers()[0] != "CUDAExecutionProvider" and not test:
                        raise RuntimeError(f"CUDA не запустилась, модель считает {s.get_providers()[0]}")
                    sessions[key] = s
                s = sessions[key]
                io = lambda xs: [(x.name, list(x.shape), x.type) for x in xs]  # noqa: E731
                _write(out, {"ok": True, "key": key, "provider": s.get_providers()[0],
                             "inputs": io(s.get_inputs()), "outputs": io(s.get_outputs())})
            elif msg["op"] == "run":
                res = sessions[msg["key"]].run(msg.get("names"), msg["feed"])
                _write(out, {"ok": True, "out": res})
            else:
                _write(out, {"ok": False, "error": "неизвестная команда"})
        except Exception as exc:  # noqa: BLE001
            _write(out, {"ok": False, "error": f"{type(exc).__name__}: {exc}"})


if __name__ == "__main__":
    sys.exit(main())
