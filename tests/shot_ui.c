/* Opens the settings window of the mock build for screenshots. args: exe cfg mode(0..4) */
#include <windows.h>
#include <stdio.h>
#include "app.h"
#include "resource.h"
static HWND waitw(const WCHAR *c) { for (int i = 0; i < 200; i++) { HWND w = FindWindowW(c, NULL); if (w) return w; Sleep(100); } return NULL; }
int wmain(int argc, WCHAR **argv)
{
    if (argc < 4) return 2;
    WCHAR cmd[1024];
    _snwprintf(cmd, 1024, L"\"%ls\" --config \"%ls\"", argv[1], argv[2]);
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si); PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 1;
    HWND main = waitw(CL_MAIN_CLASS), ui = waitw(CL_UI_CLASS);
    if (!ui) return 1;
    SetWindowPos(ui, NULL, 20, 20, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    int mode = _wtoi(argv[3]);
    DWORD_PTR r;
    SendMessageTimeoutW(GetDlgItem(ui, IDC_MODE_LOW + mode), BM_CLICK, 0, 0, SMTO_ABORTIFHUNG, 5000, &r);
    RedrawWindow(ui, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Sleep(argc > 4 ? (DWORD)_wtoi(argv[4]) : 9000);
    PostMessageW(main, WM_APP_EXIT, 0, 0);
    WaitForSingleObject(pi.hProcess, 8000);
    return 0;
}
