#include "hid.h"

#include <winioctl.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
#include <string.h>

#define IO_TIMEOUT_MS   250 /* the original uses 100 ms on the USB transfer */
#define CMD_GAP_MS      10  /* the original waits 10 ms before every command */
#define QUERY_DELAY_MS  12  /* and 10 ms between a query and reading the answer */

static LARGE_INTEGER s_qpf;

void hid_init(cl_hid_t *d)
{
    memset(d, 0, sizeof(*d));
    d->h = INVALID_HANDLE_VALUE;
    d->ev = NULL;
    if (!s_qpf.QuadPart)
        QueryPerformanceFrequency(&s_qpf);
}

bool hid_is_open(const cl_hid_t *d)
{
    return d->h != INVALID_HANDLE_VALUE;
}

void hid_close(cl_hid_t *d)
{
    if (d->h != INVALID_HANDLE_VALUE) {
        CancelIoEx(d->h, NULL);
        CloseHandle(d->h);
    }
    if (d->ev)
        CloseHandle(d->ev);
    d->h = INVALID_HANDLE_VALUE;
    d->ev = NULL;
    d->probe_ok = false;
}

bool hid_path_equal(const WCHAR *a, const WCHAR *b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

/* Waits until at least CMD_GAP_MS passed since the previous command. */
static void pace(cl_hid_t *d)
{
    if (!d->last_cmd.QuadPart || !s_qpf.QuadPart)
        return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    LONGLONG ms = (now.QuadPart - d->last_cmd.QuadPart) * 1000 / s_qpf.QuadPart;
    if (ms >= 0 && ms < CMD_GAP_MS)
        Sleep((DWORD)(CMD_GAP_MS - ms));
}

static void stamp(cl_hid_t *d)
{
    QueryPerformanceCounter(&d->last_cmd);
}

/* DeviceIoControl / ReadFile with a hard timeout (overlapped handle). */
static bool wait_io(cl_hid_t *d, OVERLAPPED *ov, BOOL started, DWORD *got)
{
    if (!started) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            d->last_error = err;
            return false;
        }
        if (WaitForSingleObject(d->ev, IO_TIMEOUT_MS) != WAIT_OBJECT_0) {
            CancelIoEx(d->h, ov);
            GetOverlappedResult(d->h, ov, got, TRUE); /* wait for the cancel to land */
            d->last_error = ERROR_TIMEOUT;
            return false;
        }
    }
    if (!GetOverlappedResult(d->h, ov, got, FALSE)) {
        d->last_error = GetLastError();
        return false;
    }
    return true;
}

static bool feature_io(cl_hid_t *d, bool set, uint8_t *buf, DWORD len)
{
    OVERLAPPED ov;
    DWORD got = 0;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = d->ev;
    ResetEvent(d->ev);
    BOOL ok;
    if (set)
        ok = DeviceIoControl(d->h, IOCTL_HID_SET_FEATURE, buf, len, NULL, 0, &got, &ov);
    else /* same in/out buffer as libusb's HID backend: byte 0 = report ID */
        ok = DeviceIoControl(d->h, IOCTL_HID_GET_FEATURE, buf, len, buf, len, &got, &ov);
    return wait_io(d, &ov, ok, &got);
}

bool hid_send(cl_hid_t *d, const uint8_t pkt[CL_PKT_LEN])
{
    uint8_t buf[80];
    DWORD len = d->info.feat_len;
    if (!hid_is_open(d) || len < CL_PKT_LEN + 1 || len > sizeof(buf))
        return false;
    memset(buf, 0, len);
    buf[0] = 0; /* no report ID */
    memcpy(buf + 1, pkt, CL_PKT_LEN);
    pace(d);
    bool ok = feature_io(d, true, buf, len);
    stamp(d);
    return ok;
}

bool hid_get(cl_hid_t *d, uint8_t out[CL_PKT_LEN])
{
    uint8_t buf[80];
    DWORD len = d->info.feat_len;
    if (!hid_is_open(d) || len < CL_PKT_LEN + 1 || len > sizeof(buf))
        return false;
    memset(buf, 0, len);
    bool ok = feature_io(d, false, buf, len);
    stamp(d);
    if (ok)
        memcpy(out, buf + 1, CL_PKT_LEN);
    return ok;
}

static bool query(cl_hid_t *d, uint8_t cmd, uint8_t reply[CL_PKT_LEN])
{
    uint8_t q[CL_PKT_LEN];
    cl_query(cmd, q);
    if (!hid_send(d, q))
        return false;
    Sleep(QUERY_DELAY_MS);
    return hid_get(d, reply);
}

bool hid_read_info(cl_hid_t *d, uint8_t reply[CL_PKT_LEN], uint8_t *payload, int cap, int *got)
{
    *got = 0;
    if (!hid_is_open(d))
        return false;
    HidD_FlushQueue(d->h); /* drop stale input reports */
    if (!query(d, CL_CMD_QUERY_INFO, reply))
        return false;
    DWORD in_len = d->info.in_len;
    if (in_len == 0 || in_len > 1024)
        return true; /* no input report on this collection */
    uint8_t buf[1024];
    OVERLAPPED ov;
    DWORD n = 0;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = d->ev;
    ResetEvent(d->ev);
    BOOL ok = ReadFile(d->h, buf, in_len, &n, &ov);
    if (!wait_io(d, &ov, ok, &n))
        return true; /* the 8-byte reply still counts */
    if (n > 1) {
        int c = (int)n - 1; /* skip report-ID byte */
        if (c > cap) c = cap;
        memcpy(payload, buf + 1, (size_t)c);
        *got = c;
    }
    return true;
}

