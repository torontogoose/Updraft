#include "autostart.h"

#include <sddl.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define TASK_NAME     L"Updraft"
#define LEGACY_TASK   L"CoolerLite"
#define RUN_KEY       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE     L"Updraft"
#define LEGACY_RUN    L"CoolerLite"
#define APP_KEY       L"Software\\Updraft"
#define TASK_TREE     L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\TaskCache\\Tree\\"
#define LEGACY_CLASS  L"CoolerLite.Controller"
#define MAIN_CLASS    L"Updraft.Controller"
#define WM_EXIT_MSG   (WM_APP + 3) /* WM_APP_EXIT in both the old and the new app */

bool process_elevated(void)
{
    HANDLE tok;
    TOKEN_ELEVATION el;
    DWORD n = 0;
    bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        if (GetTokenInformation(tok, TokenElevation, &el, sizeof(el), &n))
            r = el.TokenIsElevated != 0;
        CloseHandle(tok);
    }
    return r;
}

static bool exe_path(WCHAR *buf, DWORD cap)
{
    DWORD n = GetModuleFileNameW(NULL, buf, cap);
    return n > 0 && n < cap;
}

/* ------------------------------------------------------------ registry */

bool app_reg_get_str(const WCHAR *name, WCHAR *out, DWORD cap)
{
    DWORD bytes = cap * sizeof(WCHAR), type = 0;
    HKEY k;
    out[0] = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return false;
    LSTATUS st = RegQueryValueExW(k, name, NULL, &type, (BYTE *)out, &bytes);
    RegCloseKey(k);
    if (st != ERROR_SUCCESS || type != REG_SZ || bytes < sizeof(WCHAR)) {
        out[0] = 0;
        return false;
    }
    out[cap - 1] = 0;
    if (bytes / sizeof(WCHAR) < cap)
        out[bytes / sizeof(WCHAR)] = 0;
    return true;
}

void app_reg_set_str(const WCHAR *name, const WCHAR *val)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;
    if (val)
        RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(WCHAR)));
    else
        RegDeleteValueW(k, name);
    RegCloseKey(k);
}

/* What this user's task was set up with: the exe it runs and whether its logon trigger is on. */
static void record_task(const WCHAR *exe, bool logon)
{
    app_reg_set_str(L"TaskExe", exe);
    app_reg_set_str(L"StartWithWindows", exe ? (logon ? L"1" : L"0") : NULL);
}

static bool recorded_logon(void)
{
    WCHAR v[8];
    return app_reg_get_str(L"StartWithWindows", v, 8) && v[0] == L'1';
}

/* --------------------------------------------------------- system tools */

