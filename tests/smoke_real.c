/* Smoke test of the real build (no cooler attached): start, open windows, rescan, exit. */
#include <windows.h>
#include <stdio.h>
#include "app.h"
#include "resource.h"
static FILE *o;
static LRESULT SM(HWND w, UINT m, WPARAM wp, LPARAM lp) { DWORD_PTR r = 0; if (!SendMessageTimeoutW(w, m, wp, lp, SMTO_ABORTIFHUNG, 15000, &r)) fprintf(o, "FAIL no answer to 0x%X\n", m); return (LRESULT)r; }
static HWND waitw(const WCHAR *c) { for (int i = 0; i < 200; i++) { HWND w = FindWindowW(c, NULL); if (w) return w; Sleep(100); } return NULL; }
int wmain(int argc, WCHAR **argv)
{
    if (argc < 4) return 2;
    o = _wfopen(argv[3], L"w");
    WCHAR cmd[1024];
    _snwprintf(cmd, 1024, L"\"%ls\" --config \"%ls\"", argv[1], argv[2]);
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si); PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { fprintf(o, "FAIL launch\n"); return 1; }
    HWND main = waitw(CL_MAIN_CLASS), ui = waitw(CL_UI_CLASS);
    fprintf(o, "%s main window\n%s settings window\n", main ? "PASS" : "FAIL", ui ? "PASS" : "FAIL");
    fflush(o);
    Sleep(4000); /* screenshot taken by the host now */
    if (ui) SM(GetDlgItem(ui, IDC_MODE_CURVE), BM_CLICK, 0, 0);
    Sleep(2500);
    if (ui) SM(GetDlgItem(ui, IDC_DIAG), BM_CLICK, 0, 0);
    HWND dg = waitw(CL_DIAG_CLASS);
    fprintf(o, "%s diagnostics window\n", dg ? "PASS" : "FAIL");
    if (dg) {
        SM(GetDlgItem(dg, IDC_DIAG_RESCAN), BM_CLICK, 0, 0);
        Sleep(1500);
        static WCHAR t[20000]; t[0] = 0;
        SM(GetDlgItem(dg, IDC_DIAG_TEXT), WM_GETTEXT, 20000, (LPARAM)t);
        char a[20000]; WideCharToMultiByte(CP_UTF8, 0, t, -1, a, sizeof(a), NULL, NULL);
        fprintf(o, "---- diagnostics text ----\n%s\n--------------------------\n", a);
    }
    fflush(o);
    Sleep(4000); /* second screenshot */
    for (int i = 0; i < 3; i++) { SM(main, WM_POWERBROADCAST, PBT_APMSUSPEND, 0); SM(main, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0); }
    fprintf(o, "%s survives sleep/wake without a cooler\n", WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT ? "PASS" : "FAIL");
    PostMessageW(main, WM_APP_EXIT, 0, 0);
    DWORD w = WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 99; GetExitCodeProcess(pi.hProcess, &code);
    fprintf(o, "%s clean exit (code %lu)\n", (w == WAIT_OBJECT_0 && code == 0) ? "PASS" : "FAIL", code);
    fclose(o);
    return 0;
}
