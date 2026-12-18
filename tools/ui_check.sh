#!/bin/bash
# Проверка окна: запускает программу в каждом состоянии и падает, если в журнале есть предупреждение или ошибка.
set -e
T=${1:-/tmp/tbtest}; D="$(dirname "$0")"; fail=0
# Проверка ошибок в переводе — только словарём на компьютере (LanguageTool «не отвечает»): снимки одинаковые, без интернета
export TRANSBIK_DEV_LT_URL=http://127.0.0.1:9/v2/check
# Перевод моделью — пробная модель на своём компьютере (как LM Studio), см. tools/fake_model.py
python3 "$D/fake_model.py" 18734 >/dev/null 2>&1 & FAKE=$!; trap 'kill $FAKE 2>/dev/null' EXIT; sleep 0.5
for a in none open undo picker nopics chapter zoom tab full parked settings settings-view translate translate-warn translate-table translate-spell translate-model translate-find settings-translate settings-clean settings-comfy settings-output settings-chapter new-chapter; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_$a.png" $a "$T/home" 2200)
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
  [ -s "$T/shot_$a.png" ] || { echo "нет снимка: $a"; fail=1; }
done
# Окно «Новая глава»: выбор форматов и предела веса, запоминание, следующая новая глава, «Отмена»
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_newchapter-check.png" new-chapter-check "$T/home" 15000)
echo "$out" | grep -q "new-chapter-ok" || { echo "СБОЙ: окно «Новая глава»"; echo "$out" | grep "new-chapter" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
# «Собрать zip»: снимок меню у «Релиз» с подменю форматов; zip JPG, «Релиз и zip»; zip читается сторонней читалкой
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_zip-menu.png" zip-menu "$T/home" 40000)
echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: zip-menu"; fail=1; }
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_zip-check.png" zip-check "$T/home" 120000)
echo "$out" | grep -q "zip-ok" || { echo "СБОЙ: «Собрать zip»"; echo "$out" | grep "zip-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
python3 -c '
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None
assert z.namelist() == [f"{i}.jpg" for i in range(1, 13)], z.namelist()
' "$T/Комиксы/Глава 12 · Дождь/Transbik/Готово/Глава 12 · Дождь (JPG).zip" || { echo "СБОЙ: zip главы не читается"; fail=1; }
# Шаг «Перевод»: части, вставка, правка, отмена, «съехал», запись и открытие заново
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_trcheck.png" translate-check "$T/home" 4000)
echo "$out" | grep -q "translate-ok" || { echo "СБОЙ: проверка шага «Перевод»"; echo "$out" | grep "translate-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
# Перевод моделью: перевод, повтор пропущенного номера, Ctrl+Z одним шагом, «Отменить вставку», ошибки, «Стоп»
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_modelcheck.png" translate-model-check "$T/home" 8000)
echo "$out" | grep -q "model-ok" || { echo "СБОЙ: перевод моделью"; echo "$out" | grep "model-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
# «Найти и заменить»: поиск, замена, «Заменить всё» одним шагом, в оригинале — только искать, «Эта страница», регистр
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_findcheck.png" translate-find-check "$T/home" 3000)
echo "$out" | grep -q "findrep-ok" || { echo "СБОЙ: «Найти и заменить»"; echo "$out" | grep "find-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
# Ошибки в переводе: найдена, исправление вариантом и Ctrl+Z, «Пропустить везде», выключение
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_spellcheck.png" translate-spell-check "$T/home" 6000)
echo "$out" | grep -q "spell-ok" || { echo "СБОЙ: проверка ошибок в переводе"; echo "$out" | grep "spell-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
# Шаг «Результат»: «Старт», Ctrl+Z / Ctrl+Y одним шагом, устаревшая страница, «Перерисовать», «Стереть заново»; снимки как в макетах
# (без умной заливки LaMa и без ComfyUI в папке проверки: фразы поверх рисунка ждут чистки)
rm -rf "$T/home/models/lama" "$T/home/comfy" "$T/home/models/qwen" "$T/home/libs"
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_resultcheck.png" result-check "$T/home" 150000)
echo "$out" | grep -q "result-ok" || { echo "СБОЙ: шаг «Результат»"; echo "$out" | grep "result-check" | tail -5; fail=1; }
# PSD с «Оригиналом» скрытым слоем (форматы главы): самый нижний слой «Оригинал», выключен
python3 -c '
import sys
from psd_tools import PSDImage
p = PSDImage.open(sys.argv[1]); l = list(p)
assert l[0].name == "Оригинал" and not l[0].visible, [(x.name, x.visible) for x in l]
assert l[1].name == "Чистая страница" and l[1].visible
' "$T/Комиксы/Глава 12 · Дождь/Transbik/Готово/3.psd" || { echo "СБОЙ: в PSD нет «Оригинала» скрытым слоем"; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
for a in result:40000 result-running:6800 result-messages:40000; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_${a%%:*}.png" ${a%%:*} "$T/home" ${a##*:})
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: ${a%%:*}"; fail=1; }
done
# Кисти шага «Результат» (без LaMa — по соседним точкам): «Стереть», «Вернуть оригинал», Ctrl+Z / Ctrl+Y, «Стереть заново»
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_brushcheck.png" brush-check "$T/home" 90000)
echo "$out" | grep -q "brush-ok" || { echo "СБОЙ: кисти шага «Результат»"; echo "$out" | grep "brush-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
for a in brush:40000 brush-erase:40000; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_${a%%:*}.png" ${a%%:*} "$T/home" ${a##*:})
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: ${a%%:*}"; fail=1; }
done
# «По объекту» (SAM): «Стереть» по рамке вокруг текста фразы 12 убирает буквы, контур пузыря цел
SAM="${TRANSBIK_MODELS:-/opt/models}/sam2"
if [ -s "$SAM/onnx/vision_encoder.onnx_data" ]; then
  python3 "$D/make_test_data.py" "$T" >/dev/null
  mkdir -p "$T/home/models" && ln -sfn "$(readlink -f "$SAM")" "$T/home/models/sam2"
  out=$("$D/shot.sh" "$T/shot_brushobject.png" brush-object "$T/home" 90000)
  rm -f "$T/home/models/sam2"
  echo "$out" | grep -q "object-ok" || { echo "СБОЙ: «По объекту»"; echo "$out" | grep "brush-check" | tail -5; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
else
  echo "пропущено: «По объекту» — нет модели $SAM"
fi
# Qwen через поддельный ComfyUI (tools/fake_comfy.py): «Старт», общие листы, запомненные куски; снимок посреди работы;
# ComfyUI не принял задание
CLOG="$T/comfy.log"
# Ещё: перед Qwen модель в LM Studio выгружается (поддельная LM Studio — tools/fake_model.py); qwen-warm — Qwen
# загружается заранее (задание 2 шага, 512), внизу «Qwen уже загружен»; qwen-warm-stop — «Старт» прерывает прогрев;
# qwen-close — закрыли программу посреди Qwen: задание в ComfyUI прервано
MLOG="$T/lm.log"
for c in "qwen-check:200000:2:ok" "qwen-running:32000:14:ok" "qwen-reject:90000:2:reject" "qwen-warm:200000:2:ok" "qwen-warm-stop:200000:2:warmslow" "qwen-close:60000:14:ok"; do
  IFS=: read -r a ms sec mode <<< "$c"
  : > "$CLOG"; : > "$MLOG"
  python3 "$D/fake_comfy.py" 18736 "$CLOG" "$sec" "$mode" & FC=$!
  python3 "$D/fake_model.py" 18738 "$MLOG" & FM=$!; sleep 0.7
  python3 "$D/make_test_data.py" "$T" >/dev/null
  rm -rf "$T/home/data/cache/qwen"
  out=$(TRANSBIK_DEV_COMFY_URL=http://127.0.0.1:18736 TRANSBIK_DEV_COMFY_LOG="$CLOG" TRANSBIK_DEV_MODEL_URL=http://127.0.0.1:18738/v1 \
        "$D/shot.sh" "$T/shot_$a.png" $a "$T/home" $ms)
  kill $FC $FM 2>/dev/null; wait $FC $FM 2>/dev/null || true
  if [ "$a" != qwen-running ]; then
    echo "$out" | grep -q "qwen-ok" || { echo "СБОЙ: $a"; echo "$out" | grep "qwen-check" | tail -5; fail=1; }
  fi
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
  [ $a = qwen-reject ] || grep -q "ВЫГРУЖЕНА qwen3-14b" "$MLOG" || { echo "СБОЙ: $a — модель в LM Studio не выгружена"; fail=1; }
  grep -q "ВЫГРУЖЕНА nomic-embed" "$MLOG" && { echo "СБОЙ: $a — выгружена модель для поиска (embedding)"; fail=1; }
  case $a in
    qwen-warm) grep -q "ЗАДАНИЕ шагов 2 размер 512" "$CLOG" || { echo "СБОЙ: $a — прогрева не было"; fail=1; } ;;
    qwen-warm-stop) grep -q "ПРЕРВАТЬ" "$CLOG" || { echo "СБОЙ: $a — «Старт» не прервал прогрев"; fail=1; } ;;
    qwen-close) grep -q "ПРЕРВАТЬ" "$CLOG" || { echo "СБОЙ: $a — задание Qwen не прервано при закрытии"; fail=1; } ;;
    qwen-check) grep -q "шагов 2 размер 512" "$CLOG" && { echo "СБОЙ: $a — прогрев, когда «Старт» уже нажат"; fail=1; } ;;
  esac
done
# Qwen выбран, а ComfyUI нет: окно «Для Qwen нужен ComfyUI» (RTX 16 ГБ) и «Qwen считается только на NVIDIA» (нет NVIDIA)
for c in "qwen-ask:NVIDIA GeForce RTX 4080,581.29,16384" "qwen-nvidia:"; do
  a=${c%%:*}; nv=${c#*:}
  python3 "$D/make_test_data.py" "$T" >/dev/null
  rm -rf "$T/home/comfy" "$T/home/models/qwen" "$T/home/models/lama" "$T/home/libs"
  out=$(TRANSBIK_DEV_NVIDIA="$nv" "$D/shot.sh" "$T/shot_$a.png" $a "$T/home" 4000)
  echo "$out" | grep -E "qwen-check: не прошло" && { echo "СБОЙ: $a"; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
done
# Настройки «ComfyUI и Qwen»: «Взять модели у другого ComfyUI…» (папка с разреженными моделями «Стандарт»), «Свой
# workflow…» (годный, обычный не-API, чужой, битый), «Указать свою модель…» (жёсткая ссылка, выбрана, «Убрать»);
# снимок своего окна выбора файла модели
OWN="$T/own"; rm -rf "$OWN"
mkdir -p "$OWN/empty" "$OWN/Старые модели" "$OWN/OtherComfy/models/diffusion_models" "$OWN/OtherComfy/models/text_encoders" "$OWN/OtherComfy/models/vae"
touch "$OWN/OtherComfy/main.py"
truncate -s 7256783064 "$OWN/OtherComfy/models/diffusion_models/qwen_image_2.1_int8_convrot.safetensors"
truncate -s 9350798360 "$OWN/OtherComfy/models/text_encoders/qwen3vl_8b_int8_convrot.safetensors"
truncate -s 675509688 "$OWN/OtherComfy/models/vae/qwen_image_2.1_vae_bf16.safetensors"
truncate -s 6012345678 "$OWN/my_qwen_q6.gguf"; truncate -s 12345678901 "$OWN/qwen_image_2.1_fp8_mix.safetensors"
echo '{"last_node_id": 2, "nodes": [], "links": []}' > "$OWN/ui_workflow.json"
echo '{"3": {"class_type": "KSampler", "inputs": {"seed": 1}}}' > "$OWN/other_api.json"
echo '{"1": ' > "$OWN/broken.json"
echo '{"1": {"class_type": "LoadImageFromFolderByIndex", "inputs": {"folder": "", "index": 0}}, "50": {"class_type": "SaveImageToFolder", "inputs": {"folder": "", "subfolder": "clean"}}}' > "$OWN/my_qwen_api.json"
for a in settings-comfy-own settings-comfy-pick; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  rm -rf "$T/home/comfy" "$T/home/models/qwen" "$T/home/libs" "$T/home/data/qwen_api.json"
  out=$(HOME="$OWN/empty" TRANSBIK_DEV_OWNDIR="$OWN" TRANSBIK_DEV_NVIDIA="NVIDIA GeForce RTX 4080,581.29,16384" "$D/shot.sh" "$T/shot_$a.png" $a "$T/home" 5000)
  echo "$out" | grep -E "comfy-set: не прошло" && { echo "СБОЙ: $a"; fail=1; }
  [ $a = settings-comfy-own ] && { echo "$out" | grep -q "comfy-ok" || { echo "СБОЙ: $a — проверка не дошла до конца"; fail=1; }; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
done
rm -rf "$OWN" "$T/home/models/qwen" "$T/home/data/qwen_api.json"
# Установка ComfyUI и модели Qwen целиком: настоящий архив ComfyUI (TRANSBIK_COMFY_ARCHIVE, по умолчанию
# /tmp/xdl/ComfyUI_windows_portable_nvidia.7z) — со своего сервера, распаковка 7-Zip, модели «Стандарт» — у «другого
# ComfyUI» (разреженные файлы того же размера, жёсткие ссылки); «Старт» идёт сразу, фраза поверх рисунка ждёт
ARC=${TRANSBIK_COMFY_ARCHIVE:-/tmp/xdl/ComfyUI_windows_portable_nvidia.7z}
if [ -s "$ARC" ] && command -v 7z >/dev/null; then
  GH="$T/ghsrv/comfyanonymous/ComfyUI/releases/download/v0.49.0"; FH="$T/fakehome"
  rm -rf "$T/ghsrv" "$FH"; mkdir -p "$GH" "$FH/ComfyUI/models/unet" "$FH/ComfyUI/models/clip" "$FH/ComfyUI/models/vae"
  ln -sf "$(readlink -f "$ARC")" "$GH/ComfyUI_windows_portable_nvidia.7z"; touch "$FH/ComfyUI/main.py"
  truncate -s 7256783064 "$FH/ComfyUI/models/unet/qwen_image_2.1_int8_convrot.safetensors"
  truncate -s 9350798360 "$FH/ComfyUI/models/clip/qwen3vl_8b_int8_convrot.safetensors"
  truncate -s 675509688 "$FH/ComfyUI/models/vae/qwen_image_2.1_vae_bf16.safetensors"
  python3 "$D/model_server.py" 18737 "$T/ghsrv" 50 & GS=$!; sleep 0.5
  python3 "$D/make_test_data.py" "$T" >/dev/null
  rm -rf "$T/home/comfy" "$T/home/models/qwen" "$T/home/models/lama" "$T/home/libs"
  out=$(HOME="$FH" TRANSBIK_DEV_NVIDIA="NVIDIA GeForce RTX 4080,581.29,16384" TRANSBIK_DEV_GITHUB=http://127.0.0.1:18737 TRANSBIK_DEV_7Z=7z \
        "$D/shot.sh" "$T/shot_qwen-install.png" qwen-install "$T/home" 600000)
  kill $GS 2>/dev/null; wait $GS 2>/dev/null || true
  echo "$out" | grep -q "qwen-ok" || { echo "СБОЙ: установка ComfyUI и Qwen"; echo "$out" | grep "qwen-check" | tail -5; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  # снимок настроек «ComfyUI и Qwen» — поставленный ComfyUI, выбран «Стандарт» (макет SetComfy)
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$(TRANSBIK_DEV_NVIDIA="NVIDIA GeForce RTX 4080,581.29,16384" "$D/shot.sh" "$T/shot_settings-comfy-installed.png" settings-comfy "$T/home" 4000)
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  rm -rf "$T/home/comfy" "$T/home/models/qwen" "$T/home/libs" "$T/ghsrv" "$FH"
else
  echo "пропущено: установка ComfyUI — нет архива ComfyUI ($ARC) или 7-Zip"
fi
# Свой ComfyUI (настоящий, на процессоре — tools/get_comfy_cpu.sh): программа сама запускает его в фоне, граф Qwen
# принимается (без моделей — ошибка только про файлы моделей), при выходе ComfyUI закрывается
CPU_COMFY=${TRANSBIK_COMFY_CPU:-/tmp/xcomfy}
if [ -x "$CPU_COMFY/venv/bin/python" ] && [ -f "$CPU_COMFY/ComfyUI/main.py" ]; then
  python3 "$D/make_test_data.py" "$T" >/dev/null
  rm -rf "$T/home/data/cache/qwen"
  rm -rf "$T/home/comfy" "$T/home/models/qwen"
  mkdir -p "$T/home/comfy" && ln -sfn "$CPU_COMFY/ComfyUI" "$T/home/comfy/ComfyUI" && ln -sfn "$CPU_COMFY/venv" "$T/home/comfy/venv"
  # модель «Стандарт» — пустые файлы нужного размера: ComfyUI их найдёт, а прочитать не сможет
  Q="$T/home/models/qwen"; mkdir -p "$Q/diffusion_models" "$Q/text_encoders" "$Q/vae"
  truncate -s 7256783064 "$Q/diffusion_models/qwen_image_2.1_int8_convrot.safetensors"
  truncate -s 9350798360 "$Q/text_encoders/qwen3vl_8b_int8_convrot.safetensors"
  truncate -s 675509688 "$Q/vae/qwen_image_2.1_vae_bf16.safetensors"
  out=$(TRANSBIK_DEV_COMFY_CPU=1 "$D/shot.sh" "$T/shot_qwenown.png" qwen-own "$T/home" 120000)
  rm -rf "$T/home/comfy" "$T/home/models/qwen"
  echo "$out" | grep -q "qwen-ok" || { echo "СБОЙ: свой ComfyUI"; echo "$out" | grep "qwen-check" | tail -5; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  sleep 2
  pgrep -f "main.py --listen 127.0.0.1" >/dev/null && { echo "СБОЙ: ComfyUI не закрылся вместе с программой"; pkill -f "main.py --listen 127.0.0.1"; fail=1; }
else
  echo "пропущено: свой ComfyUI — нет ComfyUI на процессоре ($CPU_COMFY, tools/get_comfy_cpu.sh)"
fi
# Умная заливка LaMa в «Старт»: модели нет — «Старт» спрашивает, скачать ли (снимок окна)
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_lamaask.png" lama-ask "$T/home" 3000)
echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: lama-ask"; fail=1; }
LAMA="${TRANSBIK_MODELS:-/opt/models}/lama/lama_fp32.onnx"
if [ -s "$LAMA" ]; then
  # модель на месте: фразы поверх рисунка стёрты, страницы готовы
  python3 "$D/make_test_data.py" "$T" >/dev/null
  mkdir -p "$T/home/models/lama" && ln -sf "$(readlink -f "$LAMA")" "$T/home/models/lama/lama_fp32.onnx"
  out=$("$D/shot.sh" "$T/shot_lamacheck.png" lama-check "$T/home" 150000)
  echo "$out" | grep -q "lama-ok" || { echo "СБОЙ: «Старт» с умной заливкой LaMa"; echo "$out" | grep "lama-check" | tail -5; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  # «Скачать» посреди «Старт» (свой сервер вместо Hugging Face, 3 МБ/с): страницы доделываются, когда LaMa скачается
  rm -rf "$T/home/models/lama" "$T/srv"
  R="$T/srv/Carve/LaMa-ONNX/resolve/c3c0c9e468934d62e79c329e35d82dd09ff8c444"; mkdir -p "$R" && ln -sf "$(readlink -f "$LAMA")" "$R/lama_fp32.onnx"
  python3 "$D/model_server.py" 18735 "$T/srv" 3 & SRV=$!; sleep 0.5
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$(TRANSBIK_DEV_MODEL_HOSTS=http://127.0.0.1:18735 "$D/shot.sh" "$T/shot_lamadl.png" lama-download "$T/home" 240000)
  kill $SRV 2>/dev/null
  echo "$out" | grep -q "lama-ok" || { echo "СБОЙ: скачивание LaMa посреди «Старт»"; echo "$out" | grep "lama-check" | tail -5; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  rm -rf "$T/home/models/lama" "$T/srv"
else
  echo "пропущено: «Старт» с LaMa — нет модели $LAMA"
fi
# Движок страницы: показанное на экране совпадает с эталоном — одной картинкой и полосами (как у очень длинных страниц)
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_layers.png" layers-check "$T/home" 4500)
echo "$out" | grep -q "shown-ok" || { echo "СБОЙ: показ слоёв не совпал с эталоном"; echo "$out" | tail -3; fail=1; }
out=$(TRANSBIK_BAND_HEIGHT=400 "$D/shot.sh" "$T/shot_bands.png" layers-check "$T/home" 4500)
echo "$out" | grep -q "shown-ok" || { echo "СБОЙ: показ полосами не совпал с эталоном"; echo "$out" | tail -3; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
# Отдалённая страница: резкая и совпадает с качественным уменьшением эталона — одной картинкой и полосами
for band in 0 400; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$(TRANSBIK_BAND_HEIGHT=$band "$D/shot.sh" "$T/shot_sharp$band.png" sharp-check "$T/home" 5200)
  [ "$(echo "$out" | grep -c "sharp-ok")" = 2 ] || { echo "СБОЙ: отдалённая страница (полоса $band)"; echo "$out" | tail -3; fail=1; }
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
done
# Масштаб Windows 125%, 150%, 175%: страница ложится точка в точку — со скрытыми панелями и с панелями
for scale in 1.25 1.5 1.75; do
  for act in layers-check layers-check-panels; do
    python3 "$D/make_test_data.py" "$T" >/dev/null
    out=$(QT_SCALE_FACTOR=$scale "$D/shot.sh" "$T/shot_scale.png" $act "$T/home" 4500)
    echo "$out" | grep -q "shown-ok" || { echo "СБОЙ: масштаб экрана $scale, $act"; echo "$out" | tail -3; fail=1; }
    echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  done
  for act in sharp-check sharp-check-panels; do
    python3 "$D/make_test_data.py" "$T" >/dev/null
    out=$(QT_SCALE_FACTOR=$scale "$D/shot.sh" "$T/shot_scale.png" $act "$T/home" 5200)
    [ "$(echo "$out" | grep -c "sharp-ok")" = 2 ] || { echo "СБОЙ: масштаб экрана $scale, $act"; echo "$out" | tail -3; fail=1; }
    echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
  done
done
# PSD: файл со слоями читает сторонняя программа (psd-tools) — слои, режимы, маски, группы, точки, готовая картинка
rm -rf "$T/psd"
TRANSBIK_PSD_DUMP="$T/psd" QT_QPA_PLATFORM=offscreen "$D/../build/test_engine" psdWrite >/dev/null 2>&1 || { echo "СБОЙ: автотест PSD"; fail=1; }
python3 "$D/psd_check.py" "$T/psd" | tail -1 | grep -q "psd-ok" || { echo "СБОЙ: PSD не прошёл сверку читалкой"; python3 "$D/psd_check.py" "$T/psd" | tail -5; fail=1; }
# Окна запоминают размер и место: окно настроек после 1440×900 открывается таким же
"$D/shot.sh" "$T/shot_keep.png" settings-keep "$T/home" 1500 >/dev/null
python3 - "$T" <<'PY' || fail=1
import json, sys
from PIL import Image
T = sys.argv[1]
s = json.load(open(f"{T}/home/data/settings.json"))
assert Image.open(f"{T}/shot_keep.png").size == (1440, 900), "окно настроек не запомнило размер"
for k in ("window/rect", "settingsWindow/rect"):
    assert isinstance(s.get(k), list) and len(s[k]) == 4, f"{k} не записан: {s.get(k)}"
PY
python3 "$D/make_test_data.py" "$T" >/dev/null
[ $fail = 0 ] && echo "окно: все состояния без предупреждений"
exit $fail
