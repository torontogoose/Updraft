/* Updraft - llano V12 Ultra ("LapFan") USB HID protocol.
 *
 * Recovered from GPP_USB_Center.exe 1.1.3.109 (Myth.cool 2.1.80.703):
 *   - every message is 8 bytes, sent as a HID class SET_REPORT (bmRequestType 0x21,
 *     bRequest 0x09) and read back with GET_REPORT (0xA1, 0x01); the same wValue is
 *     used for both, which on Windows means a Feature report without a report ID.
 *   - byte 7 is a one's-complement checksum: ~(b0 + b1 + ... + b6) & 0xFF.
 *   - SET:   [mode_ctl, speed, on_off, (light_on << 7) | light_mode,
 *             light_color, light_speed, light_power, checksum]
 *   - QUERY: [0x80, 0, 0, 0, 0, 0, 0, 0x7F]  then GET returns the SET layout,
 *            where fan_mode = (byte0 != 0x80). Measured on a real V12 Ultra: 0x80 =
 *            the app drives the fan (byte1 = the commanded speed), 0x88 = the dial
 *            took over (byte1 = dial value 1..100). byte2 0 = on; byte3 bit 7 0 = lights on.
 *   - INFO:  [0x81, 0 ... 0, 0x7E] then GET (8 bytes, checksummed) and a 64-byte
 *            interrupt-IN (input report) payload with device information.
 *   - The original waits 10 ms before every command and 10 ms between a query
 *     and the GET; USB timeout 100 ms.
 * Portable C (no Windows headers) so it can be unit-tested anywhere. */
#ifndef CL_PROTOCOL_H
#define CL_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

#define CL_PKT_LEN          8
#define CL_CMD_QUERY_STATE  0x80
#define CL_CMD_QUERY_INFO   0x81

typedef struct {
    uint8_t mode_ctl;    /* byte 0: fan control owner (software / dial)      */
    uint8_t speed;       /* byte 1: fan speed (raw device units)              */
    uint8_t on_off;      /* byte 2: cooler power                              */
    uint8_t light_on;    /* byte 3 bit 7                                      */
    uint8_t light_mode;  /* byte 3 bits 0..6: effect                          */
    uint8_t light_color; /* byte 4                                            */
    uint8_t light_speed; /* byte 5                                            */
    uint8_t light_power; /* byte 6: brightness                                */
} cl_state_t;

uint8_t cl_checksum(const uint8_t p[CL_PKT_LEN]);
bool    cl_checksum_ok(const uint8_t p[CL_PKT_LEN]);
void    cl_encode(const cl_state_t *s, uint8_t p[CL_PKT_LEN]);
void    cl_query(uint8_t cmd, uint8_t p[CL_PKT_LEN]);
/* Returns false (and leaves *s untouched) when the checksum is wrong. */
bool    cl_decode(const uint8_t p[CL_PKT_LEN], cl_state_t *s);
/* True if a state reply says the app controls the fan: byte0 == 0x80. The original reads
 * fan_mode = (byte0 != 0x80); a V12 Ultra answers 0x88 once its dial has taken over. */
bool    cl_reports_software(const uint8_t p[CL_PKT_LEN]);

/* USB vendor ID of llano / Myth.cool devices (the V12 Ultra is 374A:B101). */
#define CL_VENDOR_ID 0x374Au
/* Auto-detect only probes collections that look exactly like the cooler: this vendor,
 * a vendor-defined usage page and an 8-byte feature report (9 with the report ID).
 * Other devices are never sent anything unless named in [device] in the settings. */
bool    cl_autodetect_match(unsigned vid, unsigned usage_page, unsigned feat_len);

#endif
