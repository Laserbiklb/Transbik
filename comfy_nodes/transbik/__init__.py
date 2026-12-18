"""Свои узлы ComfyUI программы Transbik 2 (ставятся вместе с программой, ComfyUI находит их сам).

LoadImageFromFolderByIndex — картинка из папки по номеру (естественный порядок имён): программа кладёт в папку задания
    одну картинку (страницу, кусок или общий лист) и берёт номер 0.
SaveImageToFolder — итог в PNG: <папка>/<подпапка>/<имя>.png.
MatchSoftness — оригинал такой же мягкий, как картинка Qwen: уменьшить до её размера («area») и растянуть обратно
    (lanczos) — тогда линии рисунка при сравнении не отличаются и в маску разницы попадает только стёртый текст.
ColorMatchToOriginal — убрать слабый сдвиг цвета Qwen по всей странице: сдвиг по клеткам (медиана — буквы её не
    сбивают), клетки со стёртым текстом (сдвиг больше max_shift) заполняют соседи, всё сглаживается и вычитается.
Имена узлов и их входы — те же, что в workflow «Чистка папки Qwen» старого Transbik.
"""
from __future__ import annotations

import os
import re

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image, ImageOps

IMAGE_EXTS = (".png", ".jpg", ".jpeg", ".webp", ".bmp")


def _clean_path(p: str) -> str:
    return p.strip().strip('"')


def _images_in(folder: str) -> list[str]:
    folder = _clean_path(folder)
    if not os.path.isdir(folder):
        raise FileNotFoundError(f"Папка не найдена: {folder}")
    names = [n for n in os.listdir(folder)
             if n.lower().endswith(IMAGE_EXTS) and os.path.isfile(os.path.join(folder, n))]
    if not names:
        raise FileNotFoundError(f"В папке нет картинок (png/jpg/webp): {folder}")

    def natural(name: str):
        return [int(t) if t.isdigit() else t.lower() for t in re.split(r"(\d+)", name)]

    return sorted(names, key=natural)


class LoadImageFromFolderByIndex:
    CATEGORY = "Transbik"
    FUNCTION = "load"
    RETURN_TYPES = ("IMAGE", "STRING", "INT", "INT")
    RETURN_NAMES = ("image", "filename", "index", "total")

    @classmethod
    def INPUT_TYPES(cls):
        return {"required": {
            "folder": ("STRING", {"default": ""}),
            "index": ("INT", {"default": 0, "min": 0, "max": 99999, "step": 1, "control_after_generate": True}),
        }}

    def load(self, folder, index):
        names = _images_in(folder)
        k = index % len(names)
        img = ImageOps.exif_transpose(Image.open(os.path.join(_clean_path(folder), names[k]))).convert("RGB")
        pixels = torch.from_numpy(np.asarray(img).astype(np.float32) / 255.0)[None, ...]
        print(f"[Transbik] {k + 1}/{len(names)}: {names[k]}")
        return (pixels, os.path.splitext(names[k])[0], k, len(names))

    @classmethod
    def IS_CHANGED(cls, folder, index):
        # та же картинка с тем же временем изменения — ComfyUI может взять готовое
        try:
            names = _images_in(folder)
            name = names[index % len(names)]
            return f"{name}:{os.path.getmtime(os.path.join(_clean_path(folder), name))}"
        except Exception:
            return float("nan")


class SaveImageToFolder:
    CATEGORY = "Transbik"
    FUNCTION = "save"
    RETURN_TYPES = ()
    OUTPUT_NODE = True

    @classmethod
    def INPUT_TYPES(cls):
        return {"required": {
            "images": ("IMAGE",),
            "folder": ("STRING", {"default": ""}),
            "subfolder": ("STRING", {"default": "clean"}),
            "filename": ("STRING", {"default": "page", "forceInput": True}),
        }}

    def save(self, images, folder, subfolder, filename):
        where = os.path.join(_clean_path(folder), subfolder.strip())
        os.makedirs(where, exist_ok=True)
        for k, image in enumerate(images):
            pixels = np.clip(image.cpu().numpy() * 255.0, 0, 255).astype(np.uint8)
            name = filename if len(images) == 1 else f"{filename}_{k}"
            path = os.path.join(where, name + ".png")
            Image.fromarray(pixels).save(path, compress_level=4)
            print(f"[Transbik] записано: {path}")
        return {}


