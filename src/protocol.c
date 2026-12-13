#include "protocol.h"

#include <string.h>

uint8_t cl_checksum(const uint8_t p[CL_PKT_LEN])
{
    unsigned sum = 0;
    for (int i = 0; i < CL_PKT_LEN - 1; i++)
        sum += p[i];
    return (uint8_t)(~sum & 0xFFu);
}

bool cl_checksum_ok(const uint8_t p[CL_PKT_LEN])
{
    return cl_checksum(p) == p[CL_PKT_LEN - 1];
}

void cl_encode(const cl_state_t *s, uint8_t p[CL_PKT_LEN])
{
    p[0] = s->mode_ctl;
    p[1] = s->speed;
    p[2] = s->on_off;
    p[3] = (uint8_t)((s->light_on ? 0x80u : 0x00u) | (s->light_mode & 0x7Fu));
    p[4] = s->light_color;
    p[5] = s->light_speed;
    p[6] = s->light_power;
    p[7] = cl_checksum(p);
}

void cl_query(uint8_t cmd, uint8_t p[CL_PKT_LEN])
{
    memset(p, 0, CL_PKT_LEN);
    p[0] = cmd;
    p[7] = cl_checksum(p);
}

bool cl_decode(const uint8_t p[CL_PKT_LEN], cl_state_t *s)
{
    if (!cl_checksum_ok(p))
        return false;
    s->mode_ctl    = p[0];
    s->speed       = p[1];
    s->on_off      = p[2];
    s->light_on    = (uint8_t)(p[3] >> 7);
    s->light_mode  = (uint8_t)(p[3] & 0x7Fu);
    s->light_color = p[4];
    s->light_speed = p[5];
    s->light_power = p[6];
    return true;
}

bool cl_reports_software(const uint8_t p[CL_PKT_LEN])
{
    /* The original reads fan_mode = (byte0 != 0x80), and a real V12 Ultra answers 0x80
     * while the app drives the fan and 0x88 once its dial has been turned. */
    return p[0] == CL_CMD_QUERY_STATE;
}

bool cl_autodetect_match(unsigned vid, unsigned usage_page, unsigned feat_len)
{
    return vid == CL_VENDOR_ID && usage_page >= 0xFF00u && usage_page <= 0xFFFFu && feat_len == CL_PKT_LEN + 1;
}
