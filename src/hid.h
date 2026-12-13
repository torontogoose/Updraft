/* Updraft - HID transport for the cooler (Win32). */
#ifndef CL_HID_H
#define CL_HID_H

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

#define CL_HID_PATH_MAX 512

typedef struct {
    WCHAR path[CL_HID_PATH_MAX];
    USHORT vid, pid, version;
    USHORT usage_page, usage;
    USHORT in_len, out_len, feat_len; /* report lengths incl. report-ID byte */
} cl_hid_info_t;

typedef struct {
    HANDLE h;          /* INVALID_HANDLE_VALUE when closed */
    HANDLE ev;         /* manual-reset event for overlapped I/O */
    cl_hid_info_t info;
    LARGE_INTEGER last_cmd;
    DWORD last_error;
    bool probe_ok;     /* device answered the state query with a valid checksum */
} cl_hid_t;

void hid_init(cl_hid_t *d);
void hid_close(cl_hid_t *d);
bool hid_is_open(const cl_hid_t *d);

/* Finds and opens the cooler. vid/pid 0 = auto-detect: probe vendor-defined HID
 * collections that have an 8-byte feature report and keep the one that answers the
 * state query with a valid checksum. *state_ok tells whether `state` holds that answer. */
bool hid_find_and_open(cl_hid_t *d, unsigned vid, unsigned pid, uint8_t state[CL_PKT_LEN], bool *state_ok);

bool hid_send(cl_hid_t *d, const uint8_t pkt[CL_PKT_LEN]);   /* SET_REPORT (feature) */
bool hid_get(cl_hid_t *d, uint8_t out[CL_PKT_LEN]);          /* GET_REPORT (feature) */
/* Runs the 0x81 device-info query: 8-byte reply + input report payload. */
bool hid_read_info(cl_hid_t *d, uint8_t reply[CL_PKT_LEN], uint8_t *payload, int cap, int *got);

/* Lists every HID collection (diagnostics). Returns count written. */
int  hid_list(cl_hid_info_t *arr, int max);
bool hid_path_equal(const WCHAR *a, const WCHAR *b);

#endif
