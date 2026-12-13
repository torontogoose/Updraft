/* Updraft - CPU / GPU temperature sources (Win32).
 * CPU: PawnIO driver (exact package temperature on Intel and AMD Zen, needs the
 *      free signed PawnIO driver and admin rights) -> ACPI thermal zones (no driver).
 * GPU: Windows' own WDDM adapter perf data (what Task Manager shows): works for
 *      NVIDIA, AMD and Intel without vendor SDKs and does not wake a sleeping dGPU. */
#ifndef CL_SENSORS_H
#define CL_SENSORS_H

#include <windows.h>
#include <stdbool.h>

void sensors_init(void);
void sensors_shutdown(void);
void sensors_read(double *cpu_c, double *gpu_c); /* NAN when unavailable */
const WCHAR *sensors_cpu_source(void);
const WCHAR *sensors_gpu_source(void);
bool sensors_pawnio_needs_admin(void); /* PawnIO is installed but this process may not use it */
bool sensors_pawnio_installed(void);
bool sensors_reprobe(void);     /* call every ~30 s; true if the CPU sensor situation changed */
bool sensors_cpu_missing(void); /* no CPU temperature source at all */

#endif
