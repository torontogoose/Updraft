/* Updraft - entry point, control loop, power / session / device events. */
#include "app.h"

#include <commctrl.h>
#include <dbt.h>
#include <hidsdi.h>
#include <math.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

#include "autostart.h"
#include "resource.h"
#include "sensors.h"

app_t g;

/* ------------------------------------------------------------- helpers */

void fmtw(WCHAR *buf, int cap, const WCHAR *fmt, ...)
{
    if (cap <= 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(buf, (size_t)cap, fmt, ap);
    va_end(ap);
    if (n < 0 || n >= cap)
        buf[cap - 1] = 0;
}

void app_log(const WCHAR *fmt, ...)
{
    WCHAR msg[LOG_LEN];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(msg, LOG_LEN, fmt, ap);
    va_end(ap);
    if (n < 0 || n >= LOG_LEN)
        msg[LOG_LEN - 1] = 0;
    SYSTEMTIME st;
    GetLocalTime(&st);
    int idx;
    if (g.log_count < LOG_LINES) {
        idx = (g.log_head + g.log_count) % LOG_LINES;
        g.log_count++;
    } else {
        idx = g.log_head;
        g.log_head = (g.log_head + 1) % LOG_LINES;
    }
    fmtw(g.log[idx], LOG_LEN, L"%02u:%02u:%02u  %ls", st.wHour, st.wMinute, st.wSecond, msg);
}

const WCHAR *app_mode_name(int mode)
{
    static const WCHAR *const names[CL_MODE_COUNT] = { L"Auto Low", L"Auto Medium", L"Auto High", L"Manual", L"Custom curve" };
    return (mode >= 0 && mode < CL_MODE_COUNT) ? names[mode] : L"?";
}

/* Efficiency mode (EcoQoS) while nothing is on screen; full speed while a window is open. */
void app_set_eco(void)
{
    bool want = !g.ui && !g.diag;
    if (want == g.eco)
        return;
    PROCESS_POWER_THROTTLING_STATE pt;
    ZeroMemory(&pt, sizeof(pt));
    pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    pt.StateMask = want ? pt.ControlMask : 0;
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt)))
        g.eco = want;
    if (want) /* give back pages used by the window */
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

/* -------------------------------------------------------------- config */

static void config_init_path(const WCHAR *override_path)
{
    if (override_path && *override_path) {
        DWORD n = GetFullPathNameW(override_path, MAX_PATH, g.cfg_path, NULL);
        if (n > 0 && n < MAX_PATH) {
            g.cfg_custom_path = true;
            return;
        }
    }
    WCHAR base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 40) { /* fall back to the exe folder */
        n = GetModuleFileNameW(NULL, base, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) {
            lstrcpyW(g.cfg_path, L"Updraft.ini");
            return;
        }
        WCHAR *slash = wcsrchr(base, L'\\');
        if (slash) *slash = 0;
        fmtw(g.cfg_path, MAX_PATH, L"%ls\\Updraft.ini", base);
        return;
    }
    WCHAR dir[MAX_PATH], old[MAX_PATH];
    fmtw(dir, MAX_PATH, L"%ls\\Updraft", base);
    CreateDirectoryW(dir, NULL);
    fmtw(g.cfg_path, MAX_PATH, L"%ls\\config.ini", dir);
    /* first start after the rename: take over Cooler Lite's settings (its file stays) */
    fmtw(old, MAX_PATH, L"%ls\\CoolerLite\\config.ini", base);
    if (GetFileAttributesW(g.cfg_path) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES)
        CopyFileW(old, g.cfg_path, TRUE);
}

/* True if Cooler Lite (the old name) was used on this PC. */
static bool legacy_settings_exist(void)
{
    WCHAR base[MAX_PATH], old[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 40)
        return false;
    fmtw(old, MAX_PATH, L"%ls\\CoolerLite\\config.ini", base);
    return GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES;
}

static void config_load(void)
{
    static char buf[16384];
    DWORD n = 0;
    HANDLE f = CreateFileW(g.cfg_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        if (!ReadFile(f, buf, sizeof(buf) - 1, &n, NULL))
            n = 0;
        CloseHandle(f);
    }
    g.cfg_migrated = (cl_config_parse(&g.cfg, buf, (int)n) & CL_CFG_MIGRATED) != 0;
}

