/* Updraft - shared application state (Win32). Single UI thread; no locking needed. */
#ifndef CL_APP_H
#define CL_APP_H

#include <windows.h>
#include <stdbool.h>

#include "config.h"
#include "engine.h"
#include "hid.h"

#define CL_MAIN_CLASS   L"Updraft.Controller"
#define CL_UI_CLASS     L"Updraft.Settings"
#define CL_DIAG_CLASS   L"Updraft.Diagnostics"
#define CL_CURVE_CLASS  L"Updraft.Curve"
#define CL_MUTEX_NAME   L"Local\\Updraft.SingleInstance"
#define CL_LEGACY_CLASS L"CoolerLite.Controller" /* the same app under its old name */

#define WM_APP_TRAY     (WM_APP + 1)
#define WM_APP_SHOW     (WM_APP + 2)
#define WM_APP_EXIT     (WM_APP + 3)

#define TIMER_TICK      1
#define TIMER_POLL2     2
#define TIMER_SAVE      3
#define TIMER_CONNECT   4
#define TIMER_APPLY     5
#define TIMER_RESUME    6

#define LOG_LINES       40
#define LOG_LEN         128
#define MAX_HID_LIST    32

typedef struct {
    HINSTANCE hinst;
    HWND main, ui, diag;
    cl_config_t cfg;
    cl_engine_t eng;
    cl_hid_t dev;
    WCHAR cfg_path[MAX_PATH];
    bool cfg_custom_path;
    bool connected, poll_pending, sleeping, session_ending, exiting, no_exit_packet, save_pending;
    ULONGLONG last_poll, last_read, last_connect_try;
    int resume_tries;
    int reconnect_tries;
    bool elevated;
    bool eco;
    UINT msg_taskbar;
    bool tray_added;
    HICON ico_on, ico_off;
    WCHAR tip[128];
    ULONGLONG tip_time;
    HPOWERNOTIFY pwr_notify;
    HDEVNOTIFY dev_notify;
    WCHAR log[LOG_LINES][LOG_LEN];
    int log_head, log_count;
    unsigned sends, polls, failures;
    bool mythcool_running, legacy_running;
    HANDLE mtx;                        /* single-instance mutex */
    cl_hid_info_t hidlist[MAX_HID_LIST];
    int nhid;
    bool hidlist_valid;
    bool cfg_migrated;                 /* settings file from an older version was updated */
    uint8_t prev_raw[CL_PKT_LEN];      /* previous reply, to log changes the cooler made itself */
    bool have_prev_raw, sent_since_read;
    ULONGLONG last_raw_log, last_sensor_probe;
    uint8_t info_reply[CL_PKT_LEN];
    uint8_t info_payload[64];
    int info_len;
    bool info_valid;
} app_t;

extern app_t g;

/* main.c */
void fmtw(WCHAR *buf, int cap, const WCHAR *fmt, ...);
void app_log(const WCHAR *fmt, ...);
void app_config_changed(bool apply_immediately);
void app_set_mode(int mode);
void app_exit(void);
void app_restart_elevated(void);
void app_install_pawnio(void);
void app_rescan(bool forget);
void app_read_info(void);
void app_set_eco(void);
const WCHAR *app_mode_name(int mode);

/* ui.c */
bool ui_register(HINSTANCE hi);
void ui_show(void);
void ui_refresh(void);
void ui_sync(void);
void diag_show(void);
void diag_refresh(void);
void tray_add(void);
void tray_remove(void);
void tray_update(bool force);
void tray_event(WPARAM wp, LPARAM lp);

#endif
