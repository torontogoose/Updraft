/* Updraft - administrator rights without prompts, and start with Windows.
 *
 * One Task Scheduler task ("Updraft") runs the app with the highest rights the user has,
 * without a UAC prompt. Windows asks once, when the task is set up. After that it is used
 * for every start: at sign-in (its logon trigger = "Start with Windows"), and when the
 * user starts the app by hand (a normal start hands over to the task and exits).
 * The task's security descriptor lets the user run and read it, but not change it.
 * Administrator rights are what the PawnIO driver needs for CPU temperatures.
 * Fallback when elevation is refused: the HKCU Run key (no admin rights). */
#ifndef CL_AUTOSTART_H
#define CL_AUTOSTART_H

#include <windows.h>
#include <stdbool.h>

bool process_elevated(void);

/* The task exists and was set up for this exe (recorded in HKCU\Software\Updraft). */
bool admin_task_usable(void);
/* Starts the task (no prompt). True if Task Scheduler accepted it. */
bool admin_task_run(void);
/* Sets the task up for this exe, keeping "Start with Windows" as it is (or as Cooler Lite
 * had it). Shows one UAC prompt unless already elevated. */
bool admin_task_install(HWND owner);

bool autostart_enabled(void);
/* Changes "Start with Windows"; may show one UAC prompt. Turning it off keeps the task
 * (so manual starts keep their administrator rights). *used_fallback = true when only the
 * Run key could be used. */
bool autostart_set(HWND owner, bool enable, bool *used_fallback);
/* Re-points an existing Run-key entry at this exe (after the app was moved). */
void autostart_refresh_runkey(void);

/* Cooler Lite (the old name): removes its Run value; when elevated also its logon task. */
void legacy_cleanup(void);
bool legacy_task_exists(void);

/* Removes the task, the Run key entries and HKCU\Software\Updraft (one UAC prompt). */
bool app_uninstall(HWND owner);

/* Executed inside the elevated helper instance; argv after the program name. */
int  autostart_helper(int argc, WCHAR **argv);
bool autostart_is_helper_arg(const WCHAR *arg);

/* HKCU\Software\Updraft values */
bool app_reg_get_str(const WCHAR *name, WCHAR *out, DWORD cap);
void app_reg_set_str(const WCHAR *name, const WCHAR *val);

#endif