static bool config_save(void)
{
    static char buf[8192];
    KillTimer(g.main, TIMER_SAVE);
    g.save_pending = false;
    int n = cl_config_write(&g.cfg, buf, sizeof(buf));
    if (n <= 0)
        return false;
    WCHAR tmp[MAX_PATH + 8];
    fmtw(tmp, MAX_PATH + 8, L"%ls.tmp", g.cfg_path);
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD w = 0;
    BOOL ok = WriteFile(f, buf, (DWORD)n, &w, NULL) && w == (DWORD)n;
    if (ok)
        FlushFileBuffers(f); /* survive a power cut right after saving */
    CloseHandle(f);
    if (!ok || !MoveFileExW(tmp, g.cfg_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp);
        return false;
    }
    return true;
}

static void schedule_save(void)
{
    g.save_pending = true;
    SetTimer(g.main, TIMER_SAVE, 1500, NULL);
}

/* -------------------------------------------------------------- device */

static void disconnect(const WCHAR *why)
{
    if (!g.connected)
        return;
    hid_close(&g.dev);
    g.connected = false;
    g.poll_pending = false;
    g.have_prev_raw = g.sent_since_read = false;
    KillTimer(g.main, TIMER_POLL2);
    cl_engine_reset_device(&g.eng);
    app_log(L"Cooler disconnected: %ls", why);
    if (!g.exiting && !g.session_ending) {
        /* retry for ~30 s even if a plug-in notification is missed; after that the
         * device notification or the 30 s fallback in on_tick takes over */
        g.reconnect_tries = 10;
        SetTimer(g.main, TIMER_CONNECT, 2000, NULL);
    }
    tray_update(true);
    ui_sync();
}

/* Sends the packet the engine wants, if it differs from what the cooler has. */
static void send_desired(void)
{
    if (!g.connected)
        return;
    uint8_t pkt[CL_PKT_LEN];
    if (!cl_engine_desired(&g.eng, pkt) || !cl_engine_needs_send(&g.eng, pkt))
        return;
    if (hid_send(&g.dev, pkt)) {
        cl_engine_mark_sent(&g.eng, pkt);
        g.sent_since_read = true;
        g.sends++;
    } else {
        g.failures++;
        disconnect(L"command failed");
    }
}

static void poll_start(void);

static void apply_now(void)
{
    if (g.sleeping || g.session_ending || g.exiting || g.poll_pending || !g.connected)
        return; /* a pending poll finishes first, then applies */
    uint8_t pkt[CL_PKT_LEN];
    if (!cl_engine_desired(&g.eng, pkt) || !cl_engine_needs_send(&g.eng, pkt))
        return;
    /* Look before we leap: the cooler may have been switched to its dial since the last
     * read. Read it first; the command then goes out right after that read, so a dial
     * turn is (almost) never overwritten by a stale automatic speed change. */
    if (g.eng.sw_confirmed && !cl_engine_dial_mode(&g.eng) && GetTickCount64() - g.last_read > 250) {
        poll_start();
        return;
    }
    send_desired();
}

static void hex7(WCHAR *out, int cap, const uint8_t p[CL_PKT_LEN])
{
    fmtw(out, cap, L"%02X %02X %02X %02X %02X %02X %02X", p[0], p[1], p[2], p[3], p[4], p[5], p[6]);
}

/* Records what the cooler reports, so Diagnostics shows how a given cooler behaves:
 * its state when found, and every change it made by itself (dial, buttons) - or, while
 * learning the dial range, every change at all. */
static void log_reply(const uint8_t raw[CL_PKT_LEN])
{
    if (!cl_checksum_ok(raw))
        return;
    WCHAR a[32], b[32];
    hex7(b, 32, raw);
    if (!g.have_prev_raw) {
        app_log(L"Cooler reports: %ls", b);
    } else if (memcmp(raw, g.prev_raw, CL_PKT_LEN - 1) != 0 && (!g.sent_since_read || g.eng.calibrating)) {
        ULONGLONG now = GetTickCount64();
        if (g.eng.calibrating || now - g.last_raw_log >= 1000) { /* a jittery cooler can't flood the log */
            hex7(a, 32, g.prev_raw);
            app_log(L"Cooler changed: %ls -> %ls", a, b);
            g.last_raw_log = now;
        }
    }
    memcpy(g.prev_raw, raw, CL_PKT_LEN);
    g.have_prev_raw = true;
}

