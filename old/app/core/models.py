"""Модели: поиск текста (RT-DETR) и распознавание (PP-OCRv6).

Считают на видеокарте (DirectML), если она есть и это быстрее, иначе на процессоре."""
from __future__ import annotations

import os
import time
import urllib.error
import urllib.request
from pathlib import Path

import numpy as np

from . import cuda

FILES = {
    "detector.onnx": ("ogkalu/comic-text-and-bubble-detector", "detector.onnx"),
    "ppocrv6/inference.onnx": ("PaddlePaddle/PP-OCRv6_medium_rec_onnx", "inference.onnx"),
    "ppocrv6/inference.yml": ("PaddlePaddle/PP-OCRv6_medium_rec_onnx", "inference.yml"),
}
CLASS_MAP = {0: "bubble", 1: "text_bubble", 2: "text_free"}

_det = None
_rec = None
_chars: list[str] = []


def _search_dirs(root: Path) -> list[Path]:
    dirs = []
    env = os.environ.get("TRANSBIK_MODELS")
    if env:
        dirs.append(Path(env))
    dirs.append(root / "models")          # всё — только в папке программы
    return dirs


def find_model(rel: str, root: Path) -> Path | None:
    for d in _search_dirs(root):
        p = d / rel
        if p.is_file() and p.stat().st_size > 1000:
            return p
    return None


def missing_models(root: Path) -> list[str]:
    return [rel for rel in FILES if find_model(rel, root) is None]


# Дополнительные модели — скачиваются, только когда понадобились (кнопкой или при первом использовании)
EXTRA = {
    "lama": {"title": "Умная заливка LaMa", "files": {
        "lama/lama_fp32.onnx": ("Carve/LaMa-ONNX", "lama_fp32.onnx")}},
    "sam": {"title": "Чистка по объекту SAM 2.1", "files": {
        "sam2/onnx/vision_encoder.onnx": ("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/vision_encoder.onnx"),
        "sam2/onnx/vision_encoder.onnx_data": ("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/vision_encoder.onnx_data"),
        "sam2/onnx/prompt_encoder_mask_decoder.onnx": ("onnx-community/sam2.1-hiera-tiny-ONNX",
                                                       "onnx/prompt_encoder_mask_decoder.onnx"),
        "sam2/onnx/prompt_encoder_mask_decoder.onnx_data": ("onnx-community/sam2.1-hiera-tiny-ONNX",
                                                            "onnx/prompt_encoder_mask_decoder.onnx_data")}},
}


def extra_missing(root: Path, key: str) -> list[str]:
    return [rel for rel in EXTRA[key]["files"] if find_model(rel, root) is None]


def extra_ready(root: Path, key: str) -> bool:
    return not extra_missing(root, key)


def download_extra(root: Path, key: str, progress=None) -> None:
    files = EXTRA[key]["files"]
    _download(root, extra_missing(root, key), files, progress)


def download_missing(root: Path, progress=None) -> None:
    """Скачать недостающие модели в <Transbik>/models."""
    _download(root, missing_models(root), FILES, progress)


# Что качается и сколько весит — для окна «Нужно скачать» (МБ, как на Hugging Face)
GROUPS = {
    "own": {"title": "Поиск и распознавание текста", "mb": 245},
    "lama": {"title": "Умная заливка LaMa", "mb": 208},
    "sam": {"title": "Чистка по объекту SAM 2.1", "mb": 156},
}
# если основной сайт недоступен, пробуем зеркало (как в LasSubbik)
HOSTS = ("https://huggingface.co", "https://hf-mirror.com")


def group_ready(root: Path, key: str) -> bool:
    return not missing_models(root) if key == "own" else extra_ready(root, key)


def need(root: Path, keys) -> list[dict]:
    """Каких моделей не хватает из нужных функции: [{key, title, mb}]."""
    return [{"key": k, "title": GROUPS[k]["title"], "mb": GROUPS[k]["mb"]}
            for k in keys if k in GROUPS and not group_ready(root, k)]


