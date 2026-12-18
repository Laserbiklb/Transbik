"""Скачать модели поиска текста (как в старом Transbik) — для автотестов на Windows.

python tools/get_models.py C:\\models [--lama]
--lama — ещё умная заливка LaMa (208 МБ), --sam — «По объекту» SAM 2.1 tiny (156 МБ); те же версии, что в программе —
для автотестов чистки и кистей"""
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
if "--sam" in sys.argv:
    for f in ("vision_encoder.onnx", "vision_encoder.onnx_data", "prompt_encoder_mask_decoder.onnx", "prompt_encoder_mask_decoder.onnx_data"):
        FILES["sam2/onnx/" + f] = ("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/" + f, "b9034919d2d898944252ac8984061e0efa48ed21")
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
