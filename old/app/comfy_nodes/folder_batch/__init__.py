"""Folder batch nodes: load one image per run from any folder, save next to it.

LoadImageFromFolderByIndex — picks the N-th image (natural sort) from a folder.
    Set "index" to increment after each run and queue as many runs as there
    are pages: every run processes exactly one page.
SaveImageToFolder — writes the result as PNG into <folder>/<subfolder>/<name>.png.
"""
from __future__ import annotations

import os
import re

import numpy as np
import torch
from PIL import Image, ImageOps

EXTS = (".png", ".jpg", ".jpeg", ".webp", ".bmp")


def _natural_key(name: str):
    return [int(t) if t.isdigit() else t.lower() for t in re.split(r"(\d+)", name)]


def _list_images(folder: str) -> list[str]:
    folder = folder.strip().strip('"')
    if not os.path.isdir(folder):
        raise FileNotFoundError(f"Папка не найдена: {folder}")
    files = [
        f for f in os.listdir(folder)
        if f.lower().endswith(EXTS) and os.path.isfile(os.path.join(folder, f))
    ]
    if not files:
        raise FileNotFoundError(f"В папке нет картинок (png/jpg/webp): {folder}")
    return sorted(files, key=_natural_key)


class LoadImageFromFolderByIndex:
    @classmethod
    def INPUT_TYPES(cls):
        return {
            "required": {
                "folder": ("STRING", {"default": r"D:\Comfy-Desktop\cleancomics"}),
                "index": ("INT", {"default": 0, "min": 0, "max": 99999, "step": 1,
                                  "control_after_generate": True}),
            }
        }

    RETURN_TYPES = ("IMAGE", "STRING", "INT", "INT")
    RETURN_NAMES = ("image", "filename", "index", "total")
    FUNCTION = "load"
    CATEGORY = "image/folder batch"

    def load(self, folder, index):
        files = _list_images(folder)
        i = index % len(files)
        name = files[i]
        path = os.path.join(folder.strip().strip('"'), name)
        img = Image.open(path)
        img = ImageOps.exif_transpose(img).convert("RGB")
        arr = np.asarray(img).astype(np.float32) / 255.0
        print(f"[folder batch] {i + 1}/{len(files)}: {name}")
        return (torch.from_numpy(arr)[None, ...], os.path.splitext(name)[0], i, len(files))

    @classmethod
    def IS_CHANGED(cls, folder, index):
        try:
            files = _list_images(folder)
            name = files[index % len(files)]
            return f"{name}:{os.path.getmtime(os.path.join(folder.strip().strip(chr(34)), name))}"
        except Exception:
            return float("nan")


class SaveImageToFolder:
    @classmethod
    def INPUT_TYPES(cls):
        return {
            "required": {
                "images": ("IMAGE",),
                "folder": ("STRING", {"default": r"D:\Comfy-Desktop\cleancomics"}),
                "subfolder": ("STRING", {"default": "clean"}),
                "filename": ("STRING", {"default": "page", "forceInput": True}),
            }
        }

    RETURN_TYPES = ()
    FUNCTION = "save"
    OUTPUT_NODE = True
    CATEGORY = "image/folder batch"

    def save(self, images, folder, subfolder, filename):
        out_dir = os.path.join(folder.strip().strip('"'), subfolder.strip())
        os.makedirs(out_dir, exist_ok=True)
        for k, image in enumerate(images):
            arr = np.clip(image.cpu().numpy() * 255.0, 0, 255).astype(np.uint8)
            suffix = "" if len(images) == 1 else f"_{k}"
            path = os.path.join(out_dir, f"{filename}{suffix}.png")
            Image.fromarray(arr).save(path, compress_level=4)
            print(f"[folder batch] saved: {path}")
        return {}


