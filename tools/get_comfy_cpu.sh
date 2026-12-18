#!/bin/bash
# Настоящий ComfyUI на процессоре — для проверок в облаке без видеокарты (запуск своего ComfyUI, свои узлы, граф Qwen
# принимается). Ставится в папку (по умолчанию /tmp/xcomfy): ComfyUI с GitHub, Python-окружение venv с PyPI (~4 ГБ).
# Потом: TRANSBIK_COMFY_CPU=/tmp/xcomfy bash tools/ui_check.sh … и python3 tools/comfy_nodes_check.py /tmp/xcomfy/ComfyUI /tmp/xcomfy/venv/bin/python
set -e
D=${1:-/tmp/xcomfy}
mkdir -p "$D"
[ -d "$D/ComfyUI" ] || git clone -q --depth 1 https://github.com/comfyanonymous/ComfyUI.git "$D/ComfyUI"
[ -x "$D/venv/bin/python" ] || python3 -m venv "$D/venv"
"$D/venv/bin/pip" install -q --upgrade pip
"$D/venv/bin/pip" install -q -r "$D/ComfyUI/requirements.txt"
echo "ComfyUI на процессоре: $D"
