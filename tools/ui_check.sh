#!/bin/bash
# Проверка окна: запускает программу в каждом состоянии и падает, если в журнале есть предупреждение или ошибка.
set -e
T=${1:-/tmp/tbtest}; D="$(dirname "$0")"; fail=0
for a in none open undo picker nopics chapter zoom tab full parked settings settings-view; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_$a.png" $a "$T/home" 2200)
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
  [ -s "$T/shot_$a.png" ] || { echo "нет снимка: $a"; fail=1; }
done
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
