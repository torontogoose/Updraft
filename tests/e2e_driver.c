/* End-to-end test of the real Win32 app (mock USB layer) - run under Wine or Windows.
 * usage: e2e_driver.exe <Updraft_mock.exe> <work dir> */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "resource.h"

static int fails, passes;
/* byte2 values of a real V12 Ultra: 0 = on, 1 = off */
#define PWR_ON  0
#define PWR_OFF 1
/* byte3 bit 7 of a real V12 Ultra: set = lights off */
#define LIGHTS_ON(b3)  (((b3) & 0x80) == 0)
static FILE *g_out;
static const char *g_step = "start";
static WCHAR g_exe[MAX_PATH], g_work[MAX_PATH], g_log[MAX_PATH], g_ctl[MAX_PATH], g_temps[MAX_PATH], g_cfg[MAX_PATH];
static char g_cfgA[MAX_PATH];

#define EXPECT(cond, ...) do { bool ok_ = (cond); if (ok_) passes++; else fails++; fprintf(g_out, ok_ ? "PASS  " : "FAIL  "); fprintf(g_out, __VA_ARGS__); fprintf(g_out, "\n"); fflush(g_out); } while (0)
#define STEP(name) do { g_step = name; fprintf(g_out, "-- %s\n", name); fflush(g_out); } while (0)

/* cross-process SendMessage that can never hang the test */
static LRESULT SM(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    DWORD_PTR r = 0;
    if (!SendMessageTimeoutW(w, m, wp, lp, SMTO_ABORTIFHUNG, 15000, &r)) {
        fails++;
        fprintf(g_out, "FAIL  app did not answer message 0x%X during step '%s'\n", m, g_step);
        fflush(g_out);
    }
    return (LRESULT)r;
}

static void write_file(const WCHAR *path, const char *text)
{
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(f, text, (DWORD)strlen(text), &w, NULL);
    CloseHandle(f);
}

static char *read_all(const WCHAR *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { char *e = malloc(1); e[0] = 0; return e; }
    DWORD size = GetFileSize(f, NULL), r = 0;
    char *b = malloc(size + 1);
    ReadFile(f, b, size, &r, NULL);
    b[r] = 0;
    CloseHandle(f);
    return b;
}

static int count_of(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = hay; (p = strstr(p, needle)); p++) n++;
    return n;
}