/* Reads attributes and caps of one HID collection path (opened without access rights). */
static bool describe(const WCHAR *path, cl_hid_info_t *out)
{
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool ok = false;
    HIDD_ATTRIBUTES attr;
    attr.Size = sizeof(attr);
    PHIDP_PREPARSED_DATA ppd = NULL;
    if (HidD_GetAttributes(h, &attr) && HidD_GetPreparsedData(h, &ppd)) {
        HIDP_CAPS caps;
        if (HidP_GetCaps(ppd, &caps) == HIDP_STATUS_SUCCESS) {
            memset(out, 0, sizeof(*out));
            lstrcpynW(out->path, path, CL_HID_PATH_MAX);
            out->vid = attr.VendorID;
            out->pid = attr.ProductID;
            out->version = attr.VersionNumber;
            out->usage_page = caps.UsagePage;
            out->usage = caps.Usage;
            out->in_len = caps.InputReportByteLength;
            out->out_len = caps.OutputReportByteLength;
            out->feat_len = caps.FeatureReportByteLength;
            ok = true;
        }
        HidD_FreePreparsedData(ppd);
    }
    CloseHandle(h);
    return ok;
}

typedef bool (*visit_fn)(const cl_hid_info_t *info, void *ctx); /* return false to stop */

static void enum_hid(visit_fn fn, void *ctx)
{
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return;
    SP_DEVICE_INTERFACE_DATA ifd;
    ifd.cbSize = sizeof(ifd);
    union {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W d;
        BYTE raw[sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) + CL_HID_PATH_MAX * sizeof(WCHAR)];
    } det;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &ifd); i++) {
        DWORD need = 0;
        det.d.cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, &det.d, sizeof(det), &need, NULL))
            continue; /* includes paths too long for our buffer */
        cl_hid_info_t info;
        if (describe(det.d.DevicePath, &info) && !fn(&info, ctx))
            break;
    }
    SetupDiDestroyDeviceInfoList(set);
}

typedef struct {
    cl_hid_info_t *arr;
    int max, n;
} list_ctx;

static bool list_visit(const cl_hid_info_t *info, void *ctx)
{
    list_ctx *l = (list_ctx *)ctx;
    if (l->n < l->max)
        l->arr[l->n++] = *info;
    return l->n < l->max;
}

int hid_list(cl_hid_info_t *arr, int max)
{
    list_ctx l = { arr, max, 0 };
    enum_hid(list_visit, &l);
    return l.n;
}

#define MAX_CANDIDATES 16

typedef struct {
    unsigned vid, pid;
    cl_hid_info_t cand[MAX_CANDIDATES];
    int n;
} find_ctx;

static bool find_visit(const cl_hid_info_t *info, void *ctx)
{
    find_ctx *f = (find_ctx *)ctx;
    bool match;
    if (f->vid || f->pid) /* known cooler: any collection of it with a usable feature report */
        match = info->vid == f->vid && info->pid == f->pid && info->feat_len >= CL_PKT_LEN + 1 && info->feat_len <= 65;
    else /* auto-detect: only collections that look exactly like a llano cooler */
        match = cl_autodetect_match(info->vid, info->usage_page, info->feat_len);
    if (match && f->n < MAX_CANDIDATES)
        f->cand[f->n++] = *info;
    return f->n < MAX_CANDIDATES;
}

static bool open_rw(cl_hid_t *d, const cl_hid_info_t *info)
{
    HANDLE h = CreateFileW(info->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        d->last_error = GetLastError();
        return false;
    }
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ev) {
        d->last_error = GetLastError();
        CloseHandle(h);
        return false;
    }
    d->h = h;
    d->ev = ev;
    d->info = *info;
    d->last_cmd.QuadPart = 0;
    d->probe_ok = false;
    return true;
}

bool hid_find_and_open(cl_hid_t *d, unsigned vid, unsigned pid, uint8_t state[CL_PKT_LEN], bool *state_ok)
{
    *state_ok = false;
    hid_close(d);
    find_ctx f;
    memset(&f, 0, sizeof(f));
    f.vid = vid;
    f.pid = pid;
    enum_hid(find_visit, &f);
    int fallback = -1;
    for (int i = 0; i < f.n; i++) {
        if (!open_rw(d, &f.cand[i]))
            continue;
        uint8_t r[CL_PKT_LEN];
        for (int attempt = 0; attempt < 2; attempt++) {
            if (query(d, CL_CMD_QUERY_STATE, r) && cl_checksum_ok(r)) {
                memcpy(state, r, CL_PKT_LEN);
                *state_ok = true;
                d->probe_ok = true;
                return true;
            }
        }
        if (fallback < 0)
            fallback = i;
        hid_close(d);
    }
    /* The user named this device: keep its first openable collection even if it
     * does not answer queries (commands may still work). Never for auto-detect. */
    if ((vid || pid) && fallback >= 0 && open_rw(d, &f.cand[fallback]))
        return true;
    return false;
}
