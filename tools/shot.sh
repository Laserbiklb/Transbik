#!/bin/bash
# Снимок окна программы для проверок: shot.sh файл.png [действие] [папка программы] [мс]
pgrep -x Xvfb >/dev/null || { Xvfb :99 -screen 0 1600x1000x24 >/dev/null 2>&1 & sleep 1; }
OUT=$1; ACT=${2:-none}; HOME_DIR=${3:-/tmp/tbtest/home}; MS=${4:-1800}
DISPLAY=:99 QT_QPA_PLATFORM=xcb QSG_RHI_BACKEND=opengl LANG=C.UTF-8 timeout $(( MS / 1000 + 40 )) "$(dirname "$0")/../build/Transbik2" \
  --dev-home "$HOME_DIR" --dev-shot "$OUT" --dev-ms "$MS" --dev-action "$ACT" 2>&1 | grep -v -i "locale\|for more information"
