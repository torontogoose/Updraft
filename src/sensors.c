#include "sensors.h"

#include <cpuid.h>
#include <math.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <string.h>

#include "resource.h"

/* ------------------------------------------------------------------ PawnIO */

#define PIO_DEVICE_TYPE      (41394u << 16)
#define IOCTL_PIO_LOAD       (PIO_DEVICE_TYPE | (0x821u << 2))
#define IOCTL_PIO_EXECUTE    (PIO_DEVICE_TYPE | (0x841u << 2))
#define PIO_FN_LEN           32

#define MSR_TEMPERATURE_TARGET   0x1A2
#define MSR_THERM_STATUS         0x19C
#define MSR_PACKAGE_THERM_STATUS 0x1B1
#define SMN_THM_TCON_CUR_TMP     0x00059800u

enum { CPU_NONE, CPU_INTEL, CPU_AMD, CPU_ACPI };

static int    s_cpu_src = CPU_NONE;
static HANDLE s_pio = INVALID_HANDLE_VALUE;
static HANDLE s_pci_mutex;
static int    s_tjmax = 100;
static bool   s_intel_pkg;
static bool   s_pio_denied, s_pio_present;
static double s_cpu_last = NAN;

static bool pio_exec(const char *fn, ULONG64 in, ULONG64 *out)
{
    BYTE buf[PIO_FN_LEN + sizeof(ULONG64)];
    memset(buf, 0, sizeof(buf));
    size_t n = strlen(fn);
    memcpy(buf, fn, n < PIO_FN_LEN - 1 ? n : PIO_FN_LEN - 1);
    memcpy(buf + PIO_FN_LEN, &in, sizeof(in));
    ULONG64 o = 0;
    DWORD got = 0;
    if (!DeviceIoControl(s_pio, IOCTL_PIO_EXECUTE, buf, sizeof(buf), &o, sizeof(o), &got, NULL) || got < sizeof(o))
        return false;
    *out = o;
    return true;
}

static bool pio_open_with_module(int res_id)
{
    HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_ACCESS_DENIED) {
            s_pio_denied = true;
            s_pio_present = true;
        }
        return false;
    }
    s_pio_present = true;
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(res_id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    void *blob = g ? LockResource(g) : NULL;
    DWORD size = r ? SizeofResource(NULL, r) : 0;
    DWORD got = 0;
    if (!blob || !size || !DeviceIoControl(h, IOCTL_PIO_LOAD, blob, size, NULL, 0, &got, NULL)) {
        CloseHandle(h);
        return false;
    }
    s_pio = h;
    return true;
}

static void pio_close(void)
{
    if (s_pio != INVALID_HANDLE_VALUE)
        CloseHandle(s_pio);
    s_pio = INVALID_HANDLE_VALUE;
}

static double intel_temp(void)
{
    ULONG64 v;
    if (s_intel_pkg) {
        if (!pio_exec("ioctl_read_msr", MSR_PACKAGE_THERM_STATUS, &v))
            return NAN;
        return (double)(s_tjmax - (int)((v >> 16) & 0x7F));
    }
    if (!pio_exec("ioctl_read_msr", MSR_THERM_STATUS, &v) || !(v & 0x80000000ull))
        return NAN;
    return (double)(s_tjmax - (int)((v >> 16) & 0x7F));
}

static double amd_temp(void)
{
    ULONG64 v = 0;
    bool ok = false;
    if (s_pci_mutex) {
        DWORD w = WaitForSingleObject(s_pci_mutex, 10);
        if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED)
            return s_cpu_last; /* another tool holds the PCI bus; reuse last value */
        ok = pio_exec("ioctl_read_smn", SMN_THM_TCON_CUR_TMP, &v);
        ReleaseMutex(s_pci_mutex);
    } else {
        ok = pio_exec("ioctl_read_smn", SMN_THM_TCON_CUR_TMP, &v);
    }
    if (!ok)
        return NAN;
    unsigned r = (unsigned)v;
    double t = (double)((r >> 21) & 0x7FF) * 0.125;
    if ((r & 0x80000u) || (r & 0x30000u) == 0x30000u) /* RANGE_SEL / TJ_SEL: -49 C offset */
        t -= 49.0;
    return t;
}

static bool valid_c(double t) { return !isnan(t) && t > 1.0 && t < 125.0; }

