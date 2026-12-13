#include "curve.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

void cl_proto_defaults(cl_proto_t *p)
{
    p->mode_sw     = 1;
    p->mode_hw     = 0;
    p->raw_min     = 1;   /* measured with "Learn dial range" on a real V12 Ultra: */
    p->raw_max     = 100; /* its dial reports 1 (300 rpm) .. 100 (2800 rpm)        */
    p->effect_base = 0;
    p->color_base  = 0;
    /* byte2 ("on_off"): a real V12 Ultra turns off when sent 1 and on when sent 0 */
    p->power_on    = 0;
    p->power_off   = 1;
    /* measured on a real V12 Ultra: bit 7 set switches the lights off, and its colour
     * codes run red, blue, green, purple, orange (green and blue swapped vs. the manual) */
    p->light_on_bit = 0;
    p->light_speed_reversed = 1; /* measured: a higher value slows the effect down */
    static const int codes[5] = { 0, 2, 1, 3, 4 };
    for (int i = 0; i < 5; i++)
        p->color_code[i] = codes[i];
}

void cl_proto_sanitize(cl_proto_t *p)
{
    p->mode_sw     = clampi(p->mode_sw, 0, 255);
    p->mode_hw     = clampi(p->mode_hw, 0, 255);
    p->raw_min     = clampi(p->raw_min, 0, 255);
    p->raw_max     = clampi(p->raw_max, 0, 255);
    p->effect_base = clampi(p->effect_base, 0, 100);
    p->color_base  = clampi(p->color_base, 0, 100);
    p->power_on    = clampi(p->power_on, 0, 255);
    p->power_off   = clampi(p->power_off, 0, 255);
    if (p->raw_min == p->raw_max) { /* degenerate mapping: fall back to defaults */
        p->raw_min = 1;
        p->raw_max = 100;
    }
    p->light_on_bit = p->light_on_bit ? 1 : 0;
    p->light_speed_reversed = p->light_speed_reversed ? 1 : 0;
    bool codes_ok = true;
    for (int i = 0; i < 5; i++) {
        if (p->color_code[i] < 0 || p->color_code[i] > 100)
            codes_ok = false;
        for (int k = 0; k < i; k++)
            if (p->color_code[k] == p->color_code[i])
                codes_ok = false;
    }
    if (!codes_ok) { /* every colour needs its own code */
        static const int codes[5] = { 0, 2, 1, 3, 4 };
        for (int i = 0; i < 5; i++)
            p->color_code[i] = codes[i];
    }
    if (p->power_on == p->power_off) { /* on and off must differ */
        p->power_on = 0;
        p->power_off = 1;
    }
    if (p->mode_sw == 0x80) /* 0x80 is the query command, never a valid mode */
        p->mode_sw = 1;
    if (p->mode_hw == 0x80)
        p->mode_hw = 0;
}

int cl_rpm_quantize(int rpm)
{
    rpm = clampi(rpm, CL_RPM_MIN, CL_RPM_MAX);
    return ((rpm + CL_RPM_STEP / 2) / CL_RPM_STEP) * CL_RPM_STEP;
}

int cl_rpm_to_raw(const cl_proto_t *p, int rpm)
{
    rpm = clampi(rpm, CL_RPM_MIN, CL_RPM_MAX);
    double f   = (double)(rpm - CL_RPM_MIN) / (double)(CL_RPM_MAX - CL_RPM_MIN);
    double raw = p->raw_min + f * (double)(p->raw_max - p->raw_min);
    int r = (int)lround(raw);
    int lo = p->raw_min < p->raw_max ? p->raw_min : p->raw_max;
    int hi = p->raw_min < p->raw_max ? p->raw_max : p->raw_min;
    return clampi(clampi(r, lo, hi), 0, 255);
}

int cl_raw_to_rpm(const cl_proto_t *p, int raw)
{
    if (p->raw_max == p->raw_min)
        return CL_RPM_MIN;
    double f = (double)(raw - p->raw_min) / (double)(p->raw_max - p->raw_min);
    long rpm = lround(CL_RPM_MIN + f * (CL_RPM_MAX - CL_RPM_MIN));
    if (rpm < CL_RPM_MIN - CL_RPM_STEP / 2)
        return 0; /* below the slowest step: report as stopped */
    if (rpm > CL_RPM_MAX)
        rpm = CL_RPM_MAX;
    if (rpm < CL_RPM_MIN)
        rpm = CL_RPM_MIN;
    return cl_rpm_quantize((int)rpm);
}

void cl_curve_preset(cl_curve_t *c, int preset)
{
    /* Same rpm windows as the original's AI modes; linear from 40 to 90 deg C. */
    static const int lo[CL_PRESET_COUNT] = { 300, 600, 1000 };
    static const int hi[CL_PRESET_COUNT] = { 1000, 2000, 2800 };
    preset = clampi(preset, 0, CL_PRESET_COUNT - 1);
    memset(c, 0, sizeof(*c));
    c->n = 6;
    for (int i = 0; i < 6; i++) {
        c->temp[i] = 40 + 10 * i;
        c->rpm[i]  = cl_rpm_quantize(lo[preset] + (hi[preset] - lo[preset]) * i / 5);
    }
}