class ColorMatchToOriginal:
    """Подгоняет тон картинки от Qwen к оригиналу.

    Qwen возвращает картинку со слабым сдвигом цвета по всей странице.
    Из-за этого маска разницы при низком пороге ловит "пятна" везде, а при
    высоком — пропускает бледные края букв (силуэты). Узел считает сдвиг
    тона по клеткам (медиана — буквы её не сбивают), сглаживает и вычитает.
    Клетки, где разница больше max_shift (там реально стёрт текст), не
    считаются сдвигом — их заполняют соседи.
    """

    @classmethod
    def INPUT_TYPES(cls):
        return {
            "required": {
                "original": ("IMAGE",),
                "edited": ("IMAGE",),
                "cell": ("INT", {"default": 48, "min": 8, "max": 512, "step": 8}),
                "max_shift": ("FLOAT", {"default": 0.06, "min": 0.0, "max": 0.5, "step": 0.01}),
            }
        }

    RETURN_TYPES = ("IMAGE",)
    RETURN_NAMES = ("image",)
    FUNCTION = "match"
    CATEGORY = "image/folder batch"

    def match(self, original, edited, cell, max_shift):
        import torch.nn.functional as F
        o = original[..., :3].float()
        e = edited[..., :3].float().to(o.device)
        B, H, W, C = o.shape
        if e.shape[1:3] != (H, W):
            e = F.interpolate(e.permute(0, 3, 1, 2), size=(H, W), mode="bilinear",
                              align_corners=False).permute(0, 2, 3, 1)
        if e.shape[0] != B:
            e = e[:1].expand(B, -1, -1, -1)
        d = (o - e).permute(0, 3, 1, 2)
        ph, pw = (-H) % cell, (-W) % cell
        if ph or pw:
            d = F.pad(d, (0, pw, 0, ph), mode="replicate")
        gh, gw = d.shape[2] // cell, d.shape[3] // cell
        cells = d.reshape(B, C, gh, cell, gw, cell).permute(0, 1, 2, 4, 3, 5).reshape(B, C, gh, gw, cell * cell)
        med = cells.median(dim=-1).values
        valid = (med.abs() <= max_shift).all(dim=1, keepdim=True).float()
        k = 5
        num = F.avg_pool2d(med * valid, k, 1, k // 2, count_include_pad=False)
        den = F.avg_pool2d(valid, k, 1, k // 2, count_include_pad=False)
        if valid.sum() > 0:
            glob = (med * valid).sum(dim=(2, 3), keepdim=True) / valid.sum(dim=(2, 3), keepdim=True).clamp(min=1)
        else:
            glob = torch.zeros_like(med[..., :1, :1])
        fill = torch.where(den > 0, num / den.clamp(min=1e-6), glob.expand_as(med))
        med = torch.where(valid > 0, med, fill)
        med = F.avg_pool2d(med, 3, 1, 1, count_include_pad=False)
        corr = F.interpolate(med, size=(gh * cell, gw * cell), mode="bilinear", align_corners=False)[:, :, :H, :W]
        out = (e + corr.permute(0, 2, 3, 1)).clamp(0, 1)
        return (out,)


class MatchSoftness:
    """Делает оригинал таким же мягким, как картинка от Qwen: уменьшает до размера,
    в котором работал Qwen, и растягивает обратно тем же способом (lanczos).
    Тогда при сравнении линии рисунка не отличаются, и в маску попадает только стёртый текст.
    Для вставки по-прежнему используется резкий оригинал."""

    @classmethod
    def INPUT_TYPES(cls):
        return {"required": {"original": ("IMAGE",), "qwen_small": ("IMAGE",)}}

    RETURN_TYPES = ("IMAGE",)
    RETURN_NAMES = ("image",)
    FUNCTION = "soften"
    CATEGORY = "image/folder batch"

    def soften(self, original, qwen_small):
        H, W = original.shape[1], original.shape[2]
        h, w = qwen_small.shape[1], qwen_small.shape[2]
        x = original[..., :3].movedim(-1, 1)
        try:
            import comfy.utils as cu
            small = cu.common_upscale(x, w, h, "area", "disabled")
            back = cu.common_upscale(small, W, H, "lanczos", "disabled")
        except ImportError:
            import torch.nn.functional as F
            small = F.interpolate(x, size=(h, w), mode="area")
            back = F.interpolate(small, size=(H, W), mode="bicubic", align_corners=False)
        return (back.movedim(1, -1).clamp(0, 1),)


NODE_CLASS_MAPPINGS = {
    "LoadImageFromFolderByIndex": LoadImageFromFolderByIndex,
    "SaveImageToFolder": SaveImageToFolder,
    "ColorMatchToOriginal": ColorMatchToOriginal,
    "MatchSoftness": MatchSoftness,
}
NODE_DISPLAY_NAME_MAPPINGS = {
    "LoadImageFromFolderByIndex": "Load Image From Folder (by index)",
    "SaveImageToFolder": "Save Image To Folder",
    "ColorMatchToOriginal": "Color Match To Original",
    "MatchSoftness": "Match Softness",
}