/* Runs a system tool hidden and returns its exit code (or -1). */
static int run_hidden(const WCHAR *tool, const WCHAR *args)
{
    WCHAR sys[MAX_PATH], app[MAX_PATH + 32], cmd[MAX_PATH * 3];
    if (!GetSystemDirectoryW(sys, MAX_PATH))
        return -1;
    _snwprintf(app, MAX_PATH + 32, L"%ls\\%ls", sys, tool);
    app[MAX_PATH + 31] = 0;
    _snwprintf(cmd, MAX_PATH * 3, L"%ls %ls", tool, args);
    cmd[MAX_PATH * 3 - 1] = 0;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(app, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return -1;
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

static bool task_exists_named(const WCHAR *name)
{
    WCHAR key[200], args[120];
    _snwprintf(key, 200, L"%ls%ls", TASK_TREE, name);
    key[199] = 0;
    HKEY k;
    LSTATUS st = RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ | KEY_WOW64_64KEY, &k);
    if (st == ERROR_SUCCESS) {
        RegCloseKey(k);
        return true;
    }
    if (st == ERROR_FILE_NOT_FOUND)
        return false;
    /* task cache not readable without admin rights: ask Task Scheduler itself */
    _snwprintf(args, 120, L"/Query /TN \"%ls\"", name);
    args[119] = 0;
    return run_hidden(L"schtasks.exe", args) == 0;
}

static bool task_delete_named(const WCHAR *name)
{
    if (!task_exists_named(name))
        return true;
    WCHAR args[120];
    _snwprintf(args, 120, L"/Delete /TN \"%ls\" /F", name);
    args[119] = 0;
    run_hidden(L"schtasks.exe", args);
    return !task_exists_named(name);
}

bool legacy_task_exists(void) { return task_exists_named(LEGACY_TASK); }

/* ------------------------------------------------------------- Run key */

static bool runkey_exists(const WCHAR *value)
{
    HKEY k;
    bool r = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        r = RegQueryValueExW(k, value, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    return r;
}

static bool runkey_set(const WCHAR *value, bool enable)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
        return false;
    LSTATUS st;
    if (enable) {
        WCHAR exe[MAX_PATH], cmd[MAX_PATH + 16];
        if (!exe_path(exe, MAX_PATH)) {
            RegCloseKey(k);
            return false;
        }
        _snwprintf(cmd, MAX_PATH + 16, L"\"%ls\" --tray", exe);
        cmd[MAX_PATH + 15] = 0;
        st = RegSetValueExW(k, value, 0, REG_SZ, (const BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(WCHAR)));
    } else {
        st = RegDeleteValueW(k, value);
        if (st == ERROR_FILE_NOT_FOUND)
            st = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return st == ERROR_SUCCESS;
}

void autostart_refresh_runkey(void)
{
    if (runkey_exists(RUN_VALUE))
        runkey_set(RUN_VALUE, true);
}

/* ------------------------------------------------------------ the task */

static void xml_escape(const WCHAR *in, WCHAR *out, size_t cap)
{
    size_t o = 0;
    for (; *in && o + 7 < cap; in++) {
        const WCHAR *rep = NULL;
        switch (*in) {
        case L'&': rep = L"&amp;"; break;
        case L'<': rep = L"&lt;"; break;
        case L'>': rep = L"&gt;"; break;
        case L'"': rep = L"&quot;"; break;
        case L'\'': rep = L"&apos;"; break;
        default: break;
        }
        if (rep) {
            while (*rep) out[o++] = *rep++;
        } else {
            out[o++] = *in;
        }
    }
    out[o] = 0;
}

static bool current_user_sid(WCHAR *out, size_t cap)
{
    HANDLE tok;
    BYTE buf[256];
    DWORD n = 0;
    bool ok = false;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        return false;
    if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &n)) {
        LPWSTR s = NULL;
        if (ConvertSidToStringSidW(((TOKEN_USER *)buf)->User.Sid, &s)) {
            if (wcslen(s) < cap) {
                wcscpy(out, s);
                ok = true;
            }
            LocalFree(s);
        }
    }
    CloseHandle(tok);
    return ok;
}

/* "S-1-5-21-..." and nothing else (it goes into XML and SDDL) */
static bool valid_sid(const WCHAR *s)
{
    if (!s || wcsncmp(s, L"S-1-", 4) != 0 || wcslen(s) > 180)
        return false;
    for (const WCHAR *p = s; *p; p++)
        if (!(*p == L'S' || *p == L'-' || (*p >= L'0' && *p <= L'9')))
            return false;
    PSID sid = NULL;
    if (!ConvertStringSidToSidW(s, &sid))
        return false;
    LocalFree(sid);
    return true;
}

/* Builds the task definition (UTF-16 with BOM) in xml[]; returns its length in WCHARs or 0. */
static int task_xml(WCHAR *xml, int cap, const WCHAR *sid, const WCHAR *exe_x, bool logon, bool with_sd)
{
    WCHAR sd[300] = L"";
    if (with_sd) /* admins + SYSTEM: full; the user: read + run (not change) */
        _snwprintf(sd, 300, L"<SecurityDescriptor>D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;GRGX;;;%ls)</SecurityDescriptor>", sid);
    sd[299] = 0;
    int n = _snwprintf(xml, (size_t)cap,
        L"\xFEFF<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <RegistrationInfo>%ls<Description>Runs Updraft (laptop cooler control) with administrator rights "
        L"without a prompt, and at sign-in when Start with Windows is on.</Description></RegistrationInfo>\r\n"
        L"  <Triggers><LogonTrigger><Enabled>%ls</Enabled><UserId>%ls</UserId></LogonTrigger></Triggers>\r\n"
        L"  <Principals><Principal id=\"Author\"><UserId>%ls</UserId><LogonType>InteractiveToken</LogonType>"
        L"<RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <AllowHardTerminate>true</AllowHardTerminate>\r\n"
        L"    <StartWhenAvailable>false</StartWhenAvailable>\r\n"
        L"    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
        L"    <IdleSettings><StopOnIdleEnd>false</StopOnIdleEnd><RestartOnIdle>false</RestartOnIdle></IdleSettings>\r\n"
        L"    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"    <Hidden>false</Hidden>\r\n"
        L"    <RunOnlyIfIdle>false</RunOnlyIfIdle>\r\n"
        L"    <WakeToRun>false</WakeToRun>\r\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
        L"    <Priority>5</Priority>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\"><Exec><Command>%ls</Command><Arguments>--tray --from-task</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n",
        sd, logon ? L"true" : L"false", sid, sid, exe_x);
    return (n <= 0 || n >= cap) ? 0 : n;
}