class ColorMatchToOriginal:
    CATEGORY = "Transbik"
    FUNCTION = "match"
    RETURN_TYPES = ("IMAGE",)
    RETURN_NAMES = ("image",)

    @classmethod
    def INPUT_TYPES(cls):
        return {"required": {
            "original": ("IMAGE",),
            "edited": ("IMAGE",),
            "cell": ("INT", {"default": 48, "min": 8, "max": 512, "step": 8}),
            "max_shift": ("FLOAT", {"default": 0.06, "min": 0.0, "max": 0.5, "step": 0.01}),
        }}

    def match(self, original, edited, cell, max_shift):
        orig = original[..., :3].float()
        ed = edited[..., :3].float().to(orig.device)
        n, h, w, ch = orig.shape
        if ed.shape[1:3] != (h, w):
            ed = F.interpolate(ed.permute(0, 3, 1, 2), size=(h, w), mode="bilinear", align_corners=False).permute(0, 2, 3, 1)
        if ed.shape[0] != n:
            ed = ed[:1].expand(n, -1, -1, -1)
        diff = (orig - ed).permute(0, 3, 1, 2)
        pad_h, pad_w = (-h) % cell, (-w) % cell
        if pad_h or pad_w:
            diff = F.pad(diff, (0, pad_w, 0, pad_h), mode="replicate")
        gh, gw = diff.shape[2] // cell, diff.shape[3] // cell
        # сдвиг каждой клетки — медиана разницы (буквы её не сбивают)
        cells = diff.reshape(n, ch, gh, cell, gw, cell).permute(0, 1, 2, 4, 3, 5).reshape(n, ch, gh, gw, cell * cell)
        shift = cells.median(dim=-1).values
        # клетки, где разница больше max_shift (там стёрт текст), — не сдвиг: их заполняют соседи
        good = (shift.abs() <= max_shift).all(dim=1, keepdim=True).float()
        num = F.avg_pool2d(shift * good, 5, 1, 2, count_include_pad=False)
        den = F.avg_pool2d(good, 5, 1, 2, count_include_pad=False)
        if good.sum() > 0:
            overall = (shift * good).sum(dim=(2, 3), keepdim=True) / good.sum(dim=(2, 3), keepdim=True).clamp(min=1)
        else:
            overall = torch.zeros_like(shift[..., :1, :1])
        filled = torch.where(den > 0, num / den.clamp(min=1e-6), overall.expand_as(shift))
        shift = torch.where(good > 0, shift, filled)
        shift = F.avg_pool2d(shift, 3, 1, 1, count_include_pad=False)
        fix = F.interpolate(shift, size=(gh * cell, gw * cell), mode="bilinear", align_corners=False)[:, :, :h, :w]
        return ((ed + fix.permute(0, 2, 3, 1)).clamp(0, 1),)


class MatchSoftness:
    CATEGORY = "Transbik"
    FUNCTION = "soften"
    RETURN_TYPES = ("IMAGE",)
    RETURN_NAMES = ("image",)

    @classmethod
    def INPUT_TYPES(cls):
        return {"required": {"original": ("IMAGE",), "qwen_small": ("IMAGE",)}}

    def soften(self, original, qwen_small):
        h0, w0 = original.shape[1], original.shape[2]
        h1, w1 = qwen_small.shape[1], qwen_small.shape[2]
        x = original[..., :3].movedim(-1, 1)
        try:
            import comfy.utils as cu
            back = cu.common_upscale(cu.common_upscale(x, w1, h1, "area", "disabled"), w0, h0, "lanczos", "disabled")
        except ImportError:          # вне ComfyUI (проверки) — тем же способом, что у torch
            back = F.interpolate(F.interpolate(x, size=(h1, w1), mode="area"), size=(h0, w0), mode="bicubic", align_corners=False)
        return (back.movedim(1, -1).clamp(0, 1),)


NODE_CLASS_MAPPINGS = {
    "LoadImageFromFolderByIndex": LoadImageFromFolderByIndex,
    "SaveImageToFolder": SaveImageToFolder,
    "ColorMatchToOriginal": ColorMatchToOriginal,
    "MatchSoftness": MatchSoftness,
}
NODE_DISPLAY_NAME_MAPPINGS = {
    "LoadImageFromFolderByIndex": "Страница из папки (Transbik)",
    "SaveImageToFolder": "Сохранить в папку (Transbik)",
    "ColorMatchToOriginal": "Цвет как в оригинале (Transbik)",
    "MatchSoftness": "Мягкость как у Qwen (Transbik)",
}
