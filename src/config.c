#include "config.h"

#include <stdio.h>
#include <string.h>

static const char *const k_modes[CL_MODE_COUNT] = { "auto_low", "auto_medium", "auto_high", "manual", "curve" };
static const char *const k_sensors[CL_SENSOR_COUNT] = { "max", "cpu", "gpu" };

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

const char *cl_mode_key(int mode)
{
    return (mode >= 0 && mode < CL_MODE_COUNT) ? k_modes[mode] : k_modes[CL_MODE_AUTO_MED];
}

void cl_config_defaults(cl_config_t *c)
{
    memset(c, 0, sizeof(*c));
    c->mode         = CL_MODE_AUTO_MED;
    c->manual_rpm   = 1500;
    c->manual_dial  = 0;
    c->sensor       = CL_SENSOR_MAX;
    c->hysteresis   = 1;
    c->curve.n      = 5;
    c->curve.temp[0] = 40; c->curve.rpm[0] = 300;
    c->curve.temp[1] = 50; c->curve.rpm[1] = 800;
    c->curve.temp[2] = 70; c->curve.rpm[2] = 1600;
    c->curve.temp[3] = 80; c->curve.rpm[3] = 2200;
    c->curve.temp[4] = 90; c->curve.rpm[4] = 2800;
    c->light_on     = 1;
    c->light_effect = 0;
    c->light_color  = 0;
    c->light_speed  = 5;
    c->light_bright = 100;
    c->power        = 1;
    c->off_on_sleep = 1;
    c->vid = c->pid = 0;
    cl_proto_defaults(&c->proto);
    c->first_run_done = 0;
}

void cl_config_sanitize(cl_config_t *c)
{
    c->mode         = clampi(c->mode, 0, CL_MODE_COUNT - 1);
    c->manual_rpm   = cl_rpm_quantize(c->manual_rpm);
    c->manual_dial  = c->manual_dial ? 1 : 0;
    c->sensor       = clampi(c->sensor, 0, CL_SENSOR_COUNT - 1);
    c->hysteresis   = c->hysteresis ? 1 : 0;
    cl_curve_sanitize(&c->curve);
    c->light_on     = c->light_on ? 1 : 0;
    c->light_effect = clampi(c->light_effect, 0, CL_EFFECT_COUNT - 1);
    c->light_color  = clampi(c->light_color, 0, CL_COLOR_COUNT - 1);
    c->light_speed  = clampi(c->light_speed, 0, CL_LSPEED_MAX);
    c->light_bright = clampi(c->light_bright, 0, CL_BRIGHT_MAX);
    c->power        = c->power ? 1 : 0;
    c->off_on_sleep = c->off_on_sleep ? 1 : 0;
    c->vid &= 0xFFFFu;
    c->pid &= 0xFFFFu;
    cl_proto_sanitize(&c->proto);
    c->first_run_done = c->first_run_done ? 1 : 0;
}

/* ---- tiny INI reader ---------------------------------------------------- */