/* Registers the definition through schtasks /XML without letting anything else change the
 * file in between: it is created fresh (unguessable name) in Windows\Temp, where files an
 * administrator creates can't be changed by normal programs, then read back and compared
 * while a handle that refuses writers and deletion keeps it locked until schtasks is done.
 * (Never a file another program could swap: this runs with administrator rights.) */
static bool register_xml(const WCHAR *xml, int n)
{
    WCHAR dir[MAX_PATH], path[MAX_PATH + 64], args[MAX_PATH + 160];
    UINT d = GetSystemWindowsDirectoryW(dir, MAX_PATH);
    if (d == 0 || d >= MAX_PATH - 8)
        return false;
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    _snwprintf(path, MAX_PATH + 64, L"%ls\\Temp\\Updraft_task_%lu_%llx.xml", dir, GetCurrentProcessId(),
               (unsigned long long)qpc.QuadPart);
    path[MAX_PATH + 63] = 0;
    DWORD bytes = (DWORD)n * sizeof(WCHAR), io = 0;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    BOOL ok = WriteFile(f, xml, bytes, &io, NULL) && io == bytes;
    CloseHandle(f);
    bool r = false;
    HANDLE lock = ok ? CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
    if (lock != INVALID_HANDLE_VALUE) {
        static WCHAR back[8192];
        LARGE_INTEGER size;
        if (GetFileSizeEx(lock, &size) && size.QuadPart == (LONGLONG)bytes && bytes <= sizeof(back) &&
            ReadFile(lock, back, bytes, &io, NULL) && io == bytes && memcmp(back, xml, bytes) == 0) {
            _snwprintf(args, MAX_PATH + 160, L"/Create /TN \"%ls\" /XML \"%ls\" /F", TASK_NAME, path);
            args[MAX_PATH + 159] = 0;
            r = run_hidden(L"schtasks.exe", args) == 0;
        }
        CloseHandle(lock);
    }
    DeleteFileW(path);
    return r;
}

/* Registers (or replaces) the task for this exe. Needs administrator rights. */
static bool task_create(bool logon, const WCHAR *sid)
{
    static WCHAR xml[8192];
    WCHAR exe[MAX_PATH], exe_x[MAX_PATH * 6];
    if (!valid_sid(sid) || !exe_path(exe, MAX_PATH))
        return false;
    xml_escape(exe, exe_x, sizeof(exe_x) / sizeof(exe_x[0]));
    bool ok = false;
    /* with the explicit user permission first; plain (Task Scheduler's default) if refused */
    for (int with_sd = 1; with_sd >= 0 && !ok; with_sd--) {
        int n = task_xml(xml, 8192, sid, exe_x, logon, with_sd != 0);
        ok = n > 0 && register_xml(xml, n);
    }
    if (!ok || !task_exists_named(TASK_NAME))
        return false;
    task_delete_named(LEGACY_TASK); /* Cooler Lite's own task would start the old app */
    return true;
}

bool admin_task_usable(void)
{
    WCHAR exe[MAX_PATH], rec[MAX_PATH];
    return exe_path(exe, MAX_PATH) && app_reg_get_str(L"TaskExe", rec, MAX_PATH) && lstrcmpiW(exe, rec) == 0;
}

bool admin_task_run(void)
{
    return run_hidden(L"schtasks.exe", L"/Run /TN \"" TASK_NAME L"\"") == 0;
}

/* Runs this exe elevated with the given arguments (one UAC prompt) and waits for it. */
static int run_elevated(HWND owner, const WCHAR *params)
{
    WCHAR exe[MAX_PATH];
    if (!exe_path(exe, MAX_PATH))
        return -1;
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = params;
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess)
        return -1; /* includes the user pressing "No" on the UAC prompt */
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(sei.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return (int)code;
}

