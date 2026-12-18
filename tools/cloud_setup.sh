#!/bin/bash
# Установка всего нужного для сборки и проверок Transbik 2 в облачной сессии Claude Code (Ubuntu 24.04, от root).
# Вставляется в окружение на claude.ai/code: Setup script. Работает меньше 5 минут, поэтому машина запоминается
# (кэш окружения) и следующие сессии стартуют уже со всем установленным.
# Нужен доступ к сети: Limited + «Allow package managers» + домены из CLAUDE.md (раздел «Облако»).
# Каждая часть ставится отдельно: если одна не скачалась, остальные всё равно ставятся, а сессия запускается.
# Что не встало — видно в /opt/transbik_setup.log, CLAUDE.md говорит проверить это первым делом.

LOG=/opt/transbik_setup.log
: > "$LOG"
QT_VER=6.11.3
ORT_VER=1.24.4

step() { # step <имя> <команда…>
  local name=$1; shift
  if "$@" >>"$LOG" 2>&1; then echo "ok   $name" | tee -a "$LOG"; else echo "FAIL $name" | tee -a "$LOG"; fi
}

apt_libs() {
  apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq \
    libjpeg-turbo8-dev libwebp-dev libdeflate-dev zlib1g-dev libgl-dev libegl-dev libxkbcommon-dev \
    libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 libxcb-shape0 libxcb-xinerama0 \
    libxcb-image0 libxcb-render-util0 libfontconfig1 libgl1-mesa-dri xvfb cmake ninja-build g++ python3-pip 7zip
}

qt() {
  [ -f /opt/Qt/$QT_VER/gcc_64/lib/cmake/Qt6/Qt6Config.cmake ] && return 0
  cd /tmp &&
  aqt install-qt --base https://qt.mirror.constant.com/ linux desktop $QT_VER linux_gcc_64 \
      -m qtshadertools qtimageformats -O /opt/Qt
}

ort() { # ONNX Runtime для Linux (нейросети поиска текста)
  [ -f /opt/ort/lib/libonnxruntime.so ] && return 0
  mkdir -p /opt/ort &&
  curl -fsSL --retry 3 https://github.com/microsoft/onnxruntime/releases/download/v$ORT_VER/onnxruntime-linux-x64-$ORT_VER.tgz |
    tar xz -C /opt/ort --strip-components=1
}

py() { # aqtinstall для Qt; сверка PSD сторонней читалкой и картинки для проверок;
  # OpenCV 4.x — только для сверки чистки и разбора со старым Transbik (old/app/core), в программу не идёт
  pip install --break-system-packages -q aqtinstall pillow psd-tools numpy "opencv-python-headless>=4.14,<5"
}

models() { # модели поиска текста, умная заливка LaMa и «По объекту» SAM (Hugging Face) — для автотестов
  [ -f /opt/models/detector.onnx ] && [ -f /opt/models/lama/lama_fp32.onnx ] && [ -f /opt/models/sam2/onnx/vision_encoder.onnx_data ] && return 0
  local g; g="$(dirname "$0")/get_models.py"
  if [ ! -f "$g" ]; then
    g=$(mktemp -d)/get_models.py &&
    curl -fsSL --retry 3 -o "$g" https://raw.githubusercontent.com/Laserbiklb/Transbik/HEAD/tools/get_models.py || return 1
  fi
  python3 "$g" /opt/models --lama --sam
}

# pip — сначала (нужен Qt), остальное одновременно, чтобы уложиться в 5 минут
step "Python: aqtinstall, pillow, psd-tools, OpenCV" py
step "системные библиотеки (apt)" apt_libs &
step "Qt $QT_VER" qt &
step "ONNX Runtime $ORT_VER" ort &
step "модели поиска текста, LaMa и SAM" models &
wait

# переменные для сборки — в каждую новую оболочку
cat > /etc/profile.d/transbik.sh <<EOF
export TB_ORT_DIR=/opt/ort
export TRANSBIK_MODELS=/opt/models
export CMAKE_PREFIX_PATH=/opt/Qt/$QT_VER/gcc_64
EOF
echo "готово, журнал: $LOG"
exit 0
