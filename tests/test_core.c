/* Unit + simulation tests for the portable core (protocol, curve, config, engine).
 * Build: gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I../src ... */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "curve.h"
#include "engine.h"
#include "protocol.h"

static int g_fail, g_checks;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fail++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); g_checks++; if (_a != _b) { g_fail++; fprintf(stderr, "%s:%d: %s == %s failed (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)

static unsigned long long g_rng = 88172645463325252ULL;
static unsigned rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (unsigned)(g_rng >> 11); }

/* ------------------------------------------------------------------------ */
/* Simulated cooler firmware, behaving the way the original app expects.    */
typedef struct {
    uint8_t mode, speed, on, lon, lmode, lcolor, lspeed, lpow;
    int report_style;    /* 0: llano V12 Ultra as measured on a real unit: byte0 = 0x80 while the app
                          *    controls the fan (byte1 = the commanded speed), 0x88 once the dial took over
                          *    (byte1 = dial value 1..100); bytes 2..6 mirror the last SET.
                          * 1: byte0 always 0x80 (never reports the dial)
                          * 2: like 0, but the light bit reads back inverted
                          * 3: stuck on the dial: byte0 always 0x88, byte1 = dial, whatever is sent */
    uint8_t dial;        /* style 3: physical dial value */
    bool queried;
    int sets, queries;
    bool corrupt_next;
} sim_t;

static void sim_init(sim_t *s, int style)
{
    memset(s, 0, sizeof(*s));
    s->mode = 0; s->speed = 40; s->on = 0 /* byte2: 0 = on */; s->lon = 0 /* bit 7: 0 = lights on */; s->lmode = 1; s->lcolor = 2; s->lspeed = 3; s->lpow = 80;
    s->report_style = style;
    s->dial = 1;
}

static void sim_set(sim_t *s, const uint8_t p[8])
{
    CHECK(cl_checksum_ok(p));
    if (!cl_checksum_ok(p)) return;
    if (p[0] == 0x80) { s->queried = true; s->queries++; return; }
    s->sets++;
    s->mode = p[0]; s->speed = p[1]; s->on = p[2];
    s->lon = (uint8_t)(p[3] >> 7); s->lmode = (uint8_t)(p[3] & 0x7F);
    s->lcolor = p[4]; s->lspeed = p[5]; s->lpow = p[6];
}

static void sim_get(sim_t *s, uint8_t out[8])
{
    cl_state_t st = { s->mode, s->speed, s->on, s->lon, s->lmode, s->lcolor, s->lspeed, s->lpow };
    if (s->report_style == 2) st.light_on = (uint8_t)!st.light_on;
    cl_encode(&st, out);
    if (s->report_style == 1) out[0] = 0x80;
    else if (s->report_style == 3) { out[0] = 0x88; out[1] = s->dial; }
    else out[0] = (uint8_t)(s->mode == 1 ? 0x80 : 0x88);
    out[7] = cl_checksum(out);
    if (s->corrupt_next) { out[3] ^= 0x10; s->corrupt_next = false; }
}

/* one host "tick": temps -> maybe send -> poll */
static unsigned host_tick(cl_engine_t *e, sim_t *s, double cpu, double gpu, int *sends)
{
    uint8_t pkt[8], q[8], r[8];
    cl_engine_tick(e, cpu, gpu);
    if (cl_engine_desired(e, pkt) && cl_engine_needs_send(e, pkt)) {
        sim_set(s, pkt);
        cl_engine_mark_sent(e, pkt);
        if (sends) (*sends)++;
    }
    cl_query(CL_CMD_QUERY_STATE, q);
    sim_set(s, q);
    sim_get(s, r);
    return cl_engine_on_read(e, r);
}

/* ------------------------------------------------------------------------ */
static void test_protocol(void)
{
    uint8_t q[8];
    cl_query(0x80, q);
    const uint8_t want80[8] = { 0x80, 0, 0, 0, 0, 0, 0, 0x7F };
    CHECK(memcmp(q, want80, 8) == 0);
    cl_query(0x81, q);
    CHECK_EQ(q[7], 0x7E);

    cl_state_t s = { 1, 50, 1, 1, 3, 4, 7, 90 }, d;
    uint8_t p[8];
    cl_encode(&s, p);
    CHECK_EQ(p[3], 0x83);
    CHECK(cl_decode(p, &d));
    CHECK(memcmp(&s, &d, sizeof(s)) == 0);
    /* checksum same formula as the original: ~(sum b0..b6) */
    unsigned sum = 1 + 50 + 1 + 0x83 + 4 + 7 + 90;
    CHECK_EQ(p[7], (uint8_t)~sum);
    p[2] ^= 1;
    CHECK(!cl_decode(p, &d));
    /* light_mode masked to 7 bits */
    s.light_mode = 0xFF; s.light_on = 0;
    cl_encode(&s, p);
    CHECK_EQ(p[3], 0x7F);
    /* random round trips */
    for (int i = 0; i < 20000; i++) {
        cl_state_t a = { (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)(rnd() & 1), (uint8_t)(rnd() & 0x7F),
                         (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd() }, b;
        cl_encode(&a, p);
        CHECK(cl_checksum_ok(p));
        CHECK(cl_decode(p, &b) && memcmp(&a, &b, sizeof(a)) == 0);
        int bit = (int)(rnd() % 56);
        p[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        CHECK(!cl_checksum_ok(p)); /* any single-bit error is detected */
    }
    /* replies copied from a real V12 Ultra's diagnostics */
    uint8_t m[8] = { 0x80, 0x0B, 0x00, 0x00, 0x02, 0x00, 0x14, 0 };   /* app in control, speed 11 */
    m[7] = cl_checksum(m);
    CHECK(cl_reports_software(m));
    uint8_t dl[8] = { 0x88, 0x28, 0x00, 0x00, 0x03, 0x00, 0x0F, 0 };   /* dial took over, at 40 */
    dl[7] = cl_checksum(dl);
    CHECK(!cl_reports_software(dl));
    uint8_t r[8] = { 0x88, 0x01, 0x00, 0x00, 0x03, 0x00, 0x0F, 0x64 }; /* verbatim, with its checksum */
    CHECK(cl_checksum_ok(r));
    cl_state_t rs;
    CHECK(cl_decode(r, &rs) && rs.light_on == 0 && rs.light_color == 3 && rs.light_power == 15);
}

static void test_autodetect(void)
{
    CHECK(cl_autodetect_match(0x374A, 0xFF00, 9));    /* the V12 Ultra's collection */
    CHECK(!cl_autodetect_match(0x046D, 0xFF00, 9));   /* another vendor's device: never probed */
    CHECK(!cl_autodetect_match(0x374A, 0x0001, 9));   /* standard (mouse/keyboard) page */
    CHECK(!cl_autodetect_match(0x374A, 0xFF00, 0));   /* no feature report */
    CHECK(!cl_autodetect_match(0x374A, 0xFF00, 65));  /* different report size */
    CHECK(!cl_autodetect_match(0x048D, 0xFF89, 17));  /* other devices seen on a real laptop */
    CHECK(!cl_autodetect_match(0x06CB, 0xFF00, 4));
}

static void test_mapping(void)
{
    cl_proto_t p;
    cl_proto_defaults(&p);
    CHECK_EQ(p.power_on, 0);
    CHECK_EQ(p.power_off, 1);
    CHECK_EQ(p.light_on_bit, 0);
    CHECK_EQ(p.color_code[0], 0); /* red    */
    CHECK_EQ(p.color_code[1], 2); /* green  */
    CHECK_EQ(p.color_code[2], 1); /* blue   */
    CHECK_EQ(p.color_code[3], 3); /* purple */
    CHECK_EQ(p.color_code[4], 4); /* orange */
    CHECK_EQ(p.light_speed_reversed, 1); /* the cooler's effect speed 0 is the fastest */
    /* speed 1..100 = 300..2800 rpm, as the real cooler's dial reports it */
    CHECK_EQ(cl_rpm_to_raw(&p, 300), 1);
    CHECK_EQ(cl_rpm_to_raw(&p, 2800), 100);
    CHECK_EQ(cl_rpm_to_raw(&p, 0), 1);
    CHECK_EQ(cl_rpm_to_raw(&p, 99999), 100);
    CHECK_EQ(cl_raw_to_rpm(&p, 40), 1300);
    CHECK_EQ(cl_raw_to_rpm(&p, 28), 1000);
    CHECK_EQ(cl_raw_to_rpm(&p, 88), 2500);
    int prev = -1;
    for (int rpm = 300; rpm <= 2800; rpm += 100) {
        int r = cl_rpm_to_raw(&p, rpm);
        CHECK(r >= prev);
        prev = r;
        CHECK_EQ(cl_raw_to_rpm(&p, r), rpm); /* round trip at 100 rpm resolution */
    }
    CHECK_EQ(cl_raw_to_rpm(&p, 0), 300);
    CHECK_EQ(cl_raw_to_rpm(&p, 255), 2800);
    /* level encoding 0..25 */
    p.raw_min = 0; p.raw_max = 25;
    for (int rpm = 300; rpm <= 2800; rpm += 100) {
        CHECK_EQ(cl_rpm_to_raw(&p, rpm), (rpm - 300) / 100);
        CHECK_EQ(cl_raw_to_rpm(&p, (rpm - 300) / 100), rpm);
    }
    /* rpm/100 encoding */
    p.raw_min = 3; p.raw_max = 28;
    for (int rpm = 300; rpm <= 2800; rpm += 100)
        CHECK_EQ(cl_rpm_to_raw(&p, rpm), rpm / 100);
    /* inverted range still monotone the right way */
    p.raw_min = 100; p.raw_max = 0;
    CHECK_EQ(cl_rpm_to_raw(&p, 300), 100);
    CHECK_EQ(cl_rpm_to_raw(&p, 2800), 0);
    /* sanitize */
    p.raw_min = p.raw_max = 7; p.mode_sw = 0x80; p.mode_hw = 999; p.power_on = -5;
    cl_proto_sanitize(&p);
    CHECK(p.raw_min != p.raw_max);
    CHECK(p.mode_sw != 0x80);
    CHECK_EQ(p.mode_hw, 255);
    CHECK_EQ(p.power_on, 0);
    p.power_on = p.power_off = 7; /* indistinguishable: back to the defaults */
    cl_proto_sanitize(&p);
    CHECK_EQ(p.power_on, 0);
    CHECK_EQ(p.power_off, 1);
    p.light_on_bit = 5;
    cl_proto_sanitize(&p);
    CHECK_EQ(p.light_on_bit, 1);
    p.color_code[3] = p.color_code[0]; /* two colours on one code: back to the defaults */
    cl_proto_sanitize(&p);
    CHECK_EQ(p.color_code[1], 2);
    CHECK_EQ(p.color_code[3], 3);
    p.color_code[4] = 300;
    cl_proto_sanitize(&p);
    CHECK_EQ(p.color_code[4], 4);
    CHECK_EQ(cl_rpm_quantize(349), 300);
    CHECK_EQ(cl_rpm_quantize(350), 400);
    CHECK_EQ(cl_rpm_quantize(-10), 300);
    CHECK_EQ(cl_rpm_quantize(5000), 2800);
}

static void test_curve(void)
{
    cl_curve_t c;
    cl_curve_preset(&c, CL_PRESET_LOW);
    CHECK_EQ(c.n, 6);
    CHECK_EQ(c.rpm[0], 300); CHECK_EQ(c.rpm[5], 1000);
    cl_curve_preset(&c, CL_PRESET_MEDIUM);
    CHECK_EQ(c.rpm[0], 600); CHECK_EQ(c.rpm[5], 2000);
    cl_curve_preset(&c, CL_PRESET_HIGH);
    CHECK_EQ(c.rpm[0], 1000); CHECK_EQ(c.rpm[5], 2800);
    CHECK_EQ(cl_curve_eval(&c, 0), 1000);
    CHECK_EQ(cl_curve_eval(&c, 40), 1000);
    CHECK_EQ(cl_curve_eval(&c, 200), 2800);
    CHECK_EQ(cl_curve_eval(&c, NAN), 2800);
    int prev = 0;
    for (double t = 20; t <= 100; t += 0.37) {
        int r = cl_curve_eval(&c, t);
        CHECK(r >= prev);
        prev = r;
    }
    cl_curve_t d = { 3, { 30, 60, 90 }, { 300, 1800, 2800 } };
    CHECK_EQ(cl_curve_eval(&d, 45), 1050);
    CHECK_EQ(cl_curve_eval(&d, 75), 2300);

    char buf[200];
    cl_curve_format(&d, buf, sizeof(buf));
    CHECK(strcmp(buf, "30:300,60:1800,90:2800") == 0);
    cl_curve_t e;
    CHECK(cl_curve_parse(buf, &e));
    CHECK(cl_curve_equal(&d, &e));
    CHECK(cl_curve_parse(" 90:2800 , 30:300,60:1800 ", &e)); /* unsorted + spaces */
    CHECK(cl_curve_equal(&d, &e));
    CHECK(cl_curve_parse("30:300,30:900,50:1000", &e)); /* duplicate temperature */
    CHECK_EQ(e.n, 2);
    CHECK_EQ(e.rpm[0], 900);
    CHECK(cl_curve_parse("10:100,200:9000", &e)); /* clamped */
    CHECK_EQ(e.temp[0], CL_TEMP_LO); CHECK_EQ(e.temp[1], CL_TEMP_HI);
    CHECK_EQ(e.rpm[0], CL_RPM_MIN); CHECK_EQ(e.rpm[1], CL_RPM_MAX);
    const char *bad[] = { "", "40", "40:", ":300", "40:300", "a:b,c:d", "40:300;50:400", "40:300,50:400,", "40:300 50:400",
                          "1:1,2:2,3:3,4:4,5:5,6:6,7:7,8:8,9:9", "40:3000000,50:1", "4000000:1,5:5", "40:300,,," };
    cl_curve_t keep = d;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        cl_curve_t x = keep;
        bool ok = cl_curve_parse(bad[i], &x);
        /* trailing comma variants are tolerated, everything else must fail and leave x alone */
        if (!ok) CHECK(cl_curve_equal(&x, &keep));
        if (strcmp(bad[i], "40:300,50:400,") != 0 && strcmp(bad[i], "40:300,,,") != 0)
            CHECK(!ok);
    }
    /* sanitize garbage */
    for (int i = 0; i < 5000; i++) {
        cl_curve_t g;
        g.n = (int)(rnd() % 12) - 2;
        for (int k = 0; k < CL_CURVE_MAX; k++) { g.temp[k] = (int)(rnd() % 400) - 100; g.rpm[k] = (int)(rnd() % 8000) - 1000; }
        cl_curve_sanitize(&g);
        CHECK(g.n >= CL_CURVE_MIN && g.n <= CL_CURVE_MAX);
        for (int k = 0; k < g.n; k++) {
            CHECK(g.temp[k] >= CL_TEMP_LO && g.temp[k] <= CL_TEMP_HI);
            CHECK(g.rpm[k] >= CL_RPM_MIN && g.rpm[k] <= CL_RPM_MAX);
            if (k) CHECK(g.temp[k] > g.temp[k - 1]);
        }
        char b2[200];
        cl_curve_format(&g, b2, sizeof(b2));
        cl_curve_t h;
        CHECK(cl_curve_parse(b2, &h) && cl_curve_equal(&g, &h));
    }
    /* format into tiny buffers never overflows */
    for (int cap = 0; cap < 30; cap++) {
        char small[32];
        memset(small, 'X', sizeof(small));
        int n = cl_curve_format(&d, small, cap);
        CHECK(n < (cap > 0 ? cap : 1));
        for (int k = cap; k < 32; k++) CHECK(small[k] == 'X');
    }
}

static void test_config(void)
{
    cl_config_t a, b;
    cl_config_defaults(&a);
    char buf[4096];
    int n = cl_config_write(&a, buf, sizeof(buf));
    CHECK(n > 0);
    cl_config_parse(&b, buf, n);
    CHECK(memcmp(&a, &b, sizeof(a)) == 0);

    /* every field survives a round trip */
    a.mode = CL_MODE_CURVE; a.manual_rpm = 2100; a.manual_dial = 1; a.sensor = CL_SENSOR_GPU; a.hysteresis = 0;
    a.curve = (cl_curve_t){ 3, { 35, 65, 85 }, { 400, 1500, 2700 } };
    a.light_on = 0; a.light_effect = 3; a.light_color = 4; a.light_speed = 10; a.light_bright = 0;
    a.power = 0; a.off_on_sleep = 0; a.vid = 0x1A86; a.pid = 0xE5E3;
    a.proto = (cl_proto_t){ 2, 3, 0, 25, 1, 1, 5, 6, 1, { 4, 3, 2, 1, 0 }, 0 };
    a.first_run_done = 1;
    n = cl_config_write(&a, buf, sizeof(buf));
    CHECK(n > 0);
    cl_config_parse(&b, buf, n);
    CHECK(memcmp(&a, &b, sizeof(a)) == 0);
    CHECK(cl_config_write(&a, buf, 10) == -1);

    const char *t1 = "\xEF\xBB\xBF[FAN]\r\n  Mode = MANUAL ; comment\r\nmanual_rpm=1234\n[light]\nbrightness=250\ncolor=-3\n"
                     "[device]\nvid=0x1a86\npid=e5e3\n[protocol]\nspeed_raw_min=0\nspeed_raw_max=0\n[bogus]\nmode=curve\n";
    cl_config_parse(&b, t1, (int)strlen(t1));
    CHECK_EQ(b.mode, CL_MODE_MANUAL);
    CHECK_EQ(b.manual_rpm, 1200);
    CHECK_EQ(b.light_bright, 100);
    CHECK_EQ(b.light_color, 0);
    CHECK_EQ(b.vid, 0x1A86);
    CHECK_EQ(b.pid, 0xE5E3);
    CHECK(b.proto.raw_min != b.proto.raw_max);

    const char *t2 = "[fan]\nmode=3\nmanual_rpm=99999999999999\nsensor=gpu\ncurve=garbage\n[light]\nspeed=0x5\n";
    cl_config_parse(&b, t2, (int)strlen(t2));
    CHECK_EQ(b.mode, CL_MODE_MANUAL);
    CHECK_EQ(b.manual_rpm, 1500); /* overflow rejected -> default */
    CHECK_EQ(b.sensor, CL_SENSOR_GPU);
    CHECK_EQ(b.curve.n, 5);
    CHECK_EQ(b.light_speed, 5);

    cl_config_parse(&b, NULL, 0);
    cl_config_defaults(&a);
    CHECK(memcmp(&a, &b, sizeof(a)) == 0);

    /* a 1.0.1 settings file: no protocol revision, the old inverted power values, and
     * the power box unticked because that was the only way to get the cooler running */
    const char *old = "[cooler]\npower=0\noff_on_sleep=1\n[protocol]\nmode_software=1\nmode_hardware=0\n"
                      "speed_raw_min=11\nspeed_raw_max=100\nlight_effect_base=0\nlight_color_base=0\n"
                      "power_on=1\npower_off=0\n[app]\nfirst_run_done=1\n";
    CHECK_EQ(cl_config_parse(&b, old, (int)strlen(old)), CL_CFG_MIGRATED);
    CHECK_EQ(b.proto.power_on, 0);
    CHECK_EQ(b.proto.power_off, 1);
    CHECK_EQ(b.power, 1);              /* the cooler was physically on: keep it on */
    CHECK_EQ(b.first_run_done, 1);
    CHECK_EQ(b.proto.raw_min, 1);      /* old uncalibrated default 11..100 -> measured 1..100 */
    CHECK_EQ(b.proto.raw_max, 100);
    n = cl_config_write(&b, buf, sizeof(buf));
    CHECK(n > 0 && strstr(buf, "revision=4") != NULL);
    CHECK_EQ(cl_config_parse(&a, buf, n), 0); /* migrates once */
    CHECK(memcmp(&a, &b, sizeof(a)) == 0);
    /* a current file that deliberately uses power_on=1 is left alone */
    const char *cur = "[cooler]\npower=0\n[protocol]\nrevision=4\npower_on=1\npower_off=0\n";
    CHECK_EQ(cl_config_parse(&b, cur, (int)strlen(cur)), 0);
    CHECK_EQ(b.proto.power_on, 1);
    CHECK_EQ(b.proto.power_off, 0);
    CHECK_EQ(b.power, 0);
    /* an old file that someone had already corrected by hand is left alone */
    const char *fixed = "[cooler]\npower=1\n[protocol]\npower_on=0\npower_off=1\n";
    cl_config_parse(&b, fixed, (int)strlen(fixed)); /* (revision 1: only the light/colour step applies) */
    CHECK_EQ(b.proto.power_on, 0);
    CHECK_EQ(b.proto.power_off, 1);
    CHECK_EQ(b.power, 1);
    /* a 1.0.2 file (revision 2): the light bit and green/blue were inverted, so "Lights on"
     * had to be unticked and "Blue" picked to get blue. Keep what the cooler showed. */
    const char *v102 = "[light]\non=0\ncolor=2\n[protocol]\nrevision=2\nspeed_raw_min=1\nspeed_raw_max=100\n"
                       "power_on=0\npower_off=1\n";
    CHECK_EQ(cl_config_parse(&b, v102, (int)strlen(v102)), CL_CFG_MIGRATED);
    CHECK_EQ(b.light_on, 1);
    CHECK_EQ(b.light_color, 1);  /* code 2 was physically green */
    CHECK_EQ(b.proto.raw_min, 1);
    const char *v102b = "[light]\non=1\ncolor=3\n[protocol]\nrevision=2\nspeed_raw_min=4\nspeed_raw_max=90\n";
    CHECK_EQ(cl_config_parse(&b, v102b, (int)strlen(v102b)), CL_CFG_MIGRATED);
    CHECK_EQ(b.light_on, 0);
    CHECK_EQ(b.light_color, 3);  /* purple was always right */
    CHECK_EQ(b.proto.raw_min, 4); /* a range the user learned is kept */
    CHECK_EQ(b.proto.raw_max, 90);
    /* a 1.1.0 file (revision 3): the effect speed slider ran backwards; keep the speed the
     * cooler showed (slider 0 was the fastest, now the right end is) */
    const char *v110 = "[light]\non=1\ncolor=4\nspeed=0\n[protocol]\nrevision=3\npower_on=0\npower_off=1\n"
                       "light_on_bit=0\nlight_color_codes=0,2,1,3,4\n";
    CHECK_EQ(cl_config_parse(&b, v110, (int)strlen(v110)), CL_CFG_MIGRATED);
    CHECK_EQ(b.light_speed, 10);
    CHECK_EQ(b.light_on, 1);     /* revision 3 lights/colour are already right */
    CHECK_EQ(b.light_color, 4);
    const char *v110b = "[light]\nspeed=7\n[protocol]\nrevision=3\n";
    cl_config_parse(&b, v110b, (int)strlen(v110b));
    CHECK_EQ(b.light_speed, 3);
    const char *v120 = "[light]\nspeed=7\n[protocol]\nrevision=4\n";
    CHECK_EQ(cl_config_parse(&b, v120, (int)strlen(v120)), 0);
    CHECK_EQ(b.light_speed, 7);
    /* the colour table and light bit survive a round trip */
    const char *codes = "[protocol]\nrevision=4\nlight_on_bit=1\nlight_color_codes=1, 2,3 ,4,5\nlight_speed_reversed=0\n";
    CHECK_EQ(cl_config_parse(&b, codes, (int)strlen(codes)), 0);
    CHECK_EQ(b.proto.light_on_bit, 1);
    CHECK_EQ(b.proto.color_code[0], 1);
    CHECK_EQ(b.proto.color_code[4], 5);
    CHECK_EQ(b.proto.light_speed_reversed, 0);
    const char *badcodes = "[protocol]\nrevision=4\nlight_color_codes=1,1,2\n";
    cl_config_parse(&b, badcodes, (int)strlen(badcodes));
    CHECK_EQ(b.proto.color_code[1], 2); /* invalid table: defaults */
    /* no [protocol] section at all: nothing to migrate */
    const char *noproto = "[cooler]\npower=0\n";
    CHECK_EQ(cl_config_parse(&b, noproto, (int)strlen(noproto)), 0);
    CHECK_EQ(b.power, 0);

    /* fuzz: random bytes and mutated valid files must never crash and always yield a valid config */
    cl_config_defaults(&a);
    n = cl_config_write(&a, buf, sizeof(buf));
    for (int i = 0; i < 30000; i++) {
        char f[4096];
        int len;
        if (i & 1) {
            len = (int)(rnd() % sizeof(f));
            for (int k = 0; k < len; k++) f[k] = (char)rnd();
        } else {
            len = n;
            memcpy(f, buf, (size_t)n);
            int muts = 1 + (int)(rnd() % 20);
            for (int k = 0; k < muts; k++) {
                int pos = (int)(rnd() % (unsigned)len);
                f[pos] = (char)("=[];:,0123456789-x\n\r ab\0"[rnd() % 25]);
            }
        }
        cl_config_parse(&b, f, len);
        cl_config_t c2 = b;
        cl_config_sanitize(&c2);
        CHECK(memcmp(&c2, &b, sizeof(b)) == 0); /* parse output is already sanitized */
        char out[4096];
        int m = cl_config_write(&b, out, sizeof(out));
        CHECK(m > 0);
        cl_config_t c3;
        cl_config_parse(&c3, out, m);
        CHECK(memcmp(&c3, &b, sizeof(b)) == 0); /* stable round trip */
    }
}

static void test_engine_temps(void)
{
    cl_config_t c;
    cl_config_defaults(&c);
    c.first_run_done = 1;
    cl_engine_t e;
    cl_engine_init(&e, &c);
    uint8_t pkt[8];
    CHECK(!cl_engine_desired(&e, pkt)); /* nothing known yet */
    cl_engine_tick(&e, 60, 50);
    CHECK(!cl_engine_desired(&e, pkt)); /* never write before the cooler was read */
    {
        cl_state_t st = { 0, 40, 1, 1, 0, 0, 5, 100 };
        uint8_t rb[8];
        cl_encode(&st, rb);
        rb[0] = 0x80; rb[7] = cl_checksum(rb);
        cl_engine_on_read(&e, rb);
    }
    CHECK(cl_engine_desired(&e, pkt));
    CHECK_EQ(e.target_rpm, cl_rpm_quantize(cl_curve_eval(&e.presets[CL_PRESET_MEDIUM], 60)));

    /* hysteresis: +-2 C wobble never changes the target */
    int t0 = e.target_rpm;
    for (int i = 0; i < 200; i++) {
        cl_engine_tick(&e, 60 + ((i & 1) ? 2.0 : -2.0), 40);
        CHECK_EQ(e.target_rpm, t0);
    }
    /* sustained +10 C does change it */
    for (int i = 0; i < 30; i++) cl_engine_tick(&e, 70, 40);
    CHECK(e.target_rpm > t0);
    /* single 1 s spike of +12 C does not move the fan with hysteresis+EMA */
    for (int i = 0; i < 30; i++) cl_engine_tick(&e, 60, 40);
    int t1 = e.target_rpm;
    cl_engine_tick(&e, 72, 40);
    CHECK_EQ(e.target_rpm, t1);
    cl_engine_tick(&e, 60, 40);
    CHECK_EQ(e.target_rpm, t1);

    /* sensor choice */
    c.sensor = CL_SENSOR_GPU;
    for (int i = 0; i < 40; i++) cl_engine_tick(&e, 90, 45);
    CHECK(fabs(e.input - 45) < 1e-9);
    c.sensor = CL_SENSOR_CPU;
    for (int i = 0; i < 40; i++) cl_engine_tick(&e, 90, 45);
    CHECK(fabs(e.input - 90) < 1e-9);
    c.sensor = CL_SENSOR_MAX;
    cl_engine_tick(&e, 50, 80);
    CHECK(fabs(e.input - 80) < 1e-9);
    cl_engine_tick(&e, NAN, 80);
    CHECK(fabs(e.input - 80) < 1e-9);
    c.sensor = CL_SENSOR_GPU;
    cl_engine_tick(&e, 66, NAN); /* GPU asleep -> fall back to CPU */
    CHECK(fabs(e.input - 66) < 1e-9);
    cl_engine_tick(&e, 66, 0.0); /* 0 = sleeping dGPU */
    CHECK(fabs(e.input - 66) < 1e-9);

    /* fail-safe after CL_FAILSAFE_TICKS without any sensor */
    c.sensor = CL_SENSOR_MAX;
    c.mode = CL_MODE_AUTO_LOW;
    for (int i = 0; i < CL_FAILSAFE_TICKS - 1; i++) cl_engine_tick(&e, NAN, NAN);
    CHECK(e.target_rpm != 1000 || e.anchor >= 90);
    cl_engine_tick(&e, NAN, NAN);
    CHECK_EQ(e.target_rpm, 1000);
    cl_engine_tick(&e, 45, NAN); /* sensor back -> normal control */
    CHECK(e.no_temp_ticks == 0);

    /* manual mode ignores temperatures */
    c.mode = CL_MODE_MANUAL; c.manual_rpm = 1700;
    cl_engine_tick(&e, 99, 99);
    CHECK_EQ(e.target_rpm, 1700);
    /* no hysteresis: follows EMA directly */
    c.mode = CL_MODE_CURVE; c.hysteresis = 0;
    for (int i = 0; i < 60; i++) cl_engine_tick(&e, 61, 0);
    int a1 = e.target_rpm;
    for (int i = 0; i < 60; i++) cl_engine_tick(&e, 62.5, 0);
    CHECK(e.target_rpm >= a1);
}

static void test_engine_device(void)
{
    cl_config_t c;
    cl_config_defaults(&c);
    cl_engine_t e;
    cl_engine_init(&e, &c);
    sim_t s;
    sim_init(&s, 0);
    int sends = 0;

    /* first contact adopts the lighting already on the cooler */
    unsigned ev = host_tick(&e, &s, 55, 50, &sends);
    (void)ev;
    CHECK_EQ(c.first_run_done, 1);
    CHECK_EQ(c.light_effect, 1);
    CHECK_EQ(c.light_color, 1);  /* device code 2 = green */
    CHECK_EQ(c.light_speed, 7);  /* device 3 on a reversed 0..10 scale */
    CHECK_EQ(c.light_bright, 80);
    CHECK_EQ(sends, 0);        /* first tick only reads */
    host_tick(&e, &s, 55, 50, &sends);
    CHECK_EQ(sends, 1);
    CHECK_EQ(s.mode, 1);       /* software control */
    CHECK_EQ(s.lcolor, 2);     /* lighting preserved */
    for (int i = 0; i < 5; i++) host_tick(&e, &s, 55, 50, &sends);
    CHECK_EQ(e.echo, 1);
    CHECK(e.sw_confirmed);
    CHECK_EQ(sends, 1);        /* steady state: nothing re-sent */

    /* fan follows temperature, through the raw mapping */
    for (int i = 0; i < 40; i++) host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(s.speed, cl_rpm_to_raw(&c.proto, e.target_rpm));
    CHECK(sends >= 2);

    /* cooler button changes the light effect -> adopted after two reads, no echo war */
    int before = sends;
    s.lmode = 3;
    ev = host_tick(&e, &s, 85, 50, &sends);
    CHECK(!(ev & CL_EV_ADOPTED));
    ev = host_tick(&e, &s, 85, 50, &sends);
    CHECK(ev & CL_EV_ADOPTED);
    CHECK_EQ(c.light_effect, 3);
    for (int i = 0; i < 10; i++) host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(sends, before);
    CHECK_EQ(s.lmode, 3);

    /* power button on the cooler */
    s.on = (uint8_t)c.proto.power_off;
    host_tick(&e, &s, 85, 50, &sends);
    host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(c.power, 0);
    CHECK_EQ(s.on, c.proto.power_off);
    c.power = 1; /* user turns it back on in the app */
    host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(s.on, c.proto.power_on);

    /* dial turned on the cooler: it drops to dial control, app follows into Manual */
    s.mode = 0; s.speed = 70;
    ev = host_tick(&e, &s, 85, 50, &sends);
    CHECK(!(ev & CL_EV_DIAL_TAKEOVER));
    ev = host_tick(&e, &s, 85, 50, &sends);
    CHECK(ev & CL_EV_DIAL_TAKEOVER);
    CHECK_EQ(c.mode, CL_MODE_MANUAL);
    CHECK_EQ(c.manual_dial, 1);
    CHECK_EQ(c.manual_rpm, cl_raw_to_rpm(&c.proto, 70));
    host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(s.mode, 0);    /* we never fight the dial */
    CHECK_EQ(s.speed, 70);
    before = sends;
    for (int sp = 70; sp > 20; sp -= 5) { s.speed = (uint8_t)sp; host_tick(&e, &s, 95, 50, &sends); }
    CHECK_EQ(sends, before); /* dial moves: no traffic, temps ignored */
    CHECK_EQ(c.manual_rpm, cl_raw_to_rpm(&c.proto, 25));

    /* race: the temperature target changes between the two reads that confirm a dial
     * turn - the app must not take the fan back in between */
    c.mode = CL_MODE_AUTO_LOW;
    c.manual_dial = 0;
    cl_engine_update_target(&e);
    for (int i = 0; i < 5; i++) host_tick(&e, &s, 60, 50, &sends);
    CHECK_EQ(s.mode, 1);
    s.mode = 0; s.speed = 44;                       /* dial turned */
    ev = host_tick(&e, &s, 60, 50, &sends);         /* 1st read sees it */
    ev |= host_tick(&e, &s, 95, 50, &sends);        /* big temperature jump in between */
    for (int i = 0; i < 3 && !(ev & CL_EV_DIAL_TAKEOVER); i++) ev |= host_tick(&e, &s, 95, 50, &sends);
    CHECK(ev & CL_EV_DIAL_TAKEOVER);
    CHECK_EQ(s.mode, 0);
    CHECK_EQ(s.speed, 44);
    /* suspend still goes through while a dial turn is being confirmed */
    {
        cl_config_t c3; cl_config_defaults(&c3); c3.first_run_done = 1;
        cl_engine_t e3; cl_engine_init(&e3, &c3);
        sim_t s3; sim_init(&s3, 0);
        for (int i = 0; i < 5; i++) host_tick(&e3, &s3, 60, 50, NULL);
        s3.mode = 0;
        host_tick(&e3, &s3, 60, 50, NULL);
        CHECK(e3.hw_streak == 1);
        cl_engine_set_suspended(&e3, true);
        uint8_t pk[8];
        CHECK(cl_engine_desired(&e3, pk) && cl_engine_needs_send(&e3, pk));
    }

    /* lighting change while the dial rules: command carries the dial's current speed */
    s.speed = 33;
    host_tick(&e, &s, 95, 50, &sends);
    c.light_bright = 42;
    host_tick(&e, &s, 95, 50, &sends);
    CHECK_EQ(s.lpow, 42);
    CHECK_EQ(s.speed, 33);
    CHECK_EQ(s.mode, 0);

    /* user picks Auto High in the app: software control again */
    c.mode = CL_MODE_AUTO_HIGH;
    cl_engine_update_target(&e);
    host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(s.mode, 1);

    /* suspend: cooler + lights off; resume: back on */
    cl_engine_set_suspended(&e, true);
    uint8_t pkt[8];
    CHECK(cl_engine_desired(&e, pkt));
    CHECK(cl_engine_needs_send(&e, pkt));
    sim_set(&s, pkt);
    cl_engine_mark_sent(&e, pkt);
    CHECK_EQ(s.on, c.proto.power_off);
    CHECK_EQ(s.lon, !c.proto.light_on_bit);
    unsigned evs = host_tick(&e, &s, 85, 50, &sends); /* reads while suspended must not adopt "off" */
    CHECK(!(evs & CL_EV_ADOPTED));
    CHECK_EQ(c.power, 1);
    CHECK_EQ(c.light_on, 1);
    cl_engine_set_suspended(&e, false);
    host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(s.on, c.proto.power_on);
    CHECK_EQ(s.lon, c.proto.light_on_bit);

    /* exit hands the fan back to the dial without touching anything else */
    CHECK(cl_engine_exit_packet(&e, pkt));
    cl_state_t st;
    CHECK(cl_decode(pkt, &st));
    CHECK_EQ(st.mode_ctl, c.proto.mode_hw);
    CHECK_EQ(st.speed, s.speed);
    CHECK_EQ(st.on_off, c.proto.power_on);
    CHECK_EQ(c.mode, CL_MODE_AUTO_HIGH); /* config untouched */

    /* corrupted read-back is ignored */
    s.corrupt_next = true;
    ev = host_tick(&e, &s, 85, 50, &sends);
    CHECK(ev & CL_EV_BAD_CHECKSUM);
    CHECK_EQ(e.bad_reads, 1);
    host_tick(&e, &s, 85, 50, &sends);
    CHECK_EQ(e.bad_reads, 0);
}

static void test_engine_other_firmware(void)
{
    /* firmware that always reports 0x80: never mistaken for a dial turn */
    cl_config_t c;
    cl_config_defaults(&c);
    c.first_run_done = 1;
    cl_engine_t e;
    cl_engine_init(&e, &c);
    sim_t s;
    sim_init(&s, 1);
    int sends = 0;
    for (int i = 0; i < 50; i++) host_tick(&e, &s, 60 + (i % 7), 50, &sends);
    s.mode = 0; s.speed = 77; /* a dial turn it never reports */
    for (int i = 0; i < 10; i++) host_tick(&e, &s, 60, 50, &sends);
    CHECK(e.sw_confirmed);
    CHECK_EQ(c.mode, CL_MODE_AUTO_MED);

    /* firmware whose read-back does not mirror lighting: adoption disabled, no oscillation */
    cl_config_defaults(&c);
    c.first_run_done = 1;
    cl_engine_init(&e, &c);
    sim_init(&s, 2);
    sends = 0;
    for (int i = 0; i < 100; i++) host_tick(&e, &s, 60, 50, &sends);
    CHECK_EQ(e.echo, -1);
    CHECK_EQ(sends, 1);
    CHECK_EQ(c.light_on, 1);

    /* 1-based colour numbering detected on first contact */
    cl_config_defaults(&c);
    cl_engine_init(&e, &c);
    sim_init(&s, 0);
    s.lcolor = 5; s.lmode = 4;
    host_tick(&e, &s, 60, 50, NULL);
    CHECK_EQ(c.proto.color_base, 1);
    CHECK_EQ(c.proto.effect_base, 1);
    CHECK_EQ(c.light_color, 4);  /* 1-based code 5 = orange */
    CHECK_EQ(c.light_effect, 3);
    CHECK_EQ(s.lcolor, 5);
}

static void test_calibration(void)
{
    cl_config_t c;
    cl_config_defaults(&c);
    c.first_run_done = 1;
    cl_engine_t e;
    cl_engine_init(&e, &c);
    sim_t s;
    sim_init(&s, 0);
    c.mode = CL_MODE_MANUAL; c.manual_dial = 1;
    host_tick(&e, &s, 50, 50, NULL);
    host_tick(&e, &s, 50, 50, NULL);
    cl_engine_cal_start(&e);
    for (int v = 12; v >= 0; v--) { s.speed = (uint8_t)v; host_tick(&e, &s, 50, 50, NULL); }
    for (int v = 0; v <= 25; v++) { s.speed = (uint8_t)v; host_tick(&e, &s, 50, 50, NULL); }
    CHECK(cl_engine_cal_finish(&e));
    CHECK_EQ(c.proto.raw_min, 0);
    CHECK_EQ(c.proto.raw_max, 25);
    CHECK_EQ(cl_rpm_to_raw(&c.proto, 1500), 12);
    cl_engine_cal_start(&e);
    CHECK(!cl_engine_cal_finish(&e)); /* nothing observed */
    CHECK_EQ(c.proto.raw_max, 25);
}

/* The llano V12 Ultra, modelled on a real unit's diagnostics (style 0). */
static void test_v12_firmware(void)
{
    cl_config_t c;
    cl_config_defaults(&c);
    c.first_run_done = 1;
    c.mode = CL_MODE_CURVE;
    cl_engine_t e;
    cl_engine_init(&e, &c);
    sim_t s;
    sim_init(&s, 0);
    int sends = 0;

    /* the app takes control: the cooler answers 0x80 + our speed, so control is confirmed */
    for (int i = 0; i < 5; i++) host_tick(&e, &s, 46, 38, &sends);
    CHECK_EQ(s.mode, 1);
    CHECK(e.sw_confirmed);
    CHECK_EQ(e.echo, 1);
    CHECK_EQ(e.target_rpm, 600);   /* 46 C on the default curve */
    CHECK_EQ(s.speed, 13);         /* 600 rpm on the 1..100 scale */

    /* power: byte2 0 = on */
    CHECK_EQ(s.on, 0);
    c.power = 0; host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.on, 1);
    c.power = 1; host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.on, 0);
    /* lights: bit 7 = 0 is on */
    CHECK_EQ(s.lon, 0);
    c.light_on = 0; host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.lon, 1);
    c.light_on = 1; host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.lon, 0);
    /* colours: the cooler's codes for green and blue are swapped relative to the manual's order */
    static const int want[5] = { 0, 2, 1, 3, 4 };
    for (int k = 0; k < 5; k++) { c.light_color = k; host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.lcolor, want[k]); }
    c.light_color = 0; host_tick(&e, &s, 46, 38, &sends);
    /* effect speed: slider right = faster; the cooler's 0 is its fastest */
    c.light_speed = 10; host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.lspeed, 0);
    c.light_speed = 0;  host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.lspeed, 10);
    c.light_speed = 7;  host_tick(&e, &s, 46, 38, &sends); CHECK_EQ(s.lspeed, 3);

    /* the dial is turned: the cooler switches itself to 0x88 + dial value; the app follows */
    s.mode = 0; s.speed = 40;
    unsigned ev = host_tick(&e, &s, 46, 38, &sends);
    ev |= host_tick(&e, &s, 46, 38, &sends);
    CHECK(ev & CL_EV_DIAL_TAKEOVER);
    CHECK_EQ(c.mode, CL_MODE_MANUAL);
    CHECK_EQ(c.manual_dial, 1);
    CHECK_EQ(c.manual_rpm, 1300);
    CHECK_EQ(s.mode, 0);           /* never taken back */
    int before = sends;
    static const int seq[] = { 80, 100, 88, 28, 1 };
    for (int k = 0; k < 5; k++) { s.speed = (uint8_t)seq[k]; host_tick(&e, &s, 80, 38, &sends); }
    CHECK_EQ(sends, before);       /* dial moves: no traffic, temperatures ignored */
    CHECK_EQ(c.manual_rpm, 300);

    /* learning the dial range reproduces the measured 1..100 */
    cl_engine_cal_start(&e);
    for (int k = 0; k < 5; k++) { s.speed = (uint8_t)seq[k]; host_tick(&e, &s, 46, 38, &sends); }
    s.speed = 40; host_tick(&e, &s, 46, 38, &sends);
    CHECK(cl_engine_cal_finish(&e));
    CHECK_EQ(c.proto.raw_min, 1);
    CHECK_EQ(c.proto.raw_max, 100);

    /* buttons on the cooler: colour and lights are adopted with the right meaning */
    s.lcolor = 1;                  /* device code 1 = blue */
    host_tick(&e, &s, 46, 38, &sends);
    host_tick(&e, &s, 46, 38, &sends);
    CHECK_EQ(c.light_color, 2);
    s.lon = 1;                     /* long-press M: lights off */
    host_tick(&e, &s, 46, 38, &sends);
    host_tick(&e, &s, 46, 38, &sends);
    CHECK_EQ(c.light_on, 0);
    CHECK_EQ(s.lon, 1);
    s.lspeed = 2;                  /* effect speed changed outside the app */
    host_tick(&e, &s, 46, 38, &sends);
    host_tick(&e, &s, 46, 38, &sends);
    CHECK_EQ(c.light_speed, 8);

    /* back to automatic: software control again, then steady following without a dial false alarm */
    c.mode = CL_MODE_AUTO_MED; c.manual_dial = 0;
    cl_engine_update_target(&e);
    host_tick(&e, &s, 45, 38, &sends);
    CHECK_EQ(s.mode, 1);
    before = sends;
    int target_changes = 0, last_target = e.target_rpm;
    for (int i = 0; i < 500; i++) {
        ev = host_tick(&e, &s, 45 + (i / 50) * 5, 38, &sends);
        CHECK(!(ev & CL_EV_DIAL_TAKEOVER));
        if (e.target_rpm != last_target) { target_changes++; last_target = e.target_rpm; }
    }
    CHECK_EQ(c.mode, CL_MODE_AUTO_MED);
    CHECK(target_changes >= 5);
    CHECK_EQ(sends - before, target_changes);
    CHECK_EQ(s.speed, cl_rpm_to_raw(&c.proto, e.target_rpm));

    /* a cooler stuck on its dial (style 3): no takeover loop, no send storm */
    cl_config_defaults(&c);
    c.first_run_done = 1;
    cl_engine_init(&e, &c);
    sim_init(&s, 3);
    sends = 0;
    for (int i = 0; i < 300; i++) host_tick(&e, &s, 60, 38, &sends);
    CHECK(sends <= 2);
    CHECK_EQ(c.mode, CL_MODE_AUTO_MED);
}