/* Creates the task as this user (elevated directly, or through one UAC prompt) and records it. */
static bool task_setup(HWND owner, bool logon)
{
    WCHAR sid[200], exe[MAX_PATH], params[260];
    if (!current_user_sid(sid, 200) || !exe_path(exe, MAX_PATH))
        return false;
    bool ok;
    if (process_elevated()) {
        ok = task_create(logon, sid);
    } else {
        _snwprintf(params, 260, L"--task-create %d %ls", logon ? 1 : 0, sid);
        params[259] = 0;
        ok = run_elevated(owner, params) == 0;
    }
    if (ok) {
        record_task(exe, logon);
        if (logon)
            runkey_set(RUN_VALUE, false); /* the task starts it now */
    }
    return ok;
}

bool admin_task_install(HWND owner)
{
    /* keep "Start with Windows" as the user had it: our Run key, our task, or Cooler Lite's */
    bool logon = runkey_exists(RUN_VALUE) || runkey_exists(LEGACY_RUN) || recorded_logon() || legacy_task_exists();
    bool ok = task_setup(owner, logon);
    if (ok)
        runkey_set(LEGACY_RUN, false);
    return ok;
}

bool autostart_enabled(void)
{
    if (runkey_exists(RUN_VALUE))
        return true;
    return admin_task_usable() && recorded_logon() && task_exists_named(TASK_NAME);
}

bool autostart_set(HWND owner, bool enable, bool *used_fallback)
{
    *used_fallback = false;
    runkey_set(LEGACY_RUN, false);
    if (enable) {
        if (task_setup(owner, true))
            return true;
        *used_fallback = true;
        return runkey_set(RUN_VALUE, true);
    }
    bool ok = runkey_set(RUN_VALUE, false);
    if (admin_task_usable() && recorded_logon()) /* keep the task (admin rights), just not at sign-in */
        ok = task_setup(owner, false) && ok;
    return ok;
}

/* ------------------------------------------------------------- legacy */

void legacy_cleanup(void)
{
    runkey_set(LEGACY_RUN, false);
    if (process_elevated())
        task_delete_named(LEGACY_TASK);
}

/* ---------------------------------------------------------- uninstall */

static void stop_instances(void)
{
    const WCHAR *classes[2] = { MAIN_CLASS, LEGACY_CLASS };
    for (int i = 0; i < 2; i++) {
        HWND w = NULL;
        while ((w = FindWindowExW(NULL, w, classes[i], NULL)) != NULL) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid != GetCurrentProcessId())
                PostMessageW(w, WM_EXIT_MSG, 0, 0);
        }
    }
    for (int t = 0; t < 50 && (FindWindowW(MAIN_CLASS, NULL) || FindWindowW(LEGACY_CLASS, NULL)); t++)
        Sleep(100);
}

static int uninstall_elevated_part(void)
{
    stop_instances();
    bool ok = task_delete_named(TASK_NAME);
    ok = task_delete_named(LEGACY_TASK) && ok;
    return ok ? 0 : 2;
}

bool app_uninstall(HWND owner)
{
    bool ok;
    if (process_elevated())
        ok = uninstall_elevated_part() == 0;
    else
        ok = run_elevated(owner, L"--uninstall-helper") == 0;
    stop_instances();
    runkey_set(RUN_VALUE, false);
    runkey_set(LEGACY_RUN, false);
    RegDeleteTreeW(HKEY_CURRENT_USER, APP_KEY);
    return ok;
}

/* ------------------------------------------------- elevated helper side */

bool autostart_is_helper_arg(const WCHAR *arg)
{
    return !lstrcmpiW(arg, L"--task-create") || !lstrcmpiW(arg, L"--uninstall-helper");
}

int autostart_helper(int argc, WCHAR **argv)
{
    if (argc >= 1 && !lstrcmpiW(argv[0], L"--uninstall-helper"))
        return uninstall_elevated_part();
    if (argc >= 3 && !lstrcmpiW(argv[0], L"--task-create")) {
        bool logon = !lstrcmpW(argv[1], L"1");
        return task_create(logon, argv[2]) ? 0 : 2;
    }
    return 3;
}