static void cpu_init_pawnio(void)
{
    unsigned a, b, c, d;
    char vendor[13] = { 0 };
    if (!__get_cpuid(0, &a, &b, &c, &d))
        return;
    unsigned max_leaf = a;
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    if (!__get_cpuid(1, &a, &b, &c, &d))
        return;
    unsigned family = (a >> 8) & 0xF;
    if (family == 0xF)
        family += (a >> 20) & 0xFF;

    if (strcmp(vendor, "GenuineIntel") == 0) {
        if (max_leaf < 6 || !__get_cpuid(6, &a, &b, &c, &d) || !(a & 1)) /* no digital thermal sensor */
            return;
        s_intel_pkg = (a & (1u << 6)) != 0;
        if (!pio_open_with_module(IDR_PAWN_INTEL))
            return;
        ULONG64 v;
        if (pio_exec("ioctl_read_msr", MSR_TEMPERATURE_TARGET, &v)) {
            int tj = (int)((v >> 16) & 0xFF);
            s_tjmax = (tj >= 60 && tj <= 125) ? tj : 100;
        }
        if (valid_c(intel_temp())) {
            s_cpu_src = CPU_INTEL;
            return;
        }
        pio_close();
    } else if (strcmp(vendor, "AuthenticAMD") == 0 || strcmp(vendor, "HygonGenuine") == 0) {
        if (family != 0x17 && family != 0x18 && family != 0x19 && family != 0x1A)
            return; /* pre-Zen: use ACPI */
        if (!pio_open_with_module(IDR_PAWN_AMD17))
            return;
        if (!s_pci_mutex) /* may be a re-probe: create it once */
            s_pci_mutex = CreateMutexW(NULL, FALSE, L"Global\\Access_PCI");
        if (!s_pci_mutex)
            s_pci_mutex = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, L"Global\\Access_PCI");
        if (valid_c(amd_temp())) {
            s_cpu_src = CPU_AMD;
            return;
        }
        pio_close();
    }
}

/* ------------------------------------------------------------ ACPI via PDH */

typedef PDH_STATUS(WINAPI *fnPdhOpenQueryW)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
typedef PDH_STATUS(WINAPI *fnPdhAddEnglishCounterW)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
typedef PDH_STATUS(WINAPI *fnPdhCollectQueryData)(PDH_HQUERY);
typedef PDH_STATUS(WINAPI *fnPdhGetFormattedCounterArrayW)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
typedef PDH_STATUS(WINAPI *fnPdhCloseQuery)(PDH_HQUERY);

static HMODULE s_pdh;
static fnPdhCollectQueryData s_PdhCollect;
static fnPdhGetFormattedCounterArrayW s_PdhGetArray;
static fnPdhCloseQuery s_PdhClose;
static PDH_HQUERY s_query;
static PDH_HCOUNTER s_counter;
static bool s_tenths;
static BYTE *s_pdh_buf;
static DWORD s_pdh_cap;