def _download(root: Path, todo: list[str], table: dict, progress=None) -> None:
    """Качает в <Transbik>/models. Недокачанный файл (.part) остаётся: следующая загрузка продолжит
    с того же места, а не начнёт заново."""
    for k, rel in enumerate(todo):
        repo, file = table[rel]
        dest = root / "models" / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        part = dest.with_suffix(dest.suffix + ".part")
        last = None
        for host in HOSTS:
            try:
                _fetch(f"{host}/{repo}/resolve/main/{file}?download=true", part,
                       lambda done, total: progress and progress(k, len(todo), rel, done, total))
                last = None
                break
            except (urllib.error.URLError, TimeoutError, ConnectionError, OSError) as e:
                if isinstance(e, urllib.error.HTTPError) and e.code in (401, 403, 404):
                    raise                     # файла нет — зеркало не поможет
                last = last or e              # связь оборвалась или сайт недоступен — пробуем зеркало
        if last is not None:
            raise last                        # ошибка основного сайта понятнее, чем ошибка зеркала
        part.replace(dest)


def _fetch(url: str, part: Path, progress) -> None:
    have = part.stat().st_size if part.is_file() else 0
    headers = {"User-Agent": "Transbik/1.0"}
    if have:
        headers["Range"] = f"bytes={have}-"
    req = urllib.request.Request(url, headers=headers)
    try:
        resp = urllib.request.urlopen(req, timeout=60)
    except urllib.error.HTTPError as e:
        if e.code == 416 and have:            # уже скачан целиком
            return
        raise
    with resp:
        if have and resp.status != 206:       # сервер не умеет продолжать — качаем заново
            have = 0
        size = int(resp.headers.get("Content-Length", -1))
        total = have + size if size > 0 else -1
        done = have
        with open(part, "ab" if have else "wb") as out:
            while True:
                chunk = resp.read(1024 * 256)
                if not chunk:
                    break
                out.write(chunk)
                done += len(chunk)
                progress(done, total)         # может прервать: «Отменить» загрузку (.part остаётся)
        if total > 0 and done < total:
            raise ConnectionError(f"связь оборвалась на {done / 1e6:.0f} из {total / 1e6:.0f} МБ")


def _session(path: Path, gpu: bool):
    import onnxruntime as ort

    opts = ort.SessionOptions()
    opts.log_severity_level = 3
    if gpu:
        # DirectML не работает с этими двумя оптимизациями памяти
        opts.enable_mem_pattern = False
        opts.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
        return ort.InferenceSession(str(path), sess_options=opts,
                                    providers=["DmlExecutionProvider", "CPUExecutionProvider"])
    return ort.InferenceSession(str(path), sess_options=opts, providers=["CPUExecutionProvider"])


def gpu_available() -> bool:
    if os.environ.get("TRANSBIK_CPU"):
        return False
    try:
        import onnxruntime as ort

        return "DmlExecutionProvider" in ort.get_available_providers()
    except Exception:
        return False