static void handle_read(const uint8_t raw[CL_PKT_LEN])
{
    log_reply(raw);
    g.sent_since_read = false;
    unsigned ev = cl_engine_on_read(&g.eng, raw);
    if ((ev & CL_EV_BAD_CHECKSUM) && g.eng.bad_reads == 3)
        app_log(L"Cooler replies with invalid checksums");
    if (ev & CL_EV_DIAL_TAKEOVER)
        app_log(L"Cooler dial was turned: switched to Manual (dial)");
    if (ev & CL_EV_ADOPTED)
        app_log(L"Cooler buttons changed lighting/power: settings updated");
    if (ev & CL_EV_CONFIG_CHANGED) {
        schedule_save();
        ui_sync();
        tray_update(true);
    }
}

static void try_connect(void)
{
    g.last_connect_try = GetTickCount64();
    g.mythcool_running = FindWindowW(L"GAMEPP_USB_CENTER_WINDOW", NULL) != NULL;
    g.legacy_running = FindWindowW(CL_LEGACY_CLASS, NULL) != NULL;
    if (g.connected || g.sleeping || g.session_ending || g.exiting)
        return;
    uint8_t st[CL_PKT_LEN];
    bool st_ok = false;
    if (!hid_find_and_open(&g.dev, g.cfg.vid, g.cfg.pid, st, &st_ok))
        return;
    g.connected = true;
    g.poll_pending = false;
    g.have_prev_raw = g.sent_since_read = false;
    cl_engine_reset_device(&g.eng);
    app_log(L"Cooler connected (%04X:%04X)%ls", g.dev.info.vid, g.dev.info.pid,
            st_ok ? L"" : L" - it did not answer the state query");
    if (!g.cfg.vid && !g.cfg.pid) { /* remember it: later scans never probe other devices */
        g.cfg.vid = g.dev.info.vid;
        g.cfg.pid = g.dev.info.pid;
        schedule_save();
    }
    if (st_ok) {
        g.last_read = GetTickCount64();
        handle_read(st);
    } else
        g.eng.bad_reads = 3; /* cannot read it back: allow commands anyway */
    g.last_poll = GetTickCount64();
    apply_now();
    tray_update(true);
    ui_sync();
}

static void poll_start(void)
{
    uint8_t q[CL_PKT_LEN];
    cl_query(CL_CMD_QUERY_STATE, q);
    g.last_poll = GetTickCount64();
    if (!hid_send(&g.dev, q)) {
        g.failures++;
        disconnect(L"query failed");
        return;
    }
    g.poll_pending = true;
    g.polls++;
    SetTimer(g.main, TIMER_POLL2, 12, NULL); /* answer is read >= 10 ms later, like the original */
}

static void poll_finish(void)
{
    KillTimer(g.main, TIMER_POLL2);
    if (!g.poll_pending)
        return;
    g.poll_pending = false;
    if (!g.connected || g.sleeping || g.session_ending || g.exiting)
        return;
    uint8_t r[CL_PKT_LEN];
    if (!hid_get(&g.dev, r)) {
        g.failures++;
        disconnect(L"read failed");
        return;
    }
    g.last_read = GetTickCount64();
    handle_read(r);
    apply_now();
}

#ifdef CL_MOCK
/* Test build: temperatures come from a text file "cpu gpu" named by CL_MOCK_TEMPS. */
static void mock_temps(double *cpu, double *gpu)
{
    WCHAR path[MAX_PATH];
    *cpu = *gpu = NAN;
    if (!GetEnvironmentVariableW(L"CL_MOCK_TEMPS", path, MAX_PATH))
        return;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    char b[64] = { 0 };
    DWORD n = 0;
    ReadFile(f, b, sizeof(b) - 1, &n, NULL);
    CloseHandle(f);
    double c, gg;
    if (sscanf(b, "%lf %lf", &c, &gg) == 2) {
        *cpu = c;
        *gpu = gg;
    }
}
#endif

