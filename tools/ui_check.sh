#!/bin/bash
# Проверка окна: запускает программу в каждом состоянии и падает, если в журнале есть предупреждение или ошибка.
set -e
T=${1:-/tmp/tbtest}; D="$(dirname "$0")"; fail=0
for a in none open undo picker nopics chapter zoom tab full settings settings-view; do
  python3 "$D/make_test_data.py" "$T" >/dev/null
  out=$("$D/shot.sh" "$T/shot_$a.png" $a "$T/home" 2200)
  echo "$out" | grep -E "\[(warn|error|fatal)\]" && { echo "СБОЙ: $a"; fail=1; }
  [ -s "$T/shot_$a.png" ] || { echo "нет снимка: $a"; fail=1; }
done
python3 "$D/make_test_data.py" "$T" >/dev/null
[ $fail = 0 ] && echo "окно: все состояния без предупреждений"
exit $fail