class _Model:
    """Модель, которая сама выбирает, где считать.

    Есть видеокарта — первые запуски идут на ней, следующие на процессоре, потом остаётся тот,
    кто оказался быстрее (время меряется на единицу размера входа, первый запуск каждого не
    считается: он медленный из-за подготовки). Ошибка на видеокарте — дальше только процессор.
    Выбор запоминается до закрытия программы."""

    TRIES = 4

    def __init__(self, path: Path, name: str):
        self.path, self.name = path, name
        self.sess: dict[str, object] = {}
        self.times: dict[str, list[float]] = {"gpu": [], "cpu": []}
        self.calls = {"gpu": 0, "cpu": 0}
        self.mode = None if gpu_available() else "cpu"
        if cuda.usable():
            s = cuda.session(path)            # видеокарта NVIDIA через дополнение CUDA — быстрее всего
            if s is not None:
                self.sess["cuda"] = s
                self.mode = "cuda"
                print(f"{self.name}: считаю на видеокарте (CUDA)", flush=True)

    def _get(self, dev: str):
        if dev not in self.sess:
            self.sess[dev] = _session(self.path, dev == "gpu")
        return self.sess[dev]

    def _drop_cuda(self, e) -> None:
        print(f"{self.name}: CUDA не справилась ({e}), дальше считаю как обычно", flush=True)
        cuda._fail(str(e))
        self.sess.pop("cuda", None)
        self.mode = None if gpu_available() else "cpu"

    def _pick(self) -> str:
        if self.mode:
            return self.mode
        if self.calls["gpu"] <= self.TRIES:
            return "gpu"
        if self.calls["cpu"] <= self.TRIES:
            return "cpu"
        g = sum(self.times["gpu"]) / max(1, len(self.times["gpu"]))
        c = sum(self.times["cpu"]) / max(1, len(self.times["cpu"]))
        self.mode = "gpu" if g <= c else "cpu"
        print(f"{self.name}: считаю на {'видеокарте' if self.mode == 'gpu' else 'процессоре'} "
              f"(видеокарта {g * 1e6:.2f}, процессор {c * 1e6:.2f} мкс на точку)", flush=True)
        self.sess.pop("cpu" if self.mode == "gpu" else "gpu", None)     # вторая копия модели больше не нужна
        return self.mode

    def _info_dev(self) -> str:
        if self.mode == "cuda":
            return "cuda"
        return "cpu" if self.mode == "cpu" else "gpu" if gpu_available() else "cpu"

    def get_inputs(self):
        return self._get(self._info_dev()).get_inputs()

    def get_outputs(self):
        return self._get(self._info_dev()).get_outputs()

    def run(self, names, feed: dict):
        if self.mode == "cuda":
            try:
                return self.sess["cuda"].run(names, feed)
            except Exception as e:
                self._drop_cuda(e)
        dev = self._pick()
        size = float(sum(np.asarray(v).size for v in feed.values())) or 1.0
        t0 = time.perf_counter()
        try:
            out = self._get(dev).run(names, feed)
        except Exception as e:
            if dev != "gpu":
                raise
            print(f"{self.name}: видеокарта не справилась ({type(e).__name__}: {e}), дальше считаю на процессоре", flush=True)
            self.mode = "cpu"
            self.sess.pop("gpu", None)
            return self.run(names, feed)
        dt = time.perf_counter() - t0
        self.calls[dev] += 1
        if self.calls[dev] > 1 and not self.mode:
            self.times[dev].append(dt / size)
        return out


def load(root: Path) -> None:
    global _det, _rec, _chars
    if _det is None:
        _det = _Model(find_model("detector.onnx", root), "Поиск текста")
    if _rec is None:
        import yaml

        _rec = _Model(find_model("ppocrv6/inference.onnx", root), "Распознавание текста")
        cfg = yaml.safe_load(find_model("ppocrv6/inference.yml", root).read_text(encoding="utf-8"))
        _chars = ["blank"] + list(cfg["PostProcess"]["character_dict"]) + [" "]


def unload() -> None:
    global _det, _rec
    _det = None
    _rec = None


