"""Скачать ONNX Runtime с DirectML (Microsoft, NuGet) для сборки под Windows.

python tools/get_ort.py C:\\ort C:\\dml
В первой папке — ONNX Runtime (build/native/include, runtimes/win-x64/native), во второй — DirectML (bin/x64-win/DirectML.dll)."""
import io
import sys
import urllib.request
import zipfile

ORT = ("microsoft.ml.onnxruntime.directml", "1.24.4")
DML = ("microsoft.ai.directml", "1.15.4")


def fetch(pkg, ver, dest):
    url = f"https://api.nuget.org/v3-flatcontainer/{pkg}/{ver}/{pkg}.{ver}.nupkg"
    data = urllib.request.urlopen(url, timeout=120).read()
    zipfile.ZipFile(io.BytesIO(data)).extractall(dest)
    print(f"{pkg} {ver}: {len(data) / 1e6:.1f} МБ → {dest}")


fetch(*ORT, sys.argv[1])
fetch(*DML, sys.argv[2])
