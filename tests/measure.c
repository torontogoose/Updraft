#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include "app.h"
int wmain(int argc, WCHAR **argv)
{
    if (argc < 4) return 2;
    FILE *o = _wfopen(argv[3], L"w");
    WCHAR cmd[1024];
    _snwprintf(cmd, 1024, L"\"%ls\" --tray --config \"%ls\"", argv[1], argv[2]);
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si); PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 1;
    Sleep(8000);
    FILETIME c, e, k0, u0, k1, u1;
    GetProcessTimes(pi.hProcess, &c, &e, &k0, &u0);
    Sleep(60000);
    GetProcessTimes(pi.hProcess, &c, &e, &k1, &u1);
    ULONGLONG t0 = ((ULONGLONG)k0.dwHighDateTime << 32 | k0.dwLowDateTime) + ((ULONGLONG)u0.dwHighDateTime << 32 | u0.dwLowDateTime);
    ULONGLONG t1 = ((ULONGLONG)k1.dwHighDateTime << 32 | k1.dwLowDateTime) + ((ULONGLONG)u1.dwHighDateTime << 32 | u1.dwLowDateTime);
    PROCESS_MEMORY_COUNTERS_EX m; ZeroMemory(&m, sizeof(m)); m.cb = sizeof(m);
    GetProcessMemoryInfo(pi.hProcess, (PROCESS_MEMORY_COUNTERS *)&m, sizeof(m));
    fprintf(o, "cpu_ms_per_minute=%.1f\nprivate_kb=%llu\nworking_set_kb=%llu\n", (t1 - t0) / 10000.0,
            (unsigned long long)m.PrivateUsage / 1024, (unsigned long long)m.WorkingSetSize / 1024);
    HWND w = FindWindowW(CL_MAIN_CLASS, NULL);
    if (w) PostMessageW(w, WM_APP_EXIT, 0, 0);
    WaitForSingleObject(pi.hProcess, 8000);
    fclose(o);
    return 0;
}