/* Long randomized run: invariants must hold whatever happens. */
static void test_engine_random(void)
{
    for (int run = 0; run < 60; run++) {
        cl_config_t c;
        cl_config_defaults(&c);
        cl_engine_t e;
        cl_engine_init(&e, &c);
        sim_t s;
        sim_init(&s, (int)(rnd() % 4));
        int sends = 0, changes = 0;
        double t = 50;
        for (int i = 0; i < 3000; i++) {
            t += ((int)(rnd() % 7) - 3) * 0.7;
            if (t < 25) t = 25;
            if (t > 100) t = 100;
            double cpu = (rnd() % 50 == 0) ? NAN : t, gpu = (rnd() % 3 == 0) ? NAN : t - 8;
            switch (rnd() % 400) {
            case 0: c.mode = (int)(rnd() % CL_MODE_COUNT); changes++; break;
            case 1: c.manual_rpm = (int)(rnd() % 3000); cl_config_sanitize(&c); changes++; break;
            case 2: c.light_effect = (int)(rnd() % 4); changes++; break;
            case 3: c.light_bright = (int)(rnd() % 101); changes++; break;
            case 4: s.mode = 0; s.speed = (uint8_t)(rnd() % 101); s.dial = (uint8_t)(1 + rnd() % 26); changes++; break; /* dial */
            case 5: s.lcolor = (uint8_t)(rnd() % 5); changes++; break;         /* button */
            case 6: cl_engine_set_suspended(&e, true); changes++; break;
            case 7: cl_engine_set_suspended(&e, false); changes++; break;
            case 8: s.corrupt_next = true; break;
            case 9: cl_engine_reset_device(&e); changes++; break;
            case 10: c.hysteresis = !c.hysteresis; break;
            case 11: c.sensor = (int)(rnd() % 3); break;
            default: break;
            }
            cl_engine_update_target(&e);
            host_tick(&e, &s, cpu, gpu, &sends);
            uint8_t pkt[8];
            if (cl_engine_desired(&e, pkt)) {
                CHECK(cl_checksum_ok(pkt));
                CHECK(pkt[0] != 0x80);
                if (e.suspended) { CHECK_EQ(pkt[2], c.proto.power_off); CHECK_EQ(pkt[3] >> 7, !c.proto.light_on_bit); }
            }
            CHECK(e.target_rpm == 0 || (e.target_rpm >= CL_RPM_MIN && e.target_rpm <= CL_RPM_MAX && e.target_rpm % 100 == 0));
            cl_config_t c2 = c;
            cl_config_sanitize(&c2);
            CHECK(memcmp(&c2, &c, sizeof(c)) == 0);
        }
        /* no send storm: sends are bounded by events + temperature steps */
        CHECK(sends < 3000 / 3 + changes * 3);
    }
}

int main(void)
{
    test_protocol();
    test_autodetect();
    test_mapping();
    test_curve();
    test_config();
    test_engine_temps();
    test_engine_device();
    test_engine_other_firmware();
    test_calibration();
    test_v12_firmware();
    test_engine_random();
    printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