static double acpi_temp(void)
{
    if (!s_query || s_PdhCollect(s_query) != ERROR_SUCCESS)
        return NAN;
    for (int attempt = 0; attempt < 2; attempt++) {
        DWORD size = s_pdh_cap, count = 0;
        PDH_STATUS st = s_PdhGetArray(s_counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count,
                                      (PPDH_FMT_COUNTERVALUE_ITEM_W)s_pdh_buf);
        if (st == (PDH_STATUS)PDH_MORE_DATA) {
            if (size == 0 || size > 256 * 1024)
                return NAN;
            BYTE *nb = s_pdh_buf ? HeapReAlloc(GetProcessHeap(), 0, s_pdh_buf, size)
                                 : HeapAlloc(GetProcessHeap(), 0, size);
            if (!nb)
                return NAN;
            s_pdh_buf = nb;
            s_pdh_cap = size;
            continue;
        }
        if (st != ERROR_SUCCESS || !s_pdh_buf)
            return NAN;
        PPDH_FMT_COUNTERVALUE_ITEM_W items = (PPDH_FMT_COUNTERVALUE_ITEM_W)s_pdh_buf;
        double best = NAN;
        for (DWORD i = 0; i < count; i++) {
            if (items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && items[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA)
                continue;
            double k = items[i].FmtValue.doubleValue;
            double cdeg = (s_tenths ? k / 10.0 : k) - 273.15;
            if (valid_c(cdeg) && (isnan(best) || cdeg > best))
                best = cdeg;
        }
        return best;
    }
    return NAN;
}

static void acpi_close(void)
{
    if (s_query && s_PdhClose)
        s_PdhClose(s_query);
    s_query = NULL;
    if (s_pdh)
        FreeLibrary(s_pdh);
    s_pdh = NULL;
    if (s_pdh_buf)
        HeapFree(GetProcessHeap(), 0, s_pdh_buf);
    s_pdh_buf = NULL;
    s_pdh_cap = 0;
}

static void cpu_init_acpi(void)
{
    s_pdh = LoadLibraryExW(L"pdh.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!s_pdh)
        return;
    fnPdhOpenQueryW open = (fnPdhOpenQueryW)(void *)GetProcAddress(s_pdh, "PdhOpenQueryW");
    fnPdhAddEnglishCounterW add = (fnPdhAddEnglishCounterW)(void *)GetProcAddress(s_pdh, "PdhAddEnglishCounterW");
    s_PdhCollect = (fnPdhCollectQueryData)(void *)GetProcAddress(s_pdh, "PdhCollectQueryData");
    s_PdhGetArray = (fnPdhGetFormattedCounterArrayW)(void *)GetProcAddress(s_pdh, "PdhGetFormattedCounterArrayW");
    s_PdhClose = (fnPdhCloseQuery)(void *)GetProcAddress(s_pdh, "PdhCloseQuery");
    if (!open || !add || !s_PdhCollect || !s_PdhGetArray || !s_PdhClose || open(NULL, 0, &s_query) != ERROR_SUCCESS) {
        s_query = NULL;
        acpi_close();
        return;
    }
    s_tenths = true;
    if (add(s_query, L"\\Thermal Zone Information(*)\\High Precision Temperature", 0, &s_counter) != ERROR_SUCCESS) {
        s_tenths = false;
        if (add(s_query, L"\\Thermal Zone Information(*)\\Temperature", 0, &s_counter) != ERROR_SUCCESS) {
            acpi_close();
            return;
        }
    }
    if (valid_c(acpi_temp()))
        s_cpu_src = CPU_ACPI;
    else
        acpi_close();
}

/* ------------------------------------------------------- GPU via D3DKMT */

typedef UINT D3DKMT_HANDLE;
typedef LONG NTSTATUS_;
typedef struct { D3DKMT_HANDLE hAdapter; LUID AdapterLuid; ULONG NumOfSources; BOOL bPrecisePresentRegionsPreferred; } KMT_ADAPTERINFO;
typedef struct { ULONG NumAdapters; KMT_ADAPTERINFO *pAdapters; } KMT_ENUMADAPTERS2;
typedef struct { D3DKMT_HANDLE hAdapter; int Type; void *pPrivateDriverData; UINT PrivateDriverDataSize; } KMT_QUERYADAPTERINFO;
typedef struct { D3DKMT_HANDLE hAdapter; } KMT_CLOSEADAPTER;
typedef struct {
    UINT32 PhysicalAdapterIndex;
    ULONGLONG MemoryFrequency, MaxMemoryFrequency, MaxMemoryFrequencyOC, MemoryBandwidth, PCIEBandwidth;
    ULONG FanRPM, Power, Temperature; /* Temperature in 0.1 C */
    UCHAR PowerStateOverride;
} KMT_ADAPTER_PERFDATA;
#define KMTQAITYPE_ADAPTERPERFDATA 62
#define MAX_GPUS 8

typedef NTSTATUS_(APIENTRY *fnEnum2)(KMT_ENUMADAPTERS2 *);
typedef NTSTATUS_(APIENTRY *fnQuery)(const KMT_QUERYADAPTERINFO *);
typedef NTSTATUS_(APIENTRY *fnClose)(const KMT_CLOSEADAPTER *);

static fnEnum2 s_Enum2;
static fnQuery s_Query;
static fnClose s_CloseAd;
static D3DKMT_HANDLE s_gpu[MAX_GPUS];
static bool s_gpu_unsupported[MAX_GPUS];
static int s_ngpu;
static int s_gpu_refresh;
static bool s_gpu_seen;

static void gpu_release(void)
{
    for (int i = 0; i < s_ngpu; i++) {
        KMT_CLOSEADAPTER ca = { s_gpu[i] };
        s_CloseAd(&ca);
    }
    s_ngpu = 0;
}

static void gpu_enumerate(void)
{
    gpu_release();
    KMT_ENUMADAPTERS2 en = { 0, NULL };
    if (s_Enum2(&en) != 0 || en.NumAdapters == 0)
        return;
    KMT_ADAPTERINFO info[16];
    if (en.NumAdapters > 16)
        en.NumAdapters = 16;
    en.pAdapters = info;
    if (s_Enum2(&en) != 0) /* also fails if adapters were added in between; retried later */
        return;
    for (ULONG i = 0; i < en.NumAdapters; i++) {
        if (s_ngpu < MAX_GPUS) {
            s_gpu_unsupported[s_ngpu] = false;
            s_gpu[s_ngpu++] = info[i].hAdapter;
        } else {
            KMT_CLOSEADAPTER ca = { info[i].hAdapter };
            s_CloseAd(&ca);
        }
    }
}

static double gpu_temp(void)
{
    if (!s_Enum2)
        return NAN;
    if (s_ngpu == 0 || ++s_gpu_refresh >= 60) { /* pick up hot-plugged / reset adapters */
        s_gpu_refresh = 0;
        gpu_enumerate();
    }
    double best = NAN;
    bool failed = false;
    for (int i = 0; i < s_ngpu; i++) {
        if (s_gpu_unsupported[i])
            continue;
        KMT_ADAPTER_PERFDATA pd;
        memset(&pd, 0, sizeof(pd));
        KMT_QUERYADAPTERINFO q = { s_gpu[i], KMTQAITYPE_ADAPTERPERFDATA, &pd, sizeof(pd) };
        NTSTATUS_ st = s_Query(&q);
        if (st != 0) {
            if (st == (NTSTATUS_)0xC0000008) /* STATUS_INVALID_HANDLE: adapter went away */
                failed = true;
            else /* e.g. software adapter without perf data: skip until the next refresh */
                s_gpu_unsupported[i] = true;
            continue;
        }
        double t = pd.Temperature / 10.0;
        if (valid_c(t)) {
            s_gpu_seen = true;
            if (isnan(best) || t > best)
                best = t;
        }
    }
    if (failed)
        s_gpu_refresh = 60; /* re-enumerate next time */
    return best;
}

static void gpu_init(void)
{
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi)
        return;
    s_Enum2 = (fnEnum2)(void *)GetProcAddress(gdi, "D3DKMTEnumAdapters2");
    s_Query = (fnQuery)(void *)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
    s_CloseAd = (fnClose)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
    if (!s_Enum2 || !s_Query || !s_CloseAd) {
        s_Enum2 = NULL;
        return;
    }
    gpu_enumerate();
}

/* ------------------------------------------------------------------ API */

void sensors_init(void)
{
    cpu_init_pawnio();
    if (s_cpu_src == CPU_NONE)
        cpu_init_acpi();
    gpu_init();
}

void sensors_shutdown(void)
{
    pio_close();
    if (s_pci_mutex)
        CloseHandle(s_pci_mutex);
    s_pci_mutex = NULL;
    acpi_close();
    if (s_Enum2)
        gpu_release();
    s_cpu_src = CPU_NONE;
}

void sensors_read(double *cpu, double *gpu)
{
    double c = NAN;
    switch (s_cpu_src) {
    case CPU_INTEL: c = intel_temp(); break;
    case CPU_AMD:   c = amd_temp(); break;
    case CPU_ACPI:  c = acpi_temp(); break;
    default: break;
    }
    if (!valid_c(c))
        c = NAN;
    s_cpu_last = c;
    *cpu = c;
    *gpu = gpu_temp();
}

const WCHAR *sensors_cpu_source(void)
{
    switch (s_cpu_src) {
    case CPU_INTEL: return s_intel_pkg ? L"PawnIO, Intel package" : L"PawnIO, Intel core";
    case CPU_AMD:   return L"PawnIO, AMD Tctl";
    case CPU_ACPI:  return L"ACPI thermal zone";
    default:        return L"none";
    }
}

const WCHAR *sensors_gpu_source(void)
{
    if (!s_Enum2) return L"unavailable";
    return s_gpu_seen ? L"Windows GPU perf data" : L"Windows GPU perf data (idle/asleep)";
}

/* PawnIO may be installed while the app runs: look for it again until it shows up.
 * Cheap (a failed CreateFile on a missing device). Returns true if the CPU sensor
 * situation changed (a sensor appeared, or the driver appeared but needs admin). */
bool sensors_reprobe(void)
{
    if (s_cpu_src != CPU_NONE || s_pio_present)
        return false;
    cpu_init_pawnio();
    return s_cpu_src != CPU_NONE || s_pio_present;
}

bool sensors_cpu_missing(void) { return s_cpu_src == CPU_NONE; }

bool sensors_pawnio_needs_admin(void) { return s_pio_denied && s_cpu_src != CPU_INTEL && s_cpu_src != CPU_AMD; }
bool sensors_pawnio_installed(void) { return s_pio_present; }