void cl_curve_sanitize(cl_curve_t *c)
{
    if (c->n < CL_CURVE_MIN || c->n > CL_CURVE_MAX) {
        cl_curve_preset(c, CL_PRESET_MEDIUM);
        return;
    }
    for (int i = 0; i < c->n; i++) {
        c->temp[i] = clampi(c->temp[i], CL_TEMP_LO, CL_TEMP_HI);
        c->rpm[i]  = clampi(c->rpm[i], CL_RPM_MIN, CL_RPM_MAX);
    }
    /* insertion sort by temperature */
    for (int i = 1; i < c->n; i++) {
        int t = c->temp[i], r = c->rpm[i], j = i - 1;
        while (j >= 0 && c->temp[j] > t) {
            c->temp[j + 1] = c->temp[j];
            c->rpm[j + 1]  = c->rpm[j];
            j--;
        }
        c->temp[j + 1] = t;
        c->rpm[j + 1]  = r;
    }
    /* drop duplicate temperatures (keep the later point's rpm) */
    int w = 0;
    for (int i = 0; i < c->n; i++) {
        if (w > 0 && c->temp[w - 1] == c->temp[i]) {
            c->rpm[w - 1] = c->rpm[i];
            continue;
        }
        c->temp[w] = c->temp[i];
        c->rpm[w]  = c->rpm[i];
        w++;
    }
    c->n = w;
    if (c->n < CL_CURVE_MIN) {
        cl_curve_preset(c, CL_PRESET_MEDIUM);
        return;
    }
    for (int i = c->n; i < CL_CURVE_MAX; i++) /* deterministic unused slots */
        c->temp[i] = c->rpm[i] = 0;
}

int cl_curve_eval(const cl_curve_t *c, double t)
{
    if (c->n <= 0)
        return CL_RPM_MAX;
    if (isnan(t) || t <= c->temp[0])
        return isnan(t) ? cl_curve_max_rpm(c) : c->rpm[0];
    if (t >= c->temp[c->n - 1])
        return c->rpm[c->n - 1];
    for (int i = 1; i < c->n; i++) {
        if (t <= c->temp[i]) {
            double t0 = c->temp[i - 1], t1 = c->temp[i];
            double r0 = c->rpm[i - 1], r1 = c->rpm[i];
            double f = (t - t0) / (t1 - t0);
            return (int)lround(r0 + f * (r1 - r0));
        }
    }
    return c->rpm[c->n - 1];
}

int cl_curve_max_rpm(const cl_curve_t *c)
{
    int m = CL_RPM_MIN;
    for (int i = 0; i < c->n; i++)
        if (c->rpm[i] > m)
            m = c->rpm[i];
    return m;
}

bool cl_curve_parse(const char *s, cl_curve_t *c)
{
    cl_curve_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    const char *p = s;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',')
            p++;
        if (!*p)
            break;
        if (tmp.n >= CL_CURVE_MAX)
            return false;
        int t = 0, r = 0, nt = 0, nr = 0;
        bool neg_t = false;
        if (*p == '-') { neg_t = true; p++; }
        while (*p >= '0' && *p <= '9' && nt < 6) { t = t * 10 + (*p - '0'); p++; nt++; }
        if (nt == 0 || nt >= 6)
            return false;
        while (*p == ' ') p++;
        if (*p != ':')
            return false;
        p++;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9' && nr < 6) { r = r * 10 + (*p - '0'); p++; nr++; }
        if (nr == 0 || nr >= 6)
            return false;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != ',')
            return false;
        tmp.temp[tmp.n] = neg_t ? -t : t;
        tmp.rpm[tmp.n]  = r;
        tmp.n++;
    }
    if (tmp.n < CL_CURVE_MIN)
        return false;
    cl_curve_sanitize(&tmp);
    *c = tmp;
    return true;
}

int cl_curve_format(const cl_curve_t *c, char *buf, int cap)
{
    int len = 0;
    if (cap <= 0)
        return 0;
    buf[0] = 0;
    for (int i = 0; i < c->n; i++) {
        int k = snprintf(buf + len, (size_t)(cap - len), "%s%d:%d", i ? "," : "", c->temp[i], c->rpm[i]);
        if (k < 0 || k >= cap - len) {
            buf[len] = 0;
            return len;
        }
        len += k;
    }
    return len;
}

bool cl_curve_equal(const cl_curve_t *a, const cl_curve_t *b)
{
    if (a->n != b->n)
        return false;
    for (int i = 0; i < a->n; i++)
        if (a->temp[i] != b->temp[i] || a->rpm[i] != b->rpm[i])
            return false;
    return true;
}
