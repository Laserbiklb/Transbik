"""Скачать модели поиска текста (как в старом Transbik) — для автотестов на Windows.

python tools/get_models.py C:\\models [--lama]
--lama — ещё умная заливка LaMa (208 МБ, та же версия, что в программе) — для автотестов чистки"""
import os
import sys
import urllib.request

FILES = {
    "detector.onnx": ("ogkalu/comic-text-and-bubble-detector", "detector.onnx"),
    "ppocrv6/inference.onnx": ("PaddlePaddle/PP-OCRv6_medium_rec_onnx", "inference.onnx"),
    "ppocrv6/inference.yml": ("PaddlePaddle/PP-OCRv6_medium_rec_onnx", "inference.yml"),
}
root = sys.argv[1]
if "--lama" in sys.argv:
    FILES["lama/lama_fp32.onnx"] = ("Carve/LaMa-ONNX", "lama_fp32.onnx", "c3c0c9e468934d62e79c329e35d82dd09ff8c444")
for rel, (repo, name, *rev) in FILES.items():
    dest = os.path.join(root, rel)
    if os.path.isfile(dest) and os.path.getsize(dest) > 1000:
        continue
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    url = f"https://huggingface.co/{repo}/resolve/{rev[0] if rev else 'main'}/{name}?download=true"
    req = urllib.request.Request(url, headers={"User-Agent": "Transbik/2"})
    with urllib.request.urlopen(req, timeout=300) as r, open(dest + ".part", "wb") as out:
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)
    os.replace(dest + ".part", dest)
    print(rel, os.path.getsize(dest) // 1000000, "МБ")