static void on_tick(void)
{
    if (g.sleeping || g.session_ending || g.exiting)
        return;
    bool visible = g.ui || g.diag;
    ULONGLONG now = GetTickCount64();
    if (!g.connected) {
        if (now - g.last_connect_try >= 30000)
            try_connect();
        if (!g.connected && !visible)
            return; /* nothing to control and nobody looking: skip sensor reads */
    }
    double cpu, gpu;
#ifdef CL_MOCK
    mock_temps(&cpu, &gpu);
#else
    if (now - g.last_sensor_probe >= 30000) {
        g.last_sensor_probe = now;
        if (sensors_reprobe()) {
            app_log(L"CPU sensor: %ls%ls", sensors_cpu_source(),
                    sensors_pawnio_needs_admin() ? L" (PawnIO found: run as administrator to use it)" : L"");
            ui_sync();
        }
    }
    sensors_read(&cpu, &gpu);
#endif
    cl_engine_tick(&g.eng, cpu, gpu);
    if (g.connected) {
        apply_now();
        ULONGLONG interval = visible ? 1000 : 2000;
        if (g.connected && !g.poll_pending && now - g.last_poll + 60 >= interval)
            poll_start();
    }
    if (visible) {
        ui_refresh();
        diag_refresh();
    }
    tray_update(false);
}

/* ------------------------------------------------------- power events */

static void on_suspend(void)
{
    if (g.sleeping)
        return;
    g.sleeping = true;
    KillTimer(g.main, TIMER_RESUME);
    KillTimer(g.main, TIMER_POLL2);
    g.poll_pending = false;
    app_log(L"PC is going to sleep");
    if (g.cfg.off_on_sleep && g.connected) {
        cl_engine_set_suspended(&g.eng, true);
        send_desired();
        app_log(L"Cooler turned off for sleep");
    }
    if (g.save_pending)
        config_save();
}

static void on_resume(void)
{
    if (g.session_ending || g.exiting)
        return;
    if (g.sleeping || g.eng.suspended)
        app_log(L"PC woke up");
    g.sleeping = false;
    cl_engine_set_suspended(&g.eng, false);
    g.resume_tries = 20;
    SetTimer(g.main, TIMER_RESUME, 1500, NULL); /* USB may re-enumerate first */
}

static void resume_step(void)
{
    if (!g.connected)
        try_connect();
    if (g.connected) {
        apply_now(); /* same path as always: respects an in-flight poll, reads first */
        uint8_t pkt[CL_PKT_LEN];
        if (g.connected && (!cl_engine_desired(&g.eng, pkt) || !cl_engine_needs_send(&g.eng, pkt))) {
            KillTimer(g.main, TIMER_RESUME);
            return;
        }
    }
    if (--g.resume_tries <= 0)
        KillTimer(g.main, TIMER_RESUME);
}

static void on_session_end(void)
{
    if (g.session_ending)
        return;
    g.session_ending = true;
    KillTimer(g.main, TIMER_TICK);
    KillTimer(g.main, TIMER_POLL2);
    KillTimer(g.main, TIMER_RESUME);
    KillTimer(g.main, TIMER_CONNECT);
    KillTimer(g.main, TIMER_APPLY);
    g.poll_pending = false;
    if (g.cfg.off_on_sleep && g.connected) {
        cl_engine_set_suspended(&g.eng, true);
        send_desired();
    }
    config_save();
}

static void on_devchange(WPARAM w, LPARAM l)
{
    if (w == DBT_DEVICEARRIVAL) {
        if (!g.connected && !g.sleeping)
            SetTimer(g.main, TIMER_CONNECT, 700, NULL); /* let the driver settle */
    } else if (w == DBT_DEVICEREMOVECOMPLETE && l) {
        const DEV_BROADCAST_HDR *hdr = (const DEV_BROADCAST_HDR *)l;
        if (g.connected && hdr->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE) {
            const DEV_BROADCAST_DEVICEINTERFACE_W *di = (const DEV_BROADCAST_DEVICEINTERFACE_W *)hdr;
            if (hid_path_equal(di->dbcc_name, g.dev.info.path))
                disconnect(L"unplugged");
        }
    }
}

/* -------------------------------------------------------- public actions */

