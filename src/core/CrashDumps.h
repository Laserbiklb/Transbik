#pragma once
// При вылете программа сохраняет файл с данными о сбое (дамп) в data/crashes.
// Хранятся 5 последних. Дампы попадают в «Отчёт об ошибке».
namespace CrashDumps {
void install();
void pruneOld(int keep = 5);
}
