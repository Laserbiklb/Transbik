# Transbik 2

Программа для перевода комиксов. Windows 10 и 11, C++ и Qt 6.11; всё на экране рисует видеокарта.
План — документ «Transbik 2 — план переноса», внешний вид — «Transbik 2 — макет».

Проверки у себя (Linux):

    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/opt/Qt/6.11.3/gcc_64 -DTRANSBIK_DEV=ON
    cmake --build build && ctest --test-dir build     # автотесты ядра
    tools/ui_check.sh                                  # окно во всех состояниях, без предупреждений
    python3 tools/compare.py <экран макета> <снимок> <итог>   # сверка с макетом по картинкам

Шрифт Inter — SIL Open Font License (assets/fonts/Inter-LICENSE.txt).