/* last "SET" line after byte offset `from`; returns false if none */
static bool last_set(int from, unsigned b[8])
{
    char *log = read_all(g_log);
    bool found = false;
    int len = (int)strlen(log);
    if (from > len) from = len;
    for (char *p = log + from; (p = strstr(p, "SET ")); p++) {
        if (sscanf(p, "SET %x %x %x %x %x %x %x %x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7]) == 8) found = true;
    }
    free(log);
    return found;
}

/* true if the line of `txt` starting with `head` contains `needle` */
static bool line_has(const WCHAR *txt, const WCHAR *head, const WCHAR *needle)
{
    const WCHAR *l = wcsstr(txt, head);
    if (!l) return false;
    const WCHAR *end = wcschr(l, L'\r');
    const WCHAR *f = wcsstr(l, needle);
    return f && (!end || f < end);
}

static int log_len(void)
{
    char *log = read_all(g_log);
    int n = (int)strlen(log);
    free(log);
    return n;
}

static void cfg_get(const char *sec, const char *key, char *out, int cap)
{
    GetPrivateProfileStringA(sec, key, "", out, (DWORD)cap, g_cfgA);
}

static HWND wait_window(const WCHAR *cls, int ms)
{
    for (int t = 0; t < ms; t += 100) {
        HWND w = FindWindowW(cls, NULL);
        if (w) return w;
        Sleep(100);
    }
    return NULL;
}

static PROCESS_INFORMATION launch(const WCHAR *extra)
{
    WCHAR cmd[MAX_PATH * 3];
    _snwprintf(cmd, MAX_PATH * 3, L"\"%ls\" --config \"%ls\" %ls", g_exe, g_cfg, extra);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        printf("cannot launch (%lu)\n", GetLastError());
    return pi;
}

static bool alive(HANDLE p) { return WaitForSingleObject(p, 0) == WAIT_TIMEOUT; }

static void stop(PROCESS_INFORMATION *pi)
{
    if (!pi->hProcess) return;
    if (alive(pi->hProcess)) TerminateProcess(pi->hProcess, 9);
    WaitForSingleObject(pi->hProcess, 5000);
    CloseHandle(pi->hProcess);
    CloseHandle(pi->hThread);
    pi->hProcess = NULL;
}

int wmain(int argc, WCHAR **argv)
{
    if (argc < 3) { printf("usage: e2e_driver <exe> <workdir>\n"); return 2; }
    WCHAR outp[MAX_PATH];
    _snwprintf(outp, MAX_PATH, L"%ls\\e2e_result.txt", argv[2]);
    g_out = _wfopen(outp, L"w");
    if (!g_out) g_out = stdout;
    lstrcpynW(g_exe, argv[1], MAX_PATH);
    lstrcpynW(g_work, argv[2], MAX_PATH);
    _snwprintf(g_log, MAX_PATH, L"%ls\\mock.log", g_work);
    _snwprintf(g_ctl, MAX_PATH, L"%ls\\ctl.txt", g_work);
    _snwprintf(g_temps, MAX_PATH, L"%ls\\temps.txt", g_work);
    _snwprintf(g_cfg, MAX_PATH, L"%ls\\cfg.ini", g_work);
    WideCharToMultiByte(CP_ACP, 0, g_cfg, -1, g_cfgA, MAX_PATH, NULL, NULL);
    SetEnvironmentVariableW(L"CL_MOCK_LOG", g_log);
    SetEnvironmentVariableW(L"CL_MOCK_CTL", g_ctl);
    SetEnvironmentVariableW(L"CL_MOCK_TEMPS", g_temps);
    DeleteFileW(g_log);
    DeleteFileW(g_ctl);
    DeleteFileW(g_cfg);
    write_file(g_temps, "50 45");
    unsigned b[8];
    char v[64];

    /* ---- run 1 ---- */
    STEP("run 1 start");
    PROCESS_INFORMATION pi = launch(L"--tray");
    HWND main = wait_window(CL_MAIN_CLASS, 20000);
    EXPECT(main != NULL, "app started and created its controller window");
    if (!main) { stop(&pi); return 1; }
    Sleep(3500);
    char *log = read_all(g_log);
    char *q = strstr(log, "QUERY 80"), *s = strstr(log, "SET ");
    EXPECT(strstr(log, "OPEN") != NULL, "cooler opened");
    EXPECT(q && s && q < s, "cooler state was read before the first command");
    free(log);
    EXPECT(last_set(0, b) && b[0] == 1 && b[2] == PWR_ON, "app took software control and cooler is on (%02X %02X)", b[0], b[2]);
    EXPECT(b[3] == 0x01 && b[4] == 2 && b[5] == 3 && b[6] == 80, "existing lighting preserved on first run (%02X %02X %02X %02X)", b[3], b[4], b[5], b[6]);
    unsigned first_speed = b[1];

    write_file(g_temps, "90 88");
    Sleep(9000);
    EXPECT(last_set(0, b) && b[1] > first_speed && b[1] >= 60, "fan sped up when temperature rose (%u -> %u)", first_speed, b[1]);
    cfg_get("app", "first_run_done", v, 64);
    EXPECT(!strcmp(v, "1"), "settings saved (first_run_done=%s)", v);
    cfg_get("device", "vid", v, 64);
    EXPECT(!_stricmp(v, "374A"), "cooler remembered (vid=%s)", v);

    /* dial turned on the cooler */
    STEP("dial");
    int mark = log_len();
    write_file(g_ctl, "dial 30\n");
    Sleep(9000);
    cfg_get("fan", "mode", v, 64);
    EXPECT(!strcmp(v, "manual"), "dial turn switched the app to Manual (mode=%s)", v);
    cfg_get("fan", "manual_dial", v, 64);
    EXPECT(!strcmp(v, "1"), "dial owns the fan (manual_dial=%s)", v);
    log = read_all(g_log);
    char *ev = strstr(log + mark, "EVENT dial");
    bool fought = false;
    if (ev)
        for (char *p = ev; (p = strstr(p, "SET 01 ")); p++) fought = true;
    free(log);
    EXPECT(ev && !fought, "app never took the fan back from the dial");

    /* lighting button on the cooler */
    STEP("button");
    mark = log_len();
    write_file(g_ctl, "effect 3\n");
    Sleep(7000);
    cfg_get("light", "effect", v, 64);
    EXPECT(!strcmp(v, "3"), "cooler button change adopted (effect=%s)", v);
    bool reverted = last_set(mark, b) && (b[3] & 0x7F) != 3;
    EXPECT(!reverted, "app did not revert the button change");

    /* sleep / wake */
    STEP("sleep");
    SM(main, WM_POWERBROADCAST, PBT_APMSUSPEND, 0);
    EXPECT(last_set(0, b) && b[2] == PWR_OFF && !LIGHTS_ON(b[3]), "sleep: cooler and lights turned off (%02X %02X)", b[2], b[3]);
    mark = log_len();
    Sleep(4000);
    log = read_all(g_log);
    EXPECT(count_of(log + mark, "SET ") == 0 && count_of(log + mark, "QUERY") == 0, "no USB traffic while asleep");
    free(log);
    SM(main, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
    SM(main, WM_POWERBROADCAST, PBT_APMRESUMESUSPEND, 0);
    Sleep(4000);
    EXPECT(last_set(0, b) && b[2] == PWR_ON && LIGHTS_ON(b[3]), "wake: cooler and lights back on (%02X %02X)", b[2], b[3]);

    /* settings window */
    STEP("settings window");
    PostMessageW(main, WM_APP_SHOW, 0, 0);
    HWND ui = wait_window(CL_UI_CLASS, 10000);
    EXPECT(ui != NULL, "settings window opens");
    if (ui) {
        SM(GetDlgItem(ui, IDC_MODE_HIGH), BM_CLICK, 0, 0);
        Sleep(2500);
        EXPECT(last_set(0, b) && b[0] == 1, "Auto High click: software control again (%02X)", b[0]);
        cfg_get("fan", "mode", v, 64);
        EXPECT(!strcmp(v, "auto_high"), "mode saved (%s)", v);

        HWND tb = GetDlgItem(ui, IDC_BRIGHT);
        SM(tb, TBM_SETPOS, TRUE, 37);
        SM(ui, WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, 37), (LPARAM)tb);
        Sleep(1500);
        EXPECT(last_set(0, b) && b[6] == 37, "brightness slider sent (%u)", b[6]);

        SM(GetDlgItem(ui, IDC_MODE_CURVE), BM_CLICK, 0, 0);
        WCHAR lab[64] = L"";
        GetWindowTextW(GetDlgItem(ui, IDC_PRESET_LABEL), lab, 64);
        EXPECT(wcsstr(lab, L"preset") && IsWindowEnabled(GetDlgItem(ui, IDC_PRESET_HIGH)),
               "preset buttons are labelled and usable in Custom curve (%ls)", lab);
        SM(GetDlgItem(ui, IDC_PRESET_LOW), BM_CLICK, 0, 0);
        Sleep(6000);
        EXPECT(last_set(0, b) && b[0] == 1 && b[1] == 29, "Low preset near 90 C runs at its 1000 rpm top (%u)", b[1]);
        cfg_get("fan", "curve", v, 64);
        EXPECT(strstr(v, "1000") != NULL, "Low preset saved as the custom curve (%s)", v);
        SM(GetDlgItem(ui, IDC_PRESET_HIGH), BM_CLICK, 0, 0);
        Sleep(6000);
        EXPECT(last_set(0, b) && b[0] == 1 && b[1] >= 96, "High preset near 90 C runs near its 2800 rpm top (%u)", b[1]);
        SM(GetDlgItem(ui, IDC_MODE_MED), BM_CLICK, 0, 0);
        Sleep(300);
        EXPECT(!IsWindowEnabled(GetDlgItem(ui, IDC_PRESET_HIGH)), "preset buttons inactive outside Custom curve");
        SM(GetDlgItem(ui, IDC_MODE_CURVE), BM_CLICK, 0, 0);
        HWND ls = GetDlgItem(ui, IDC_LSPEED);
        SM(ls, TBM_SETPOS, TRUE, 10);
        SM(ui, WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, 10), (LPARAM)ls);
        Sleep(1500);
        EXPECT(last_set(0, b) && b[5] == 0, "effect speed slider at the right sends the fastest value 0 (%u)", b[5]);

        SM(GetDlgItem(ui, IDC_LIGHT_ON), BM_CLICK, 0, 0);
        Sleep(1500);
        EXPECT(last_set(0, b) && !LIGHTS_ON(b[3]), "lights-off checkbox sent (%02X)", b[3]);
        SM(GetDlgItem(ui, IDC_LIGHT_ON), BM_CLICK, 0, 0);
        Sleep(1500);
        EXPECT(last_set(0, b) && LIGHTS_ON(b[3]), "lights-on checkbox sent (%02X)", b[3]);

        /* colours: on this cooler green is code 2 and blue is code 1 */
        HWND cb = GetDlgItem(ui, IDC_COLOR);
        SM(cb, CB_SETCURSEL, 1, 0);
        SM(ui, WM_COMMAND, MAKEWPARAM(IDC_COLOR, CBN_SELCHANGE), (LPARAM)cb);
        Sleep(1500);
        EXPECT(last_set(0, b) && b[4] == 2, "Green sends colour code 2 (%u)", b[4]);
        SM(cb, CB_SETCURSEL, 2, 0);
        SM(ui, WM_COMMAND, MAKEWPARAM(IDC_COLOR, CBN_SELCHANGE), (LPARAM)cb);
        Sleep(1500);
        EXPECT(last_set(0, b) && b[4] == 1, "Blue sends colour code 1 (%u)", b[4]);

        SM(GetDlgItem(ui, IDC_MODE_MANUAL), BM_CLICK, 0, 0);
        CheckDlgButton(ui, IDC_MAN_DIAL, BST_UNCHECKED);
        SM(ui, WM_COMMAND, MAKEWPARAM(IDC_MAN_DIAL, BN_CLICKED), (LPARAM)GetDlgItem(ui, IDC_MAN_DIAL));
        HWND ms = GetDlgItem(ui, IDC_MAN_SLIDER);
        SM(ms, TBM_SETPOS, TRUE, 28);
        SM(ui, WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, 28), (LPARAM)ms);
        Sleep(1500);
        EXPECT(last_set(0, b) && b[0] == 1 && b[1] == 100, "manual slider 2800 rpm (%02X %u)", b[0], b[1]);

        STEP("diagnostics");
        SM(GetDlgItem(ui, IDC_DIAG), BM_CLICK, 0, 0);
        HWND dg = wait_window(CL_DIAG_CLASS, 5000);
        EXPECT(dg != NULL, "diagnostics window opens");
        if (dg) {
            SM(GetDlgItem(dg, IDC_DIAG_INFO), BM_CLICK, 0, 0);
            Sleep(1500);
            static WCHAR txt[20000];
            txt[0] = 0;
            SM(GetDlgItem(dg, IDC_DIAG_TEXT), WM_GETTEXT, 20000, (LPARAM)txt);
            EXPECT(wcsstr(txt, L"374A:B101") != NULL, "diagnostics shows the cooler");
            EXPECT(wcsstr(txt, L"V12U-FW") != NULL, "device info (0x81) read and shown");
            EXPECT(line_has(txt, L"Last read:", L"-> app control"), "diagnostics: cooler reports app control");
            EXPECT(line_has(txt, L"Last sent:", L"-> app control"), "diagnostics: command shows app control");
            EXPECT(wcsstr(txt, L"App control confirmed: yes") != NULL, "diagnostics: app control confirmed");
            SM(dg, WM_CLOSE, 0, 0);
        }
        SM(GetDlgItem(ui, IDC_MODE_MED), BM_CLICK, 0, 0);
        SM(ui, WM_CLOSE, 0, 0);
        Sleep(500);
        EXPECT(FindWindowW(CL_UI_CLASS, NULL) == NULL, "settings window closes to tray");
    }

    /* unplug / replug */
    STEP("unplug");
    write_file(g_ctl, "unplug\n");
    Sleep(4500);
    log = read_all(g_log);
    EXPECT(strstr(log, "CLOSE") != NULL, "unplug detected");
    int opens = count_of(log, "OPEN");
    free(log);
    write_file(g_ctl, "plug\n");
    Sleep(500);
    SM(main, WM_DEVICECHANGE, 0x8000 /* DBT_DEVICEARRIVAL */, 0);
    Sleep(4000);
    log = read_all(g_log);
    EXPECT(count_of(log, "OPEN") > opens, "replug reconnected");
    free(log);
    EXPECT(last_set(0, b) && b[0] == 1 && b[2] == PWR_ON, "state restored after replug");

    /* second unplug: no device notification at all -> retry timer must reconnect */
    write_file(g_ctl, "unplug\n");
    Sleep(4500);
    log = read_all(g_log);
    opens = count_of(log, "OPEN");
    free(log);
    write_file(g_ctl, "plug\n");
    Sleep(7000);
    log = read_all(g_log);
    EXPECT(count_of(log, "OPEN") > opens, "reconnected by retry even without a plug-in notification");
    free(log);

    /* no sensor -> fail-safe */
    STEP("failsafe");
    write_file(g_temps, "x x");
    Sleep(8000);
    EXPECT(last_set(0, b) && b[1] == 68, "no temperature: Auto Medium runs at its maximum 2000 rpm (%u)", b[1]);
    write_file(g_temps, "50 45");

    /* second instance hands over and exits */
    STEP("second instance");
    PROCESS_INFORMATION p2 = launch(L"");
    DWORD w2 = p2.hProcess ? WaitForSingleObject(p2.hProcess, 8000) : WAIT_FAILED;
    EXPECT(w2 == WAIT_OBJECT_0, "second instance exits immediately");
    ui = wait_window(CL_UI_CLASS, 5000);
    EXPECT(ui != NULL, "second launch opened the running app's window");
    if (ui) SM(ui, WM_CLOSE, 0, 0);
    stop(&p2);

    /* shutdown */
    STEP("shutdown");
    EXPECT(SM(main, WM_QUERYENDSESSION, 0, 0) != 0, "shutdown query accepted");
    SM(main, WM_ENDSESSION, TRUE, 0);
    EXPECT(last_set(0, b) && b[2] == PWR_OFF && !LIGHTS_ON(b[3]), "shutdown: cooler turned off (%02X %02X)", b[2], b[3]);
    mark = log_len();
    PostMessageW(main, WM_CLOSE, 0, 0);
    DWORD w1 = WaitForSingleObject(pi.hProcess, 8000);
    EXPECT(w1 == WAIT_OBJECT_0, "app exits");
    EXPECT(!last_set(mark, b), "no command after shutdown (cooler stays off)");
    EXPECT(alive(pi.hProcess) == false, "process gone");
    stop(&pi);

    /* ---- run 2: settings survive; exit hands the fan back to the dial ---- */
    STEP("run 2");
    pi = launch(L"--tray");
    main = wait_window(CL_MAIN_CLASS, 20000);
    EXPECT(main != NULL, "second run started");
    Sleep(3500);
    cfg_get("fan", "mode", v, 64);
    EXPECT(!strcmp(v, "auto_medium"), "mode persisted across restarts (%s)", v);
    EXPECT(last_set(0, b) && b[2] == PWR_ON && b[6] == 37, "startup turned the cooler back on with saved lighting (%02X, %u)", b[2], b[6]);
    mark = log_len();
    if (main) PostMessageW(main, WM_APP_EXIT, 0, 0);
    w1 = WaitForSingleObject(pi.hProcess, 8000);
    EXPECT(w1 == WAIT_OBJECT_0, "exit from tray menu");
    EXPECT(last_set(mark, b) && b[0] == 0 && b[2] == PWR_ON, "exit hands the fan back to the dial, cooler stays on (%02X %02X)", b[0], b[2]);
    stop(&pi);

    /* ---- run 3: corrupt settings file ---- */
    STEP("run 3");
    write_file(g_cfg, "\xFF\xFE garbage [fan] mode=??? \n[[[ \n curve=1:2:3\n\x01\x02");
    pi = launch(L"--tray");
    main = wait_window(CL_MAIN_CLASS, 20000);
    Sleep(3000);
    EXPECT(main && alive(pi.hProcess), "corrupt settings file: app still runs on defaults");
    if (main) PostMessageW(main, WM_APP_EXIT, 0, 0);
    WaitForSingleObject(pi.hProcess, 8000);
    stop(&pi);
    cfg_get("fan", "mode", v, 64);
    EXPECT(!strcmp(v, "auto_medium"), "corrupt file replaced by a valid one (mode=%s)", v);

    /* ---- run 4: a settings file written by 1.0.1 (inverted power values, power box
     * unticked because that was what kept the cooler running) ---- */
    STEP("run 4");
    write_file(g_cfg, "[fan]\r\nmode=auto_low\r\n[light]\r\non=0\r\ncolor=2\r\nbrightness=20\r\n[cooler]\r\npower=0\r\noff_on_sleep=1\r\n"
                      "[protocol]\r\nmode_software=1\r\nmode_hardware=0\r\nspeed_raw_min=11\r\nspeed_raw_max=100\r\n"
                      "light_effect_base=0\r\nlight_color_base=0\r\npower_on=1\r\npower_off=0\r\n[app]\r\nfirst_run_done=1\r\n");
    mark = log_len();
    pi = launch(L"--tray");
    main = wait_window(CL_MAIN_CLASS, 20000);
    Sleep(3500);
    EXPECT(last_set(mark, b) && b[2] == PWR_ON && LIGHTS_ON(b[3]) && b[4] == 2 && b[6] == 20,
           "1.0.1 settings: cooler, lights and colour kept as they were (%02X %02X %u %u)", b[2], b[3], b[4], b[6]);
    Sleep(2500); /* corrected settings are written back */
    cfg_get("protocol", "power_on", v, 64);
    EXPECT(!strcmp(v, "0"), "1.0.1 settings: power_on corrected to 0 (%s)", v);
    cfg_get("protocol", "power_off", v, 64);
    EXPECT(!strcmp(v, "1"), "1.0.1 settings: power_off corrected to 1 (%s)", v);
    cfg_get("protocol", "revision", v, 64);
    EXPECT(!strcmp(v, "4"), "1.0.1 settings: marked as migrated (revision=%s)", v);
    cfg_get("light", "on", v, 64);
    EXPECT(!strcmp(v, "1"), "1.0.1 settings: Lights on ticked (%s)", v);
    cfg_get("light", "color", v, 64);
    EXPECT(!strcmp(v, "1"), "1.0.1 settings: colour shown as Green, what the cooler showed (%s)", v);
    cfg_get("protocol", "speed_raw_min", v, 64);
    EXPECT(!strcmp(v, "1"), "1.0.1 settings: speed range now 1..100 (min=%s)", v);
    cfg_get("cooler", "power", v, 64);
    EXPECT(!strcmp(v, "1"), "1.0.1 settings: Cooler power ticked (%s)", v);
    if (main) SM(main, WM_POWERBROADCAST, PBT_APMSUSPEND, 0);
    EXPECT(last_set(mark, b) && b[2] == PWR_OFF && !LIGHTS_ON(b[3]), "1.0.1 settings: sleep now turns the cooler off (%02X %02X)", b[2], b[3]);
    if (main) SM(main, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
    Sleep(2500);
    if (main) PostMessageW(main, WM_APP_EXIT, 0, 0);
    WaitForSingleObject(pi.hProcess, 8000);
    stop(&pi);

    fprintf(g_out, "\n%d passed, %d failed\n", passes, fails);
    fflush(g_out);
    return fails ? 1 : 0;
}
