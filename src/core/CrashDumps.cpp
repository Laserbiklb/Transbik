#include "CrashDumps.h"
#include "Paths.h"
#include <QDir>
#include <QFile>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dbghelp.h>

namespace {
wchar_t g_dir[MAX_PATH] = {0};

LONG WINAPI onCrash(EXCEPTION_POINTERS *info) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\crash-%04d%02d%02d-%02d%02d%02d.dmp", g_dir,
               t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), info, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
                          &mei, nullptr, nullptr);
        CloseHandle(file);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
}
#endif

namespace CrashDumps {
void pruneOld(int keep) {
    QDir dir(Paths::crashesDir());
    const auto dumps = dir.entryInfoList({QStringLiteral("*.dmp")}, QDir::Files, QDir::Name | QDir::Reversed);
    for (int i = keep; i < dumps.size(); ++i)
        QFile::remove(dumps[i].absoluteFilePath());
}

void install() {
    pruneOld();
#ifdef Q_OS_WIN
    const std::wstring d = QDir::toNativeSeparators(Paths::crashesDir()).toStdWString();
    wcsncpy_s(g_dir, d.c_str(), _TRUNCATE);
    SetUnhandledExceptionFilter(onCrash);
#endif
}
}
