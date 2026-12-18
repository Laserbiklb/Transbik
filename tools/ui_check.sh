#!/bin/bash
# Проверка окна: запускает программу в каждом состоянии и падает, если в журнале есть предупреждение или ошибка.
set -e
T=${1:-/tmp/tbtest}; D="$(dirname "$0")"; fail=0
# Проверка ошибок в переводе — только словарём на компьютере (LanguageTool «не отвечает»): снимки одинаковые, без интернета
export TRANSBIK_DEV_LT_URL=http://127.0.0.1:9/v2/check
# Перевод моделью — пробная модель на своём компьютере (как LM Studio), см. tools/fake_model.py
python3 "$D/fake_model.py" 18734 >/dev/null 2>&1 & FAKE=$!; trap 'kill $FAKE 2>/dev/null' EXIT; sleep 0.5
for a in none open undo picker nopics chapter zoom tab full parked settings settings-view translate translate-warn translate-table translate-spell translate-model translate-find settings-translate; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_$a.png" $a "$T/home" 2200)
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
  [ -s "$T/shot_$a.png" ] || { echo "нет снимка: $a"; fail=1; }
done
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
python3 "$D/make_test_data.py" "$T" >/dev/null
out=$("$D/shot.sh" "$T/shot_resultcheck.png" result-check "$T/home" 50000)
echo "$out" | grep -q "result-ok" || { echo "СБОЙ: шаг «Результат»"; echo "$out" | grep "result-check" | tail -5; fail=1; }
echo "$out" | grep -E "\[(warn|error|fatal)\]" && fail=1
for a in result:40000 result-running:6800 result-messages:40000; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_${a%%:*}.png" ${a%%:*} "$T/home" ${a##*:})
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: ${a%%:*}"; fail=1; }
done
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
