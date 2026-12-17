# Hunspell: пределы времени на поиск вариантов исправления — в 4 раза больше.
# Hunspell меряет их по настоящим часам (250 мс на всё, 100 мс на каждый способ): на медленной или занятой машине
# варианты то находятся, то нет (у «НАЧЕНТСЯ» поиск идёт ~245 мс). Поиск у нас идёт в фоне — лучше дольше, но всегда.
# Запускается при скачивании Hunspell (PATCH_COMMAND) в папке его исходников.
set(f "src/hunspell/atypes.hxx")
file(READ "${f}" s)
string(REPLACE "#define TIMELIMIT_GLOBAL_MS std::chrono::milliseconds(250)" "#define TIMELIMIT_GLOBAL_MS std::chrono::milliseconds(1000)" s "${s}")
string(REPLACE "#define TIMELIMIT_SUGGESTION_MS std::chrono::milliseconds(100)" "#define TIMELIMIT_SUGGESTION_MS std::chrono::milliseconds(400)" s "${s}")
string(REPLACE "#define TIMELIMIT_MS std::chrono::milliseconds(50)" "#define TIMELIMIT_MS std::chrono::milliseconds(200)" s "${s}")
if(NOT s MATCHES "milliseconds\\(1000\\)" OR NOT s MATCHES "milliseconds\\(400\\)" OR NOT s MATCHES "milliseconds\\(200\\)")
    message(FATAL_ERROR "Hunspell: пределы времени не найдены в ${f} — версия поменялась, проверь tools/hunspell_patch.cmake")
endif()
file(WRITE "${f}" "${s}")