static bool is_space(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f'; }

static void trim(const char **b, const char **e)
{
    while (*b < *e && is_space(**b)) (*b)++;
    while (*e > *b && is_space(*(*e - 1))) (*e)--;
}

static bool span_eq(const char *b, const char *e, const char *lit)
{
    size_t n = (size_t)(e - b);
    if (strlen(lit) != n)
        return false;
    for (size_t i = 0; i < n; i++) {
        char ch = b[i];
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if (ch != lit[i])
            return false;
    }
    return true;
}

/* Parses a decimal (or 0x-prefixed hex) integer; whole span must be consumed. */
static bool parse_int(const char *b, const char *e, bool hex_default, long long *out)
{
    bool neg = false, hex = hex_default;
    long long v = 0;
    int digits = 0;
    if (b < e && (*b == '-' || *b == '+')) { neg = (*b == '-'); b++; }
    if (e - b >= 2 && b[0] == '0' && (b[1] == 'x' || b[1] == 'X')) { hex = true; b += 2; }
    while (b < e) {
        int d;
        char ch = *b;
        if (ch >= '0' && ch <= '9') d = ch - '0';
        else if (hex && ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
        else if (hex && ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
        else return false;
        if (++digits > 9) /* 9 digits always fit in long long; reject longer input */
            return false;
        v = v * (hex ? 16 : 10) + d;
        b++;
    }
    if (digits == 0)
        return false;
    v = neg ? -v : v;
    if (v > 2147483647LL || v < -2147483647LL)
        return false;
    *out = v;
    return true;
}

static void set_int(int *dst, const char *b, const char *e)
{
    long long v;
    if (parse_int(b, e, false, &v))
        *dst = (int)v;
}

static void set_hex(unsigned *dst, const char *b, const char *e)
{
    long long v;
    if (parse_int(b, e, true, &v) && v >= 0 && v <= 0xFFFF)
        *dst = (unsigned)v;
}

static void set_enum(int *dst, const char *b, const char *e, const char *const *names, int count)
{
    for (int i = 0; i < count; i++)
        if (span_eq(b, e, names[i])) { *dst = i; return; }
    long long v;
    if (parse_int(b, e, false, &v) && v >= 0 && v < count)
        *dst = (int)v;
}

enum { SEC_NONE, SEC_FAN, SEC_LIGHT, SEC_COOLER, SEC_DEVICE, SEC_PROTOCOL, SEC_APP };

/* [protocol] revision. 1 (no key; 1.0.0/1.0.1) stored power_on=1/power_off=0, which a
 * real V12 Ultra treats the other way round. 2 (1.0.2) still had the light bit inverted
 * and green/blue swapped, and an uncalibrated speed range of 11..100. 3 (1.1.0) ran the
 * effect speed slider backwards (the cooler's 0 is its fastest). */
#define PROTO_REVISION 4

/* "a,b,c,d,e" -> five ints; false (out untouched) unless exactly five numbers */
static bool parse_codes(const char *b, const char *e, int out[5])
{
    int v[5], n = 0;
    while (b < e) {
        const char *q = b;
        while (q < e && *q != ',') q++;
        const char *tb = b, *te = q;
        trim(&tb, &te);
        long long x;
        if (n >= 5 || !parse_int(tb, te, false, &x) || x < 0 || x > 255)
            return false;
        v[n++] = (int)x;
        b = q < e ? q + 1 : q;
    }
    if (n != 5)
        return false;
    memcpy(out, v, sizeof(v));
    return true;
}

static void apply(cl_config_t *c, int sec, const char *kb, const char *ke, const char *vb, const char *ve, int *rev)
{
#define K(lit) span_eq(kb, ke, lit)
    switch (sec) {
    case SEC_FAN:
        if (K("mode")) set_enum(&c->mode, vb, ve, k_modes, CL_MODE_COUNT);
        else if (K("manual_rpm")) set_int(&c->manual_rpm, vb, ve);
        else if (K("manual_dial")) set_int(&c->manual_dial, vb, ve);
        else if (K("sensor")) set_enum(&c->sensor, vb, ve, k_sensors, CL_SENSOR_COUNT);
        else if (K("hysteresis")) set_int(&c->hysteresis, vb, ve);
        else if (K("curve")) {
            char tmp[256];
            size_t n = (size_t)(ve - vb);
            if (n < sizeof(tmp)) {
                memcpy(tmp, vb, n);
                tmp[n] = 0;
                cl_curve_t cv;
                if (cl_curve_parse(tmp, &cv))
                    c->curve = cv;
            }
        }
        break;
    case SEC_LIGHT:
        if (K("on")) set_int(&c->light_on, vb, ve);
        else if (K("effect")) set_int(&c->light_effect, vb, ve);
        else if (K("color")) set_int(&c->light_color, vb, ve);
        else if (K("speed")) set_int(&c->light_speed, vb, ve);
        else if (K("brightness")) set_int(&c->light_bright, vb, ve);
        break;
    case SEC_COOLER:
        if (K("power")) set_int(&c->power, vb, ve);
        else if (K("off_on_sleep")) set_int(&c->off_on_sleep, vb, ve);
        break;
    case SEC_DEVICE:
        if (K("vid")) set_hex(&c->vid, vb, ve);
        else if (K("pid")) set_hex(&c->pid, vb, ve);
        break;
    case SEC_PROTOCOL:
        if (K("mode_software")) set_int(&c->proto.mode_sw, vb, ve);
        else if (K("mode_hardware")) set_int(&c->proto.mode_hw, vb, ve);
        else if (K("speed_raw_min")) set_int(&c->proto.raw_min, vb, ve);
        else if (K("speed_raw_max")) set_int(&c->proto.raw_max, vb, ve);
        else if (K("light_effect_base")) set_int(&c->proto.effect_base, vb, ve);
        else if (K("light_color_base")) set_int(&c->proto.color_base, vb, ve);
        else if (K("power_on")) set_int(&c->proto.power_on, vb, ve);
        else if (K("power_off")) set_int(&c->proto.power_off, vb, ve);
        else if (K("light_on_bit")) set_int(&c->proto.light_on_bit, vb, ve);
        else if (K("light_color_codes")) parse_codes(vb, ve, c->proto.color_code);
        else if (K("light_speed_reversed")) set_int(&c->proto.light_speed_reversed, vb, ve);
        else if (K("revision")) set_int(rev, vb, ve);
        break;
    case SEC_APP:
        if (K("first_run_done")) set_int(&c->first_run_done, vb, ve);
        break;
    default:
        break;
    }
#undef K
}

int cl_config_parse(cl_config_t *c, const char *text, int len)
{
    cl_config_defaults(c);
    if (!text || len <= 0) {
        cl_config_sanitize(c);
        return 0;
    }
    const char *p = text, *end = text + len;
    /* skip UTF-8 BOM */
    if (len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
        p += 3;
    int sec = SEC_NONE;
    int rev = 1;
    bool seen_proto = false;
    while (p < end) {
        const char *ls = p;
        while (p < end && *p != '\n' && *p != '\0') p++;
        const char *le = p;
        if (p < end) p++; /* skip newline / NUL */
        /* strip comments (';' or '#') */
        for (const char *q = ls; q < le; q++)
            if (*q == ';' || *q == '#') { le = q; break; }
        trim(&ls, &le);
        if (ls >= le)
            continue;
        if (*ls == '[') {
            const char *se = le;
            if (se - ls >= 2 && *(se - 1) == ']') {
                const char *nb = ls + 1, *ne = se - 1;
                trim(&nb, &ne);
                if (span_eq(nb, ne, "fan")) sec = SEC_FAN;
                else if (span_eq(nb, ne, "light")) sec = SEC_LIGHT;
                else if (span_eq(nb, ne, "cooler")) sec = SEC_COOLER;
                else if (span_eq(nb, ne, "device")) sec = SEC_DEVICE;
                else if (span_eq(nb, ne, "protocol")) { sec = SEC_PROTOCOL; seen_proto = true; }
                else if (span_eq(nb, ne, "app")) sec = SEC_APP;
                else sec = SEC_NONE;
            } else {
                sec = SEC_NONE;
            }
            continue;
        }
        const char *eq = ls;
        while (eq < le && *eq != '=') eq++;
        if (eq >= le)
            continue;
        const char *kb = ls, *ke = eq, *vb = eq + 1, *ve = le;
        trim(&kb, &ke);
        trim(&vb, &ve);
        if (kb < ke)
            apply(c, sec, kb, ke, vb, ve, &rev);
    }
    int flags = 0;
    if (rev < PROTO_REVISION && c->proto.power_on == 1 && c->proto.power_off == 0) {
        /* written by 1.0.0/1.0.1 with the inverted defaults. With those, an unticked
         * "Cooler power" was the only way to keep the cooler running, so the cooler
         * was physically on: keep it on. */
        c->proto.power_on = 0;
        c->proto.power_off = 1;
        c->power = 1;
        flags |= CL_CFG_MIGRATED;
    }
    if (rev < 3 && seen_proto) {
        /* written by 1.0.x, which had the light bit inverted and green/blue swapped: keep
         * what the cooler actually showed. Its default speed range (never calibrated)
         * becomes the measured one; a learned range is kept. */
        c->light_on = !c->light_on;
        if (c->light_color == 1) c->light_color = 2;
        else if (c->light_color == 2) c->light_color = 1;
        if (c->proto.raw_min == 11 && c->proto.raw_max == 100)
            c->proto.raw_min = 1;
        flags |= CL_CFG_MIGRATED;
    }
    if (rev < 4 && seen_proto) {
        /* 1.0.x/1.1.0 sent the slider value as is; keep the speed the cooler showed */
        int v = c->light_speed < 0 ? 0 : (c->light_speed > CL_LSPEED_MAX ? CL_LSPEED_MAX : c->light_speed);
        c->light_speed = CL_LSPEED_MAX - v;
        flags |= CL_CFG_MIGRATED;
    }
    cl_config_sanitize(c);
    return flags;
}

int cl_config_write(const cl_config_t *c, char *buf, int cap)
{
    char curve[160];
    cl_curve_format(&c->curve, curve, (int)sizeof(curve));
    int n = snprintf(buf, (size_t)(cap > 0 ? cap : 0),
        "; Updraft settings. Edit while the app is closed.\r\n"
        "[fan]\r\n"
        "; auto_low | auto_medium | auto_high | manual | curve\r\n"
        "mode=%s\r\n"
        "manual_rpm=%d\r\n"
        "; 1 = let the cooler's own dial control the fan in manual mode\r\n"
        "manual_dial=%d\r\n"
        "; max (hottest of CPU/GPU) | cpu | gpu\r\n"
        "sensor=%s\r\n"
        "hysteresis=%d\r\n"
        "; temperature:rpm pairs, 2 to 8 points\r\n"
        "curve=%s\r\n"
        "\r\n[light]\r\n"
        "on=%d\r\n"
        "; 0 solid, 1 breathing, 2 gradient, 3 chase\r\n"
        "effect=%d\r\n"
        "; 0 red, 1 green, 2 blue, 3 purple, 4 orange\r\n"
        "color=%d\r\n"
        "speed=%d\r\n"
        "brightness=%d\r\n"
        "\r\n[cooler]\r\n"
        "power=%d\r\n"
        "off_on_sleep=%d\r\n"
        "\r\n[device]\r\n"
        "; USB IDs in hex, 0 = detect automatically\r\n"
        "vid=%04X\r\n"
        "pid=%04X\r\n"
        "\r\n[protocol]\r\n"
        "; Raw values sent to the cooler. Only change these if Diagnostics shows a mismatch.\r\n"
        "revision=%d\r\n"
        "mode_software=%d\r\n"
        "mode_hardware=%d\r\n"
        "speed_raw_min=%d\r\n"
        "speed_raw_max=%d\r\n"
        "light_effect_base=%d\r\n"
        "light_color_base=%d\r\n"
        "power_on=%d\r\n"
        "power_off=%d\r\n"
        "; bit 7 of the light byte that means lights on (0 or 1)\r\n"
        "light_on_bit=%d\r\n"
        "; device code for red, green, blue, purple, orange\r\n"
        "light_color_codes=%d,%d,%d,%d,%d\r\n"
        "; 1 = the cooler's effect speed 0 is its fastest\r\n"
        "light_speed_reversed=%d\r\n"
        "\r\n[app]\r\n"
        "first_run_done=%d\r\n",
        cl_mode_key(c->mode), c->manual_rpm, c->manual_dial,
        k_sensors[clampi(c->sensor, 0, CL_SENSOR_COUNT - 1)], c->hysteresis, curve,
        c->light_on, c->light_effect, c->light_color, c->light_speed, c->light_bright,
        c->power, c->off_on_sleep,
        c->vid & 0xFFFFu, c->pid & 0xFFFFu,
        PROTO_REVISION, c->proto.mode_sw, c->proto.mode_hw, c->proto.raw_min, c->proto.raw_max,
        c->proto.effect_base, c->proto.color_base, c->proto.power_on, c->proto.power_off,
        c->proto.light_on_bit, c->proto.color_code[0], c->proto.color_code[1], c->proto.color_code[2],
        c->proto.color_code[3], c->proto.color_code[4], c->proto.light_speed_reversed,
        c->first_run_done);
    if (n < 0 || n >= cap)
        return -1;
    return n;
}