void app_config_changed(bool apply_immediately)
{
    cl_config_sanitize(&g.cfg);
    cl_engine_update_target(&g.eng);
    schedule_save();
    if (apply_immediately)
        apply_now();
    else
        SetTimer(g.main, TIMER_APPLY, 60, NULL); /* coalesce slider drags */
    tray_update(true);
}

void app_set_mode(int mode)
{
    if (mode < 0 || mode >= CL_MODE_COUNT)
        return;
    g.cfg.mode = mode;
    app_config_changed(true);
    ui_sync();
}

void app_exit(void)
{
    if (g.exiting)
        return;
    if (g.connected && !g.no_exit_packet && !g.sleeping && !g.session_ending) {
        uint8_t pkt[CL_PKT_LEN];
        if (cl_engine_exit_packet(&g.eng, pkt) && hid_send(&g.dev, pkt))
            app_log(L"Fan handed back to the cooler dial");
    }
    g.exiting = true;
    for (UINT_PTR t = TIMER_TICK; t <= TIMER_RESUME; t++)
        if (t != TIMER_SAVE)
            KillTimer(g.main, t);
    if (!g.session_ending)
        config_save();
    if (g.diag) DestroyWindow(g.diag);
    if (g.ui) DestroyWindow(g.ui);
    tray_remove();
    DestroyWindow(g.main);
}

/* Another running copy's controller window (not ours), or NULL. */
static HWND other_main_window(void)
{
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, CL_MAIN_CLASS, NULL)) != NULL) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId())
            return w;
    }
    return NULL;
}

static HWND wait_other_main_window(DWORD ms)
{
    for (DWORD t = 0; t <= ms; t += 100) {
        HWND w = other_main_window();
        if (w) return w;
        Sleep(100);
    }
    return NULL;
}

/* Lets the task start an elevated copy. On success that copy owns the app (its window is
 * brought up when show is set) and true is returned; otherwise the single-instance mutex
 * is ours again and false is returned. *mtx is released while the new copy starts. */
static bool handover_to_task(HANDLE *mtx, bool show)
{
    if (*mtx) {
        CloseHandle(*mtx);
        *mtx = NULL;
    }
    HWND w = admin_task_run() ? wait_other_main_window(10000) : NULL;
    if (!w) {
        *mtx = CreateMutexW(NULL, FALSE, CL_MUTEX_NAME);
        DWORD e = GetLastError();
        bool other = (*mtx && e == ERROR_ALREADY_EXISTS) || (!*mtx && e == ERROR_ACCESS_DENIED);
        if (!other)
            return false; /* nobody else started: carry on ourselves */
        if (*mtx) { /* the elevated copy came up after all */
            CloseHandle(*mtx);
            *mtx = NULL;
        }
        w = other_main_window();
    }
    /* the new copy allows WM_APP_SHOW through UIPI while creating this window: if we were
     * a moment early the post is refused, so retry briefly */
    for (int i = 0; w && show && i < 30 && !PostMessageW(w, WM_APP_SHOW, 0, 0); i++)
        Sleep(100);
    return true;
}

/* "Run as admin": the task gives administrator rights without a prompt; it is set up the
 * first time (Windows asks once), then this copy hands over to an elevated one. */