# ---------------------------------------------------------------- поиск текста
def _detect_once(img_rgb: np.ndarray, thr: float) -> list[dict]:
    import cv2

    h, w = img_rgb.shape[:2]
    small = cv2.resize(img_rgb, (640, 640), interpolation=cv2.INTER_LINEAR)
    tensor = np.ascontiguousarray((small.astype(np.float32) / 255.0).transpose(2, 0, 1)[None])
    feed = {"images": tensor, "orig_target_sizes": np.array([[w, h]], dtype=np.int64)}
    outs = _det.run(None, feed)
    by = {o.name.lower(): np.asarray(v) for o, v in zip(_det.get_outputs(), outs)}
    labels, boxes, scores = by["labels"][0], by["boxes"][0], by["scores"][0]
    res = []
    for lab, box, sc in zip(labels, boxes, scores):
        cls = CLASS_MAP.get(int(lab), "bubble")
        # текст поверх рисунка (звуки) модель находит менее уверенно — порог для него ниже
        if cls == "bubble" or sc < (thr if cls == "text_bubble" else thr * 0.65):
            continue
        x0, y0, x1, y1 = [float(v) for v in box]
        x0, y0, x1, y1 = max(0.0, x0), max(0.0, y0), min(float(w), x1), min(float(h), y1)
        if x1 - x0 < 4 or y1 - y0 < 4:
            continue
        res.append({"x": x0, "y": y0, "w": x1 - x0, "h": y1 - y0, "cls": cls, "score": float(sc)})
    return res


def _iou(a: dict, b: dict) -> tuple[float, float]:
    ix = max(0.0, min(a["x"] + a["w"], b["x"] + b["w"]) - max(a["x"], b["x"]))
    iy = max(0.0, min(a["y"] + a["h"], b["y"] + b["h"]) - max(a["y"], b["y"]))
    inter = ix * iy
    union = a["w"] * a["h"] + b["w"] * b["h"] - inter
    small = min(a["w"] * a["h"], b["w"] * b["h"])
    return (inter / union if union > 0 else 0.0, inter / small if small > 0 else 0.0)


def _nms(boxes: list[dict]) -> list[dict]:
    boxes = sorted(boxes, key=lambda b: -b["score"])
    keep: list[dict] = []
    for b in boxes:
        dup = False
        for k in keep:
            iou, cover = _iou(b, k)
            if iou > 0.45 or cover > 0.8:
                dup = True
                break
        if not dup:
            keep.append(b)
    return keep


def detect(img_rgb: np.ndarray, thr: float = 0.3) -> list[dict]:
    """Найти блоки текста. Длинные страницы (вебтун) режутся на куски."""
    h, w = img_rgb.shape[:2]
    if h <= w * 1.8:
        boxes = _detect_once(img_rgb, thr)
        # второй проход по двум половинам страницы: мелкий и бледный текст так находится лучше
        if max(h, w) >= 1000:
            th = int(h * 0.58)
            for y0 in (0, h - th):
                for b in _detect_once(img_rgb[y0:y0 + th], thr):
                    cut = (y0 == 0 and b["y"] + b["h"] > th - 4) or (y0 > 0 and b["y"] < 4)
                    b["score"] *= 0.4 if cut else 0.9
                    b["y"] += y0
                    boxes.append(b)
    else:
        th = int(w * 1.3)
        step = int(th * 0.75)
        boxes = []
        y = 0
        while True:
            y0 = min(y, max(0, h - th))
            for b in _detect_once(img_rgb[y0:y0 + th], thr):
                # блоки, обрезанные краем куска, найдутся целиком в соседнем куске
                cut_top = b["y"] < 3 and y0 > 0
                cut_bot = b["y"] + b["h"] > th - 3 and y0 + th < h
                if cut_top or cut_bot:
                    b["score"] *= 0.5
                b["y"] += y0
                boxes.append(b)
            if y0 + th >= h:
                break
            y += step
    boxes = _nms(boxes)
    for b in boxes:
        for k in ("x", "y", "w", "h"):
            b[k] = int(round(b[k]))
    return boxes


def reading_order(boxes: list[dict], page_w: int, page_h: int) -> list[dict]:
    """Сверху вниз, слева направо (ряды по высоте)."""
    rows: list[list[dict]] = []
    for b in sorted(boxes, key=lambda b: b["y"]):
        cy = b["y"] + b["h"] / 2
        for r in rows:
            r_y0 = min(x["y"] for x in r)
            r_y1 = max(x["y"] + x["h"] for x in r)
            if r_y0 <= cy <= r_y1 and (r_y1 - r_y0) < page_w * 0.6:
                r.append(b)
                break
        else:
            rows.append([b])
    out = []
    for r in sorted(rows, key=lambda r: min(x["y"] for x in r)):
        out.extend(sorted(r, key=lambda b: b["x"]))
    return out


