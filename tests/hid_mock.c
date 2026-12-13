/* Test double for hid.c: a simulated cooler firmware.
 * CL_MOCK_LOG  = file receiving one line per USB event ("SET xx..", "QUERY 80", "OPEN", ...)
 * CL_MOCK_CTL  = file with commands applied on the next USB access, then deleted:
 *                dial N | effect N | color N | power N | unplug | plug */
#include "hid.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static struct {
    bool init, plugged;
    uint8_t mode, speed, on, lon, lmode, lcolor, lspeed, lpow;
} fw;

static void fw_init(void)
{
    if (fw.init) return;
    fw.init = true;
    fw.plugged = true;
    fw.mode = 0; fw.speed = 40; fw.on = 0 /* byte2: 0 = on, like a real V12 Ultra */; fw.lon = 0 /* bit 7: 0 = lights on */; fw.lmode = 1; fw.lcolor = 2; fw.lspeed = 3; fw.lpow = 80;
}

static void mlog(const char *fmt, ...)
{
    char path[MAX_PATH];
    if (!GetEnvironmentVariableA("CL_MOCK_LOG", path, MAX_PATH)) return;
    FILE *f = fopen(path, "ab");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputs("\r\n", f);
    fclose(f);
}

static void read_ctl(void)
{
    char path[MAX_PATH];
    if (!GetEnvironmentVariableA("CL_MOCK_CTL", path, MAX_PATH)) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf(line, "dial %d", &v) == 1) { fw.mode = 0; fw.speed = (uint8_t)v; mlog("EVENT dial %d", v); }
        else if (sscanf(line, "effect %d", &v) == 1) { fw.lmode = (uint8_t)v; mlog("EVENT effect %d", v); }
        else if (sscanf(line, "color %d", &v) == 1) { fw.lcolor = (uint8_t)v; mlog("EVENT color %d", v); }
        else if (sscanf(line, "power %d", &v) == 1) { fw.on = (uint8_t)v; mlog("EVENT power %d", v); }
        else if (!strncmp(line, "unplug", 6)) { fw.plugged = false; mlog("EVENT unplug"); }
        else if (!strncmp(line, "plug", 4)) { fw.plugged = true; mlog("EVENT plug"); }
    }
    fclose(f);
    DeleteFileA(path);
}

static void fw_state(uint8_t out[CL_PKT_LEN])
{
    cl_state_t s = { fw.mode, fw.speed, fw.on, fw.lon, fw.lmode, fw.lcolor, fw.lspeed, fw.lpow };
    cl_encode(&s, out);
    out[0] = (uint8_t)(fw.mode == 1 ? 0x80 : 0x88); /* like a real V12 Ultra: 0x88 = the dial took over */
    out[7] = cl_checksum(out);
}

void hid_init(cl_hid_t *d)
{
    memset(d, 0, sizeof(*d));
    d->h = INVALID_HANDLE_VALUE;
}

bool hid_is_open(const cl_hid_t *d) { return d->h != INVALID_HANDLE_VALUE; }

void hid_close(cl_hid_t *d)
{
    if (d->h != INVALID_HANDLE_VALUE) mlog("CLOSE");
    d->h = INVALID_HANDLE_VALUE;
    d->probe_ok = false;
}

bool hid_path_equal(const WCHAR *a, const WCHAR *b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

bool hid_find_and_open(cl_hid_t *d, unsigned vid, unsigned pid, uint8_t state[CL_PKT_LEN], bool *state_ok)
{
    fw_init();
    read_ctl();
    *state_ok = false;
    if (!fw.plugged) return false;
    if ((vid || pid) && (vid != 0x374A || pid != 0xB101)) return false;
    memset(&d->info, 0, sizeof(d->info));
    lstrcpyW(d->info.path, L"\\\\?\\hid#vid_374a&pid_b101#mock");
    d->info.vid = 0x374A; d->info.pid = 0xB101; d->info.version = 0x0200;
    d->info.usage_page = 0xFF00; d->info.usage = 1;
    d->info.in_len = 65; d->info.feat_len = 9;
    d->h = (HANDLE)(INT_PTR)0x1234;
    mlog("QUERY 80");
    fw_state(state);
    *state_ok = true;
    d->probe_ok = true;
    mlog("OPEN");
    return true;
}

bool hid_send(cl_hid_t *d, const uint8_t p[CL_PKT_LEN])
{
    /* user actions (dial, buttons, cable) happen asynchronously; the app can only learn
     * about them by reading, so they are applied at reads (and unplug at any access) */
    if (!hid_is_open(d) || !fw.plugged) { mlog("FAIL send"); return false; }
    if (!cl_checksum_ok(p)) { mlog("BADPKT"); return true; }
    if (p[0] == CL_CMD_QUERY_STATE || p[0] == CL_CMD_QUERY_INFO) { mlog("QUERY %02X", p[0]); return true; }
    fw.mode = p[0]; fw.speed = p[1]; fw.on = p[2];
    fw.lon = (uint8_t)(p[3] >> 7); fw.lmode = (uint8_t)(p[3] & 0x7F);
    fw.lcolor = p[4]; fw.lspeed = p[5]; fw.lpow = p[6];
    mlog("SET %02X %02X %02X %02X %02X %02X %02X %02X", p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
    return true;
}

bool hid_get(cl_hid_t *d, uint8_t out[CL_PKT_LEN])
{
    read_ctl();
    if (!hid_is_open(d) || !fw.plugged) { mlog("FAIL get"); return false; }
    fw_state(out);
    return true;
}

bool hid_read_info(cl_hid_t *d, uint8_t reply[CL_PKT_LEN], uint8_t *payload, int cap, int *got)
{
    if (!hid_is_open(d)) return false;
    fw_state(reply);
    const char *txt = "V12U-FW 1.02";
    int n = (int)strlen(txt);
    if (n > cap) n = cap;
    memcpy(payload, txt, (size_t)n);
    *got = n;
    mlog("INFO");
    return true;
}

int hid_list(cl_hid_info_t *arr, int max)
{
    if (max < 1) return 0;
    memset(arr, 0, sizeof(*arr));
    lstrcpyW(arr->path, L"\\\\?\\hid#vid_374a&pid_b101#mock");
    arr->vid = 0x374A; arr->pid = 0xB101; arr->usage_page = 0xFF00; arr->usage = 1; arr->in_len = 65; arr->feat_len = 9;
    return 1;
}