void app_restart_elevated(void)
{
    if (!admin_task_usable()) {
        if (MessageBoxW(g.ui, L"Windows asks for permission once.\n\nAfter that, Updraft always starts with administrator "
                              L"rights without asking - at sign-in and when you start it yourself - so it can read the "
                              L"CPU temperature.", CL_APP_NAME, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return;
        if (!admin_task_install(g.ui)) {
            app_log(L"Administrator rights were not set up (permission refused)");
            return;
        }
        app_log(L"Administrator rights set up: no more prompts");
    }
    if (g.save_pending)
        config_save();
    if (handover_to_task(&g.mtx, true)) {
        g.no_exit_packet = true; /* the new copy already controls the cooler */
        app_exit();
    } else {
        app_log(L"Could not start through the Updraft task; still running without administrator rights");
    }
}

/* Installs the PawnIO driver with winget in a visible console (its installer asks for
 * elevation itself); if winget is missing or fails, opens the PawnIO website instead. */
void app_install_pawnio(void)
{
    WCHAR cmd[MAX_PATH];
    UINT n = GetSystemDirectoryW(cmd, MAX_PATH);
    if (n == 0 || n > MAX_PATH - 16)
        return;
    lstrcatW(cmd, L"\\cmd.exe");
    const WCHAR *args =
        L"/s /c \"title Install PawnIO & (winget install --id namazso.PawnIO -e --accept-package-agreements "
        L"--accept-source-agreements && (echo. & echo PawnIO is installed. Updraft picks it up within 30 seconds.) "
        L"|| (echo. & echo winget could not install PawnIO. Opening https://pawnio.eu instead... & start \"\" https://pawnio.eu)) "
        L"& echo. & pause\"";
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.hwnd = g.ui;
    sei.lpVerb = L"open";
    sei.lpFile = cmd;
    sei.lpParameters = args;
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) {
        app_log(L"Installing PawnIO with winget");
        g.last_sensor_probe = GetTickCount64() - 20000; /* start looking for it again in ~10 s */
    } else {
        ShellExecuteW(g.ui, L"open", L"https://pawnio.eu", NULL, NULL, SW_SHOWNORMAL);
        app_log(L"Opened https://pawnio.eu to install PawnIO");
    }
}

void app_rescan(bool forget)
{
    if (forget) {
        g.cfg.vid = g.cfg.pid = 0;
        schedule_save();
        app_log(L"Forgot the cooler; auto-detecting");
    }
    g.nhid = hid_list(g.hidlist, MAX_HID_LIST);
    g.hidlist_valid = true;
    if (forget || !g.connected) {
        if (g.connected) {
            hid_close(&g.dev);
            g.connected = false;
            g.poll_pending = false;
            g.have_prev_raw = g.sent_since_read = false;
            KillTimer(g.main, TIMER_POLL2);
            cl_engine_reset_device(&g.eng);
        }
        try_connect();
        if (!g.connected)
            app_log(L"No cooler found (%d HID collections scanned)", g.nhid);
    }
    tray_update(true);
    ui_sync();
}

void app_read_info(void)
{
    if (!g.connected) {
        app_log(L"Device info: cooler not connected");
        return;
    }
    KillTimer(g.main, TIMER_POLL2);
    g.poll_pending = false;
    g.info_valid = hid_read_info(&g.dev, g.info_reply, g.info_payload, (int)sizeof(g.info_payload), &g.info_len);
    app_log(g.info_valid ? L"Device info read (%d payload bytes)" : L"Device info query failed", g.info_len);
}

/* ------------------------------------------------------------ main window */

static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE: {
        g.main = h;
        /* When elevated, UIPI would drop these from Explorer / a non-elevated second
         * launch: allow exactly the tray callback, "taskbar re-created" and "show". */
        ChangeWindowMessageFilterEx(h, WM_APP_TRAY, MSGFLT_ALLOW, NULL);
        ChangeWindowMessageFilterEx(h, WM_APP_SHOW, MSGFLT_ALLOW, NULL);
        if (g.msg_taskbar)
            ChangeWindowMessageFilterEx(h, g.msg_taskbar, MSGFLT_ALLOW, NULL);
        g.pwr_notify = RegisterSuspendResumeNotification(h, DEVICE_NOTIFY_WINDOW_HANDLE); /* Modern Standby */
        DEV_BROADCAST_DEVICEINTERFACE_W f;
        ZeroMemory(&f, sizeof(f));
        f.dbcc_size = sizeof(f);
        f.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        HidD_GetHidGuid(&f.dbcc_classguid);
        g.dev_notify = RegisterDeviceNotificationW(h, &f, DEVICE_NOTIFY_WINDOW_HANDLE);
        tray_add();
        SetCoalescableTimer(h, TIMER_TICK, 1000, NULL, 100);
        if (g.cfg_migrated)
            schedule_save(); /* write the corrected values back once */
        try_connect();
        return 0;
    }
    case WM_TIMER:
        switch (w) {
        case TIMER_TICK: on_tick(); break;
        case TIMER_POLL2: poll_finish(); break;
        case TIMER_SAVE: config_save(); break;
        case TIMER_CONNECT:
            KillTimer(h, TIMER_CONNECT);
            try_connect();
            if (!g.connected && g.reconnect_tries > 0) {
                g.reconnect_tries--;
                SetTimer(h, TIMER_CONNECT, 3000, NULL);
            }
            break;
        case TIMER_APPLY: KillTimer(h, TIMER_APPLY); apply_now(); break;
        case TIMER_RESUME: resume_step(); break;
        default: break;
        }
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMSUSPEND)
            on_suspend();
        else if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND)
            on_resume();
        return TRUE;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (w)
            on_session_end();
        return 0;
    case WM_DEVICECHANGE:
        on_devchange(w, l);
        return TRUE;
    case WM_APP_TRAY:
        tray_event(w, l);
        return 0;
    case WM_APP_SHOW:
        ui_show();
        return 0;
    case WM_APP_EXIT:
    case WM_CLOSE:
        app_exit();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDM_OPEN: ui_show(); break;
        case IDM_LIGHTS: g.cfg.light_on = !g.cfg.light_on; app_config_changed(true); ui_sync(); break;
        case IDM_POWER: g.cfg.power = !g.cfg.power; app_config_changed(true); ui_sync(); break;
        case IDM_EXIT: app_exit(); break;
        default:
            if (LOWORD(w) >= IDM_MODE_BASE && LOWORD(w) < IDM_MODE_BASE + CL_MODE_COUNT)
                app_set_mode(LOWORD(w) - IDM_MODE_BASE);
            break;
        }
        return 0;
    case WM_DESTROY:
        if (g.pwr_notify) UnregisterSuspendResumeNotification(g.pwr_notify);
        if (g.dev_notify) UnregisterDeviceNotification(g.dev_notify);
        g.pwr_notify = NULL;
        g.dev_notify = NULL;
        PostQuitMessage(0);
        return 0;
    default:
        if (g.msg_taskbar && m == g.msg_taskbar) { /* Explorer restarted */
            g.tray_added = false;
            tray_add();
            return 0;
        }
        break;
    }
    return DefWindowProcW(h, m, w, l);
}