# ---------------------------------------------------------------- распознавание
def _rec_line(line_rgb: np.ndarray) -> tuple[str, float]:
    import cv2

    img = line_rgb[:, :, ::-1]  # модель обучена на BGR
    h, w = img.shape[:2]
    if h < 2 or w < 2:
        return "", 0.0
    new_w = int(np.ceil(48 * w / float(h)))
    new_w = max(8, min(new_w, 3200))
    resized = cv2.resize(img, (new_w, 48)).astype(np.float32).transpose(2, 0, 1) / 255.0
    resized = (resized - 0.5) / 0.5
    canvas_w = max(320, new_w)
    t = np.zeros((1, 3, 48, canvas_w), dtype=np.float32)
    t[0, :, :, :new_w] = resized
    out = np.asarray(_rec.run(None, {_rec.get_inputs()[0].name: t})[0])[0]
    idx = out.argmax(axis=-1)
    prob = out.max(axis=-1)
    keep = np.ones(len(idx), dtype=bool)
    keep[1:] = idx[1:] != idx[:-1]
    keep &= idx != 0
    text = "".join(_chars[i] for i in idx[keep])
    score = float(prob[keep].mean()) if keep.any() else 0.0
    return text.strip(), score


def recognize(crop_rgb: np.ndarray) -> dict:
    """Распознать блок. Возвращает {text, lines, orient, score}.

    orient: 'h' обычный текст, 'stack' буквы столбиком, 'ccw'/'cw' текст повёрнут на бок.
    """
    from . import analyze

    h, w = crop_rgb.shape[:2]
    cands = []

    mask = analyze.rough_text_mask(crop_rgb)
    lines = analyze.split_lines(mask)
    parts, scores = [], []
    for (y0, y1, x0, x1) in lines:
        pad = 3
        sub = crop_rgb[max(0, y0 - pad):min(h, y1 + pad), max(0, x0 - pad):min(w, x1 + pad)]
        t, s = _rec_line(sub)
        if t and s >= 0.3:
            parts.append(t)
            scores.append(s)
    if not parts:
        t, s = _rec_line(crop_rgb)
        if t:
            parts, scores = [t], [s]
    if parts:
        single = all(len(p) == 1 for p in parts)
        orient = "stack" if (single and len(parts) >= 3) else "h"
        cands.append({"lines": parts, "orient": orient, "score": float(np.mean(scores))})

    if h > w * 1.8:  # высокий узкий блок: буквы столбиком или текст лежит на боку
        for k in sorted({max(2, round(h / w)), max(2, round(h / w) + 1)}):
            seg = h / k
            chars, sc = [], []
            for j in range(k):
                t, s = _rec_line(crop_rgb[int(j * seg):int((j + 1) * seg)])
                t = t.replace(" ", "")
                if len(t) != 1 or not t.isalnum():
                    chars = []
                    break
                chars.append(t)
                sc.append(s)
            if chars:
                cands.append({"lines": chars, "orient": "stack", "score": float(np.mean(sc)) + 0.05})
        for orient, k in (("ccw", 3), ("cw", 1)):
            t, s = _rec_line(np.ascontiguousarray(np.rot90(crop_rgb, k)))
            if t and len(t) >= 2:
                cands.append({"lines": [t], "orient": orient, "score": s - 0.1})

    if not cands:
        return {"text": "", "lines": [], "orient": "h", "score": 0.0}
    best = max(cands, key=lambda c: c["score"])
    if best["orient"] == "stack":
        text = "".join(best["lines"])
    else:
        text = ""
        for ln in best["lines"]:
            if text.endswith("-") and len(text) > 1 and text[-2].isalpha():
                text += ln
            else:
                text += (" " if text else "") + ln
    best["text"] = " ".join(text.split())
    return best
