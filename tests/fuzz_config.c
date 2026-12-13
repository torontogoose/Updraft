/* libFuzzer target: settings + curve parsers, round-trip stability and engine invariants. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "engine.h"
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    cl_config_t a, b;
    cl_config_parse(&a, (const char *)data, (int)(size > 1 << 20 ? 1 << 20 : size));
    char out[8192];
    int n = cl_config_write(&a, out, sizeof(out));
    if (n <= 0) abort();
    cl_config_parse(&b, out, n);
    if (memcmp(&a, &b, sizeof(a)) != 0) abort();
    char cs[300];
    size_t m = size < sizeof(cs) - 1 ? size : sizeof(cs) - 1;
    memcpy(cs, data, m);
    cs[m] = 0;
    cl_curve_t cv;
    if (cl_curve_parse(cs, &cv)) {
        if (cv.n < CL_CURVE_MIN || cv.n > CL_CURVE_MAX) abort();
        for (int i = 1; i < cv.n; i++) if (cv.temp[i] <= cv.temp[i - 1]) abort();
    }
    /* drive the engine with bytes as device replies / temperatures */
    cl_engine_t e;
    cl_engine_init(&e, &a);
    for (size_t i = 0; i + 9 <= size && i < 2000; i += 9) {
        cl_engine_tick(&e, data[i] - 20.0, data[i] == 7 ? NAN : (double)(data[i + 8]));
        cl_engine_on_read(&e, data + i + 1);
        uint8_t pkt[8];
        if (cl_engine_desired(&e, pkt)) {
            if (!cl_checksum_ok(pkt) || pkt[0] == 0x80) abort();
            if (cl_engine_needs_send(&e, pkt)) cl_engine_mark_sent(&e, pkt);
        }
        cl_config_t c2 = a;
        cl_config_sanitize(&c2);
        if (memcmp(&c2, &a, sizeof(a)) != 0) abort();
    }
    return 0;
}