/* ----------------------------------------------------------------- entry */

/* Asks a running Cooler Lite (the old name) to exit: two copies would fight over the cooler. */
static void stop_legacy_instance(void)
{
    HWND old = FindWindowW(CL_LEGACY_CLASS, NULL);
    if (!old)
        return;
    PostMessageW(old, WM_APP_EXIT, 0, 0); /* blocked by UIPI if it runs elevated and we don't */
    for (int t = 0; t < 30 && FindWindowW(CL_LEGACY_CLASS, NULL); t++)
        Sleep(100);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;
    (void)show;
    HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); /* no DLL planting */

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool tray_only = false, from_task = false;
    const WCHAR *cfg_override = NULL;
    for (int i = 1; argv && i < argc; i++) {
        if (autostart_is_helper_arg(argv[i])) { /* elevated helper: do one job and exit */
            int r = autostart_helper(argc - i, argv + i);
            LocalFree(argv);
            return r;
        } else if (!lstrcmpiW(argv[i], L"--uninstall")) {
            bool ok = app_uninstall(NULL);
            MessageBoxW(NULL, ok ? L"Updraft is stopped and no longer starts with Windows.\n\n"
                                   L"To finish, delete Updraft.exe and the folder %APPDATA%\\Updraft."
                                 : L"Updraft could not remove its startup task (permission refused).",
                        CL_APP_NAME, ok ? MB_ICONINFORMATION : MB_ICONWARNING);
            LocalFree(argv);
            return ok ? 0 : 1;
        } else if (!lstrcmpiW(argv[i], L"--tray")) {
            tray_only = true;
        } else if (!lstrcmpiW(argv[i], L"--from-task")) {
            from_task = true; /* never hand over again (on a standard account the task gives no admin) */
        } else if (!lstrcmpiW(argv[i], L"--config") && i + 1 < argc) {
            cfg_override = argv[++i];
        }
    }

    HANDLE mtx = CreateMutexW(NULL, FALSE, CL_MUTEX_NAME);
    DWORD mtx_err = GetLastError();
    /* ACCESS_DENIED = an elevated copy (started by the task) owns it */
    if ((mtx && mtx_err == ERROR_ALREADY_EXISTS) || (!mtx && mtx_err == ERROR_ACCESS_DENIED)) {
        HWND other = FindWindowW(CL_MAIN_CLASS, NULL);
        if (other && !tray_only)
            PostMessageW(other, WM_APP_SHOW, 0, 0);
        CloseHandle(mtx);
        if (argv) LocalFree(argv);
        return 0;
    }
    stop_legacy_instance();

    /* Started by hand without administrator rights: let the task start an elevated copy
     * (no prompt). Upgrading from Cooler Lite: offer to set that up, once. */
    g.elevated = process_elevated();
    if (!g.elevated && !from_task && !cfg_override) {
        bool usable = admin_task_usable();
        if (!usable) {
            WCHAR exe[MAX_PATH], declined[MAX_PATH], rec[MAX_PATH];
            DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
            bool asked = app_reg_get_str(L"SetupDeclined", declined, MAX_PATH) && n > 0 && !lstrcmpiW(exe, declined);
            bool moved = app_reg_get_str(L"TaskExe", rec, MAX_PATH) && n > 0 && lstrcmpiW(exe, rec) != 0;
            bool upgrade = !moved && legacy_settings_exist();
            if (n > 0 && n < MAX_PATH && !asked && (moved || upgrade)) {
                if (MessageBoxW(NULL, moved
                                ? L"Updraft was moved, so its administrator task points at the old place.\n\n"
                                  L"Windows asks for permission once to update it. After that, Updraft starts with "
                                  L"administrator rights without asking again.\n\nUpdate it now?"
                                : L"Updraft replaces Cooler Lite.\n\nWindows asks for permission once now. After that, "
                                  L"Updraft always starts with administrator rights without asking - at sign-in if "
                                  L"\"Start with Windows\" was on, and when you start it yourself - so it can read the "
                                  L"CPU temperature. Cooler Lite is removed from startup.\n\nSet this up now?",
                                CL_APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES)
                    usable = admin_task_install(NULL);
                if (!usable)
                    app_reg_set_str(L"SetupDeclined", exe); /* don't ask again for this exe */
            }
        }
        if (usable && handover_to_task(&mtx, !tray_only)) {
            if (argv) LocalFree(argv);
            return 0;
        }
    }
    g.mtx = mtx;
    legacy_cleanup();

    g.hinst = hi;
    g.elevated = process_elevated();
    g.dev.h = INVALID_HANDLE_VALUE;
    SetProcessShutdownParameters(0x3F0, 0); /* hear about shutdown early, while USB is still up */
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    config_init_path(cfg_override);
    config_load();
    cl_engine_init(&g.eng, &g.cfg);
    hid_init(&g.dev);
#ifndef CL_MOCK
    sensors_init();
#endif
    g.last_sensor_probe = GetTickCount64();
    g.msg_taskbar = RegisterWindowMessageW(L"TaskbarCreated");
    g.ico_on = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(IDI_TRAY_ON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                 GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    g.ico_off = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(IDI_TRAY_OFF), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                  GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_proc;
    wc.hInstance = hi;
    wc.lpszClassName = CL_MAIN_CLASS;
    if (!RegisterClassExW(&wc) || !ui_register(hi)) {
        if (argv) LocalFree(argv);
        return 1;
    }
    app_log(L"Started%ls, CPU sensor: %ls", g.elevated ? L" (administrator)" : L"",
#ifdef CL_MOCK
            L"mock"
#else
            sensors_cpu_source()
#endif
    );
    if (g.cfg_migrated)
        app_log(L"Settings from an older version updated for this cooler");
    autostart_refresh_runkey();
    /* hidden top-level window (not message-only): receives power + session broadcasts */
    HWND main = CreateWindowExW(WS_EX_TOOLWINDOW, CL_MAIN_CLASS, CL_APP_NAME, WS_POPUP, 0, 0, 0, 0, NULL, NULL, hi, NULL);
    if (!main) {
        if (argv) LocalFree(argv);
        return 1;
    }
    if (!tray_only)
        ui_show();
    app_set_eco();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g.ui && IsDialogMessageW(g.ui, &msg))
            continue;
        if (g.diag && IsDialogMessageW(g.diag, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    hid_close(&g.dev);
#ifndef CL_MOCK
    sensors_shutdown();
#endif
    if (g.mtx) CloseHandle(g.mtx);
    if (argv) LocalFree(argv);
    return 0;
}
